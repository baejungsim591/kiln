// SPDX-License-Identifier: MIT
// kiln_greeneye_bridge (since 0.2.0-dev.32.17; native/core/abi/kiln_greeneye.h): a Greeneye mod reaches Kiln with its
// GreeneyeHost token. The pure part, shared by plugin.cpp/hot.cpp and tests/bridge_test.cpp: the tokens kiln-greeneye
// handed out (each generation's GreeneyeHost.token -> its mod's id and that generation's own Kiln owner), the answer, and
// the retirement of a generation's owner (bugs-1206, owner go 12-06).
//
// Each generation of a mod gets a Kiln owner of its own on its first bridge call, named "greeneye:<mod id>" (the name of
// the mod's Gate sub-owner, so kiln.gate, logs and saved rows see the same mod). A generation is retired when it stops for
// good: its successor's swap committed (hot reload), or its start was declined (a failed start: the mod does not run).
// From then on the bridge refuses its token (KILN_ERR_REVOKED) and the owner it had is revoked, which takes back
// everything the generation registered with Kiln under it (release below: its kiln.hooks hooks at once, the owner itself
// on Kiln's tick thread). The Gate sub-owner itself is not this owner: it records the hook sites' jumps, which every
// generation shares and which stay for the life of the process.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <string>
#include <vector>

#include "kiln_greeneye.h"
#include "services/kiln_hooks.h"

