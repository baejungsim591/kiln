// SPDX-License-Identifier: MIT
// bugs-1206: a service's part of kiln.hooks' owner-retiring path (subscribe_owner_retiring), for services that keep
// registrations of other owners: what a revoked owner registered goes when the core revokes it (a mod unloading, a
// plugin whose start failed, a stopped Greeneye generation), not only when something calls the service's release_owner.
// The observer runs once per revoked owner on the revoking thread (Kiln's tick thread, a client world's thread, or
// before the first tick) with no core lock held, and must not wait (kiln_hooks.h). Header-only: each service DLL keeps
// its own set of revoked owners (owners are never reused).
//
// Retirement has two parts (owner-retire-p1):
//  - Admission closes in the observer, synchronously, never waiting: mark(owner), then, under the same lock its register
//    / subscribe / bind / hold path takes, the service flags the owner's entries dead (or its dispatch checks the mark:
//    epoch() says when to look again) so none of the owner's callbacks starts after the observer returns, and records the
//    owner so the final revoked check of every register path, made under that lock, refuses it (KILN_ERR_REVOKED). A
//    register racing the revoke is therefore refused or closed, never kept.
//  - Only the draining (waiting for a callback still running) and the tick thread's own cleanup are deferred: defer()
//    posts them to Kiln's tick thread and never runs them in the observer; on_tick() runs a cleanup that never waits at
//    once when the observer is on the tick thread, else posts it.
// The explicit release_owner keeps its synchronous contract. Observer then release_owner, or release_owner then
// observer, is safe: both are idempotent. After shut_down() (the service's on_unload) a posted cleanup does nothing.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_set>

#include "kiln_api.h"
#include "services/kiln_hooks.h"

namespace kiln::retire {

struct Gone {
    std::mutex mu;
    std::unordered_set<KilnOwner> owners;
    std::atomic<uint64_t> epoch{0};   // + 1 per mark: a dispatch that saw another value looks at its owners again
    std::atomic<bool> down{false};    // the service shut down: posted cleanups do nothing
};
inline Gone& gone_set() {
    static Gone g;
    return g;
}
// The observer's first step (any thread): gone(owner) is true from here, then epoch() moves.
inline void mark(KilnOwner owner) {
    if (!owner) return;
    Gone& g = gone_set();
    std::lock_guard lk(g.mu);
    if (g.owners.insert(owner).second) g.epoch.fetch_add(1, std::memory_order_seq_cst);
}
inline bool gone(KilnOwner owner) {  // any thread; owner 0 never
    if (!owner) return false;
    Gone& g = gone_set();
    std::lock_guard lk(g.mu);
    return g.owners.count(owner) != 0;
}
// How many owners were marked so far (any thread, one atomic load): a dispatch on its list's thread compares it with the
// value it last swept at and, when it moved, flags the newly revoked owners' entries dead before it calls anything.
inline uint64_t epoch() { return gone_set().epoch.load(std::memory_order_seq_cst); }

// The service's on_unload (or close): no posted cleanup runs after this.
inline void shut_down() { gone_set().down.store(true, std::memory_order_seq_cst); }
inline bool down() { return gone_set().down.load(std::memory_order_seq_cst); }

// Subscribes `fn` as `self`'s owner-retiring observer (plugin main). False: this core's kiln.hooks has no owner cleanup.
inline bool attach(const KilnApi* api, KilnOwner self, KilnOwnerRetiringFn fn, void* user = nullptr) {
    if (!api || !api->service || !fn) return false;
    const auto* h = static_cast<const KilnHooksApi*>(api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 2));
    KilnHandle sub = 0;
    return h && h->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(h->subscribe_owner_retiring) &&
           h->subscribe_owner_retiring && h->subscribe_owner_retiring(self, fn, user, &sub) == KILN_OK;
}

// Posts Fn(owner) to Kiln's tick thread (it runs before the server world's next Pre); the task does nothing once the
// service shut down. False: not posted (no tick on this core, or `self` is gone).
template <void (*Fn)(KilnOwner)>
bool post(const KilnApi* api, KilnOwner self, KilnOwner owner) {
    auto task = [](void* user) {
        if (!down()) Fn(static_cast<KilnOwner>(reinterpret_cast<uintptr_t>(user)));
    };
    return api && api->post && api->post(self, task, reinterpret_cast<void*>(static_cast<uintptr_t>(owner))) == KILN_OK;
}

// Release(owner), a cleanup that never waits, on Kiln's tick thread: at once when the observer runs there, else from a
// posted task. `now` false forces the task (the observer runs inside one of the service's own calls). A core that cannot
// post has no tick (no step runs beside the observer): the release runs at once.
template <void (*Release)(KilnOwner)>
void on_tick(const KilnApi* api, KilnOwner self, KilnOwner owner, bool now = true) {
    if (now && api->on_tick_thread && api->on_tick_thread()) return Release(owner);
    if (!post<Release>(api, self, owner) && !down()) Release(owner);
}

// Drain(owner), the part that may wait for a callback still running (explicit release_owner's drain), deferred to a task
// on Kiln's tick thread: never run in the observer, whatever thread it is on. Not posted: the owner's entries stay closed
// (they take no call) until the explicit release_owner or the service's close.
template <void (*Drain)(KilnOwner)>
bool defer(const KilnApi* api, KilnOwner self, KilnOwner owner) {
    return post<Drain>(api, self, owner);
}

}  // namespace kiln::retire