namespace kgreeneye::bridge {

// Every token handed to a mod, with the mod's id and the generation's own owner. A generation is never unloaded, so its
// token stays registered for the life of the process (a retired one is refused). Its own lock, taken alone (never while
// another of the plugin's locks is held), so a mod may call the bridge from any thread, also while a reload holds the hook
// owner's locks. The one call made under it is `make` (the core's owner_create, which calls nothing back): a generation's
// owner is made at most once, and a retirement never misses one being made.
class Tokens {
public:
    void add(const void* token, const std::string& mod_id) {
        if (!token) return;
        std::unique_lock lock(mu_);
        gens_[token].id = mod_id;
    }
    bool find(const void* token, std::string* mod_id) const {
        if (!token) return false;
        std::shared_lock lock(mu_);
        const auto it = gens_.find(token);
        if (it == gens_.end()) return false;
        if (mod_id) *mod_id = it->second.id;
        return true;
    }
    // The generation's own owner: made by make(mod id) on its first call, the same owner after that. *out is 0 unless
    // KILN_OK. KILN_ERR_NOT_FOUND: not a token handed out; KILN_ERR_REVOKED: the generation was retired (nothing is made
    // for it, ever); KILN_ERR_UNAVAILABLE: make gave 0 (nothing kept: a later call tries again).
    template <class Make>
    KilnResult owner(const void* token, KilnOwner* out, Make&& make) {
        *out = 0;
        if (!token) return KILN_ERR_NOT_FOUND;
        {
            std::shared_lock lock(mu_);
            const auto it = gens_.find(token);
            if (it == gens_.end()) return KILN_ERR_NOT_FOUND;
            if (it->second.retired) return KILN_ERR_REVOKED;
            if (it->second.owner) return *out = it->second.owner, KILN_OK;
        }
        std::unique_lock lock(mu_);
        const auto it = gens_.find(token);
        if (it == gens_.end()) return KILN_ERR_NOT_FOUND;
        Gen& g = it->second;
        if (g.retired) return KILN_ERR_REVOKED;
        if (!g.owner) g.owner = make(g.id);
        if (!g.owner) return KILN_ERR_UNAVAILABLE;
        *out = g.owner;
        return KILN_OK;
    }
    // Retires the generation: owner() refuses it from now on. Returns the owner it had (0: none was made, or it was
    // retired before), for the caller to release after this lock is released.
    KilnOwner retire(const void* token) {
        if (!token) return 0;
        std::unique_lock lock(mu_);
        const auto it = gens_.find(token);
        if (it == gens_.end() || it->second.retired) return 0;
        it->second.retired = true;
        const KilnOwner o = it->second.owner;
        it->second.owner = 0;
        return o;
    }
    size_t size() const {
        std::shared_lock lock(mu_);
        return gens_.size();
    }

private:
    struct Gen {
        std::string id;
        KilnOwner owner = 0;
        bool retired = false;
    };
    mutable std::shared_mutex mu_;
    std::map<const void*, Gen> gens_;
};

// The generations to retire. Swap and Decline (hot.cpp) queue one while they hold the hook owner's locks; a safe point of
// the loader's own drains the queue after every lock is released, because a revoke waits for the owner's Kiln callbacks
// already running (kiln.gate's notices), and such a callback may be waiting for the mod's gate (a lease). Its lock is a
// leaf: nothing else is taken while it is held. An empty queue is seen without it (drain runs at every safe point).
// `superseded`: Swap's (the next generation took over), not Decline's (its own start failed).
class Retiring {
public:
    void push(const void* token, bool superseded = false) {
        if (!token) return;
        std::lock_guard lock(mu_);
        due_.push_back({token, superseded});
        any_.store(true, std::memory_order_release);
    }
    // Retires every queued generation in `tokens` and calls release(token, owner, superseded) for each that had an owner,
    // with no lock held. Returns how many generations it retired. Any thread; two drains never retire one generation twice.
    template <class Release>
    size_t drain(Tokens& tokens, Release&& release) {
        if (!any_.load(std::memory_order_acquire)) return 0;
        std::vector<Due> due;
        {
            std::lock_guard lock(mu_);
            due.swap(due_);
            any_.store(false, std::memory_order_relaxed);
        }
        for (const Due& d : due)
            if (const KilnOwner o = tokens.retire(d.token)) release(d.token, o, d.superseded);
        return due.size();
    }

private:
    struct Due {
        const void* token;
        bool superseded;
    };
    std::mutex mu_;
    std::atomic<bool> any_{false};
    std::vector<Due> due_;
};

// How revoking a stopped generation's owner went (release below).
enum class Revoked {
    none,     // owner 0 or no Kiln API: nothing to do
    now,      // revoked right away (before the first tick, or no tick in this process)
    at_tick,  // its kiln.hooks hooks went now; the owner itself goes at Kiln's next tick (where Kiln runs mods: below), or in
              // the main menu at the next UI frame (IdleRevokes)
    kept,     // its kiln.hooks hooks went; the revoke could not be handed to the tick: the owner stays (never seen)
};

namespace detail {
// One revoke handed to up to two of Kiln's threads and the main menu's UI frames (release below): the first that runs it
// revokes, the last frees it.
struct PendingRevoke {
    const KilnApi* api;
    const KilnHooksApi* hooks;
    KilnOwner owner;
    std::atomic<int> refs{1};
    std::atomic<bool> done{false};
    bool server_posted = false;  // set before the client's post: its task reads it
};
// The owner dies (owner_revoke: its tick and log subscriptions, posted tasks, and every service's owner cleanup: kiln.ui's
// frame callbacks, keys, input and menu entries, kiln.render's frame demand, outlines, textures and face batches,
// kiln.gate's rows, ...), then kiln.hooks takes what a thread of the old generation installed after the first revoke_owner
// and before that death (kiln.hooks refuses a revoked owner's installs from then on, so nothing is left after this one).
inline void revoke_now(const KilnApi* api, const KilnHooksApi* hooks, KilnOwner owner) {
    if (api->owner_revoke) api->owner_revoke(owner);
    if (hooks && hooks->revoke_owner) hooks->revoke_owner(owner);
}
inline void drop(PendingRevoke* r) {
    if (r->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete r;
}
inline void run_once(PendingRevoke* r) {
    if (!r->done.exchange(true, std::memory_order_acq_rel)) revoke_now(r->api, r->hooks, r->owner);
}
inline bool has(const KilnApi* api, size_t end) { return api->size >= end; }
// A server world runs in this process (a dedicated server, or a client hosting one): Kiln's mods run on its tick.
inline bool server_world_runs(const KilnApi* api) {
    return has(api, offsetof(KilnApi, world) + sizeof(api->world)) && api->world && api->world(KILN_WORLD_SERVER) != 0;
}
// the server world's Pre (KilnApi.post): the tick thread
inline void KILN_CALL revoke_on_tick(void* user) {
    auto* r = static_cast<PendingRevoke*>(user);
    run_once(r);
    drop(r);
}
// the client world's next step (KilnApi.post_world, the main thread): where Kiln runs mods on a client with no server
// world of its own (Kiln.Host's ClientPre, which also unloads managed mods there). A client that hosts a world by then
// leaves it to that world's tick (the post made beside this one).
inline void KILN_CALL revoke_on_client(void* user) {
    auto* r = static_cast<PendingRevoke*>(user);
    const bool on_tick = r->api->on_tick_thread && r->api->on_tick_thread();
    if (on_tick || !r->server_posted || !server_world_runs(r->api)) run_once(r);
    drop(r);
}
// KilnApi.run_idle (since 0.2.0-dev.32.24): fn now while no world is live, a world's first step waits for it
inline bool idle_runs(const KilnApi* api) {
    return has(api, offsetof(KilnApi, run_idle) + sizeof(api->run_idle)) && api->run_idle;
}
// run_idle's fn (the main menu, the main thread): the caller keeps its reference
inline void KILN_CALL revoke_idle(void* user) { run_once(static_cast<PendingRevoke*>(user)); }
}  // namespace detail

// The revokes that wait for the main menu (greeneye-run-idle, owner pick 12-06): on a client, release keeps one more
// reference here when run_idle refuses (a world is live or another idle task is running), and retry hands each to
// run_idle again (hot.cpp RetireDue: the top of every UI frame). Whichever of the world posts (the client world's step, a
// server world's tick) or a main-menu UI frame comes first revokes (PendingRevoke's exactly-once flag); retry lets go of
// one that ran elsewhere. Its lock is a leaf, never held while run_idle runs.
class IdleRevokes {
public:
    void add(detail::PendingRevoke* r) {  // takes over one reference of r
        std::lock_guard lock(mu_);
        due_.push_back(r);
        any_.store(true, std::memory_order_release);
    }
    // Any thread (run_idle runs the revoke on it): how many it let go of (revoked here or elsewhere, or refused for good).
    size_t retry(KilnOwner by) {
        if (!any_.load(std::memory_order_acquire)) return 0;
        std::vector<detail::PendingRevoke*> due, keep;
        {
            std::lock_guard lock(mu_);
            due.swap(due_);
            any_.store(false, std::memory_order_relaxed);
        }
        for (detail::PendingRevoke* r : due) {
            if (!r->done.load(std::memory_order_acquire) &&
                r->api->run_idle(by, &detail::revoke_idle, r) == KILN_ERR_UNAVAILABLE &&
                !r->done.load(std::memory_order_acquire)) {
                keep.push_back(r);  // a live world or busy idle gate: its world queue or a later UI frame
                continue;
            }
            detail::drop(r);
        }
        if (!keep.empty()) {
            std::lock_guard lock(mu_);
            due_.insert(due_.end(), keep.begin(), keep.end());
            any_.store(true, std::memory_order_release);
        }
        return due.size() - keep.size();
    }
    size_t size() const {
        std::lock_guard lock(mu_);
        return due_.size();
    }

private:
    mutable std::mutex mu_;
    std::atomic<bool> any_{false};
    std::vector<detail::PendingRevoke*> due_;
};

// What revoking a generation's owner takes back, and on which thread (bugs-1206 review). kiln_api.h: owner_revoke runs on
// the tick thread, on a client without a server world on the client world's thread, inside a KilnApi.run_idle fn, or before
// the first tick; the loader's safe points are none of these by themselves (the UI frame and the client-world step run on
// the game's main thread, a dedicated server's reload watcher on its own thread). So, at the safe point:
//  1. kiln.hooks revoke_owner: the hooks and byte patches the generation installed through kiln.hooks go now (their
//     handlers leave their chains, so its code is never called from them again; kiln.hooks takes this on any thread);
//  2. the rest is handed to Kiln's tick, where Kiln runs mods (posted under `by`, kiln-greeneye's own owner), and
//     detail::revoke_now runs there: while a server world runs in this process (a dedicated server, a client that hosts),
//     at its next Pre on the tick thread (KilnApi.post); on a client without one (joined to a server, in the main menu),
//     at the next step of whichever comes first, the client world (KilnApi.post_world: the main thread, as Kiln.Host does
//     for managed mods there) or a server world it starts to host. A post made before the first tick waits for it.
//  3. on a client with no world live at all (the main menu), `idle` given and the core with KilnApi.run_idle: now, on this
//     thread (the UI frame's top), through run_idle, which no world start passes until the revoke returns. If a world was
//     live or another idle task ran, `idle` keeps a reference for later UI frames (IdleRevokes): a reload in
//     a world that the player leaves before it steps again (a paused game) is revoked in the menu, not in the next world.
// `direct`: the caller runs before the first tick (on_ready, before the game's entry point, on the main thread), so it all
// happens now. Kiln's tick refusing both posts with KILN_ERR_UNAVAILABLE means it never runs in this process, so it
// happens now too. `hooks` may be NULL (no kiln.hooks). Never owner 0.
inline Revoked release(const KilnApi* api, const KilnHooksApi* hooks, KilnOwner by, KilnOwner owner, bool direct,
                       IdleRevokes* idle = nullptr) {
    if (!owner || !api) return Revoked::none;
    if (hooks && hooks->revoke_owner) hooks->revoke_owner(owner);
    if (!direct && api->post) {
        auto* pending = new (std::nothrow) detail::PendingRevoke{api, hooks, owner};
        if (!pending) return Revoked::kept;
        const bool client = detail::has(api, offsetof(KilnApi, post_world) + sizeof(api->post_world)) && api->post_world &&
                            api->side && api->side() == KILN_SIDE_CLIENT && !detail::server_world_runs(api);
        bool retry = false;
        if (idle && detail::idle_runs(api) && api->side && api->side() == KILN_SIDE_CLIENT) {
            const KilnResult menu = api->run_idle(by, &detail::revoke_idle, pending);
            if (pending->done.load(std::memory_order_acquire)) {
                detail::drop(pending);
                return Revoked::now;
            }
            retry = menu == KILN_ERR_UNAVAILABLE;  // a world is live or another idle task is running
        }
        // this call's, the server tick's, the client's, the main menu's
        pending->refs.store(2 + (client ? 1 : 0) + (retry ? 1 : 0), std::memory_order_relaxed);
        const KilnResult server = api->post(by, &detail::revoke_on_tick, pending);
        if (server != KILN_OK) detail::drop(pending);
        KilnResult other = KILN_ERR_UNAVAILABLE;
        if (client) {
            pending->server_posted = server == KILN_OK;
            other = api->post_world(by, KILN_WORLD_CLIENT, &detail::revoke_on_client, pending);
            if (other != KILN_OK) detail::drop(pending);
        }
        if (retry) idle->add(pending);
        Revoked how = Revoked::at_tick;
        if (server != KILN_OK && other != KILN_OK) {
            if (server == KILN_ERR_UNAVAILABLE && (!client || other == KILN_ERR_UNAVAILABLE))
                detail::run_once(pending), how = Revoked::now;  // no tick in this process
            else if (!retry)
                how = Revoked::kept;
        }
        detail::drop(pending);  // this call's: `pending` is the posted tasks' (and the menu's) from here on
        return how;
    }
    detail::revoke_now(api, hooks, owner);
    return Revoked::now;
}

// The answer to kiln_greeneye_bridge(token, out): `mod_of(token, &id)` says whose token it is, `owner_of(token, id, &owner)`
// gives that generation's own owner (KILN_OK), or why not (KILN_ERR_REVOKED: the generation was retired;
// KILN_ERR_UNAVAILABLE: none could be made). Any caller with at least version 1's struct is answered; the smaller of its
// size and this struct is filled, no byte past either. (A later version appends fields and writes each one only when
// `filled` covers it, so a version 1 caller keeps getting version 1's answer.)
template <class ModOf, class OwnerOf>
KilnResult answer(const void* token, KilnGreeneyeBridge* out, const KilnApi* api, ModOf&& mod_of, OwnerOf&& owner_of) {
    static_assert(sizeof(KilnGreeneyeBridge) >= KILN_GREENEYE_BRIDGE_V1_SIZE);
    if (!out || out->size < KILN_GREENEYE_BRIDGE_V1_SIZE) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    const uint32_t filled = size < sizeof(KilnGreeneyeBridge) ? size : static_cast<uint32_t>(sizeof(KilnGreeneyeBridge));
    std::memset(reinterpret_cast<unsigned char*>(out) + sizeof(uint32_t), 0, filled - sizeof(uint32_t));
    out->size = size;
    if (!token) return KILN_ERR_INVALID_ARGUMENT;
    std::string id;
    if (!mod_of(token, &id)) return KILN_ERR_NOT_FOUND;
    if (!api) return KILN_ERR_UNAVAILABLE;
    KilnOwner owner = 0;
    const KilnResult rc = owner_of(token, id, &owner);
    if (rc != KILN_OK) return rc;
    if (!owner) return KILN_ERR_UNAVAILABLE;
    out->size = filled;  // version 1's fields (version, api, owner) all lie inside KILN_GREENEYE_BRIDGE_V1_SIZE
    out->version = KILN_GREENEYE_BRIDGE_VERSION;
    out->api = api;
    out->owner = owner;
    return KILN_OK;
}

}  // namespace kgreeneye::bridge
