// SPDX-License-Identifier: MIT
// kiln_greeneye_bridge's logic (src/bridge.h, 0.2.0-dev.32.17): which tokens it knows, its answers and refusals, that it
// writes nothing past the caller's struct, and the token table under concurrent reloads. Since bugs-1206: each generation's
// own Kiln owner, retired (refused, then revoked) when the generation stops, the retire queue, what a revoke releases, and
// that a bridge call racing a retirement never leaves a live owner behind. No Windows code runs.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../src/bridge.h"
#include "services/kiln_render.h"

static int failed = 0, checks = 0;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) std::printf("FAIL %s\n", what);
    failed += !ok;
}

namespace {
KilnApi fake_api{};
int owner_calls = 0;
std::string last_owner_id;

KilnResult ask(const kgreeneye::bridge::Tokens& tokens, const void* token, KilnGreeneyeBridge* out, const KilnApi* api = &fake_api,
               KilnOwner owner = 0x700) {
    return kgreeneye::bridge::answer(
        token, out, api, [&](const void* t, std::string* id) { return tokens.find(t, id); },
        [&](const void*, const std::string& id, KilnOwner* o) {
            ++owner_calls;
            last_owner_id = id;
            *o = owner;
            return owner ? KILN_OK : KILN_ERR_UNAVAILABLE;
        });
}

// A fake core: owners made and revoked (with their names), and kiln.hooks' revoke_owner, in call order. Its tick: KilnApi.post
// queues a task that tick() runs on the thread calling it. kiln_api.h's rule for owner_revoke (the tick thread, or before the
// first tick) is checked on every revoke: `off_tick` counts those made on another thread once a tick has run. A client's
// worlds: KilnApi.post_world(KILN_WORLD_CLIENT) queues a task that client_step() runs (the game's main thread, where Kiln
// runs mods on a client without a server world: Kiln.Host's ClientPre); a revoke inside a client step on such a client is
// where Kiln itself revokes managed mods' owners there (`on_client` counts those; one while a server world runs is off_tick).
struct FakeCore {
    std::mutex mu;
    KilnOwner next = 100;
    std::map<KilnOwner, std::string> live;
    std::vector<std::string> calls;  // "hooks <o>" (kiln.hooks revoke_owner), "revoke <o>" (owner_revoke)
    std::vector<std::pair<KilnTaskFn, void*>> posted, client_posted;
    KilnResult post_answer = KILN_OK;
    bool ticked = false;               // a tick has run (no more "before the first tick")
    std::thread::id tick_thread;
    int off_tick = 0, on_client = 0, on_idle = 0;
    uint32_t side = KILN_SIDE_SERVER;
    bool server_world = false;         // a server world runs in this process (world(KILN_WORLD_SERVER) != 0)
    bool client_world = false;         // a client world is live (a joined or hosting client in game; not the main menu)
    bool idle_always = false;          // the race below: run_idle runs its fn whatever the worlds say
    bool idle_busy = false;            // another thread's idle task holds the gate (no world need be live)
    // inside tick() / client_step() / run_idle's fn on this thread (flags, not thread ids: a joined thread's id may come back)
    inline static thread_local bool in_tick = false, in_client_step = false, in_idle = false;
    void tick() {
        std::vector<std::pair<KilnTaskFn, void*>> run;
        {
            std::lock_guard l(mu);
            ticked = true;
            tick_thread = std::this_thread::get_id();
            run.swap(posted);
        }
        in_tick = true;
        for (auto& [fn, user] : run) fn(user);
        in_tick = false;
    }
    void client_step() {
        std::vector<std::pair<KilnTaskFn, void*>> run;
        {
            std::lock_guard l(mu);
            ticked = true;
            run.swap(client_posted);
        }
        in_client_step = true;
        for (auto& [fn, user] : run) fn(user);
        in_client_step = false;
    }
} core;
KilnOwner KILN_CALL core_owner_create(KilnStr id) {
    std::lock_guard l(core.mu);
    const KilnOwner o = core.next++;
    core.live[o] = std::string(id.ptr, id.len);
    return o;
}
void KILN_CALL core_owner_revoke(KilnOwner o) {
    std::lock_guard l(core.mu);
    if (FakeCore::in_client_step && core.side == KILN_SIDE_CLIENT && !core.server_world) ++core.on_client;
    else if (FakeCore::in_idle) ++core.on_idle;  // KilnApi.run_idle: no world is live, none starts until fn returns
    else if (core.ticked && !FakeCore::in_tick) ++core.off_tick;
    core.live.erase(o);
    core.calls.push_back("revoke " + std::to_string(o));
}
KilnResult KILN_CALL core_post(KilnOwner, KilnTaskFn fn, void* user) {
    std::lock_guard l(core.mu);
    if (core.post_answer != KILN_OK) return core.post_answer;
    core.posted.emplace_back(fn, user);
    return KILN_OK;
}
KilnResult KILN_CALL core_post_world(KilnOwner, uint32_t kind, KilnTaskFn fn, void* user) {
    std::lock_guard l(core.mu);
    if (kind != KILN_WORLD_CLIENT) return KILN_ERR_INVALID_ARGUMENT;
    if (core.post_answer != KILN_OK) return core.post_answer;
    core.client_posted.emplace_back(fn, user);
    return KILN_OK;
}
uint32_t KILN_CALL core_side() {
    std::lock_guard l(core.mu);
    return core.side;
}
uintptr_t KILN_CALL core_world(uint32_t kind) {
    std::lock_guard l(core.mu);
    return kind == KILN_WORLD_SERVER && core.server_world ? 0x5e5e : 0;
}
bool KILN_CALL core_on_tick_thread() { return FakeCore::in_tick; }
// KilnApi.run_idle (tick.cpp): fn now on this thread while no world is live on a client
KilnResult KILN_CALL core_run_idle(KilnOwner, KilnTaskFn fn, void* user) {
    {
        std::lock_guard l(core.mu);
        if (core.idle_busy || (!core.idle_always && (core.side != KILN_SIDE_CLIENT || core.server_world || core.client_world)))
            return KILN_ERR_UNAVAILABLE;
    }
    FakeCore::in_idle = true;
    fn(user);
    FakeCore::in_idle = false;
    return KILN_OK;
}
// kiln.render's GPU frame clock (v8 gpu_frames): no owner in it. The game's renderer moves on with frame().
std::atomic<uint64_t> gpu_next{0};
KilnResult KILN_CALL fake_gpu_frames(KilnRenderGpuFrames* out) {
    if (!out || out->size < sizeof(KilnRenderGpuFrames)) return KILN_ERR_INVALID_ARGUMENT;
    const uint64_t n = gpu_next.load();
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->available = n ? 1 : 0;
    out->next = n;
    out->submitted = n ? n - 1 : 0;
    out->completed = n > 2 ? n - 2 : 0;
    out->frames_in_flight = 2;
    return KILN_OK;
}
KilnRenderApi fake_render = [] {
    KilnRenderApi r{};
    r.header.size = sizeof r;
    r.header.version = KILN_RENDER_VERSION;
    r.gpu_frames = &fake_gpu_frames;
    return r;
}();
const void* KILN_CALL core_service(KilnStr name, uint32_t min_version) {
    const std::string n(name.ptr, name.len);
    return n == KILN_RENDER_SERVICE && min_version <= KILN_RENDER_VERSION ? &fake_render : nullptr;
}
KilnResult KILN_CALL core_hooks_revoke_owner(KilnOwner o) {
    std::lock_guard l(core.mu);
    core.calls.push_back("hooks " + std::to_string(o));
    return KILN_OK;
}
bool alive(KilnOwner o) {
    std::lock_guard l(core.mu);
    return core.live.count(o) != 0;
}
std::string name_of(KilnOwner o) {
    std::lock_guard l(core.mu);
    const auto it = core.live.find(o);
    return it == core.live.end() ? std::string() : it->second;
}
// What plugin.cpp makes for a generation (kcompat::gate::plain_owner): a core owner named "greeneye:<id>"
std::atomic<int> makes{0};
KilnOwner make_owner(const std::string& id) {
    ++makes;
    const std::string name = "greeneye:" + id;
    return core_owner_create(KilnStr{name.data(), name.size()});
}
}  // namespace

int main() {
    static_assert(sizeof(KilnGreeneyeBridge) == 24 && offsetof(KilnGreeneyeBridge, api) == 8 && offsetof(KilnGreeneyeBridge, owner) == 16);
    check(KILN_GREENEYE_BRIDGE_VERSION == 1u, "version 1");
    check(std::strcmp(KILN_GREENEYE_BRIDGE_EXPORT, "kiln_greeneye_bridge") == 0, "the export's name");
    // the smallest struct any kiln-greeneye answers is version 1's, for good: a later plugin with a larger struct still
    // answers a mod built against version 1 (the refusal is "smaller than version 1", never "smaller than mine")
    check(KILN_GREENEYE_BRIDGE_V1_SIZE == 24u && sizeof(KilnGreeneyeBridge) >= KILN_GREENEYE_BRIDGE_V1_SIZE,
          "version 1's 24 bytes are the minimum");

    kgreeneye::bridge::Tokens tokens;
    int gen1 = 0, gen2 = 0, other = 0, stranger = 0;
    tokens.add(&gen1, "worst-map");
    tokens.add(&gen2, "worst-map");  // a reload's second generation: the same mod
    tokens.add(&other, "quick-deposit");
    tokens.add(nullptr, "nobody");  // never a null token
    check(tokens.size() == 3, "three tokens, no null one");

    // a known token: the Kiln API and that mod's owner
    KilnGreeneyeBridge b{};
    b.size = sizeof b;
    check(ask(tokens, &gen1, &b) == KILN_OK, "a mod's token is answered");
    check(b.size == sizeof b && b.version == KILN_GREENEYE_BRIDGE_VERSION && b.api == &fake_api && b.owner == 0x700,
          "api, owner, version and size filled");
    check(last_owner_id == "worst-map", "the owner asked for is the token's mod");
    b = {};
    b.size = sizeof b;
    check(ask(tokens, &gen2, &b) == KILN_OK && last_owner_id == "worst-map", "every generation's token names its mod");
    check(ask(tokens, &other, &b) == KILN_OK && last_owner_id == "quick-deposit", "each mod its own owner");

    // refusals
    owner_calls = 0;
    b = {};
    b.size = sizeof b;
    b.api = &fake_api;
    b.owner = 99;
    check(ask(tokens, &stranger, &b) == KILN_ERR_NOT_FOUND, "a token kiln-greeneye never handed out is refused");
    check(b.api == nullptr && b.owner == 0 && b.size == sizeof b, "a refusal leaves api and owner 0");
    check(ask(tokens, nullptr, &b) == KILN_ERR_INVALID_ARGUMENT, "a null token is refused");
    check(owner_calls == 0, "no owner is made for a refused token");
    check(ask(tokens, &gen1, nullptr) == KILN_ERR_INVALID_ARGUMENT, "a null out is refused");
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE - 1;
    check(ask(tokens, &gen1, &b) == KILN_ERR_INVALID_ARGUMENT, "a short out is refused");
    b.size = 0;
    check(ask(tokens, &gen1, &b) == KILN_ERR_INVALID_ARGUMENT && b.size == 0, "a size of 0 is refused, nothing written");
    b = {};
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE;
    check(ask(tokens, &gen1, &b) == KILN_OK && b.size == KILN_GREENEYE_BRIDGE_V1_SIZE && b.owner == 0x700,
          "a version 1 caller is answered");
    b.size = sizeof b;
    check(ask(tokens, &gen1, &b, nullptr) == KILN_ERR_UNAVAILABLE, "no Kiln API: unavailable");
    check(ask(tokens, &gen1, &b, &fake_api, 0) == KILN_ERR_UNAVAILABLE && b.owner == 0 && b.api == nullptr,
          "no owner could be made: unavailable, nothing handed out");

    // a newer caller's larger struct: the v1 part is filled, nothing past it is written; size says what was filled
    struct {
        KilnGreeneyeBridge v1;
        unsigned char later[16];
    } big;
    std::memset(&big, 0xab, sizeof big);
    big.v1.size = sizeof big;
    check(ask(tokens, &gen1, &big.v1) == KILN_OK && big.v1.size == sizeof(KilnGreeneyeBridge) && big.v1.owner == 0x700,
          "a larger struct: v1 filled");
    bool untouched = true;
    for (const unsigned char c : big.later) untouched = untouched && c == 0xab;
    check(untouched, "nothing written past the v1 struct");
    std::memset(&big, 0xab, sizeof big);
    big.v1.size = sizeof big;
    check(ask(tokens, &stranger, &big.v1) == KILN_ERR_NOT_FOUND, "a larger struct, refused");
    untouched = true;
    for (const unsigned char c : big.later) untouched = untouched && c == 0xab;
    check(untouched && big.v1.size == sizeof big, "a refusal writes nothing past the v1 struct either, and keeps size");

    // reloads add generations while mods ask from their own threads
    std::vector<int> generations(2000);
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::thread reloads([&] {
        for (auto& g : generations) tokens.add(&g, "hot-mod");
        stop = true;
    });
    std::vector<std::thread> askers;
    for (int i = 0; i != 4; ++i)
        askers.emplace_back([&] {
            while (!stop) {
                std::string id;
                if (!tokens.find(&gen1, &id) || id != "worst-map") ++wrong;
                if (tokens.find(&stranger, &id)) ++wrong;
            }
        });
    reloads.join();
    for (auto& t : askers) t.join();
    std::string id;
    check(wrong == 0 && tokens.find(&generations.back(), &id) && id == "hot-mod" && tokens.size() == 2003,
          "the table under concurrent adds and finds");

    // ---- bugs-1206: each generation's own owner, revoked when the generation stops (hot reload, failed start) ----
    using kgreeneye::bridge::Retiring;
    kgreeneye::bridge::Tokens gens;
    int find1 = 0, find2 = 0, find3 = 0, qd1 = 0;
    gens.add(&find1, "find");
    gens.add(&find2, "find");  // its reload's next generation
    gens.add(&find3, "find");
    gens.add(&qd1, "quick-deposit");
    KilnOwner o1 = 0, o1again = 0, o2 = 0, o = 0;
    check(gens.owner(&find1, &o1, &make_owner) == KILN_OK && o1 && alive(o1) && name_of(o1) == "greeneye:find" && makes == 1,
          "a generation's first call makes its owner, named greeneye:<id>");
    check(gens.owner(&find1, &o1again, &make_owner) == KILN_OK && o1again == o1 && makes == 1,
          "the same generation gets the same owner again, made once");
    check(gens.owner(&find2, &o2, &make_owner) == KILN_OK && o2 && o2 != o1 && name_of(o2) == "greeneye:find",
          "the next generation of the same mod gets an owner of its own, with the same name");
    o = 77;
    check(gens.owner(&stranger, &o, &make_owner) == KILN_ERR_NOT_FOUND && o == 0 && makes == 2,
          "a token never handed out: not found, nothing made");

    // retiring a generation: refused from then on, and the owner it had is handed back to be revoked
    check(gens.retire(&find1) == o1, "retire hands back the generation's owner");
    o = 77;
    check(gens.owner(&find1, &o, &make_owner) == KILN_ERR_REVOKED && o == 0 && makes == 2,
          "a retired generation is refused and never gets a new owner");
    check(gens.retire(&find1) == 0, "a generation is retired once");
    check(gens.owner(&find2, &o, &make_owner) == KILN_OK && o == o2, "the generation after it keeps its own owner");
    check(gens.find(&find1, &id) && id == "find", "a retired generation's token still names its mod");
    check(gens.retire(&qd1) == 0, "a generation that never asked: nothing to revoke");
    check(gens.owner(&qd1, &o, &make_owner) == KILN_ERR_REVOKED && makes == 2,
          "a failed start's generation retired before it asked: never an owner later");
    check(gens.retire(&stranger) == 0 && gens.owner(&stranger, &o, &make_owner) == KILN_ERR_NOT_FOUND,
          "retiring an unknown token changes nothing");
    check(gens.owner(&find3, &o, [](const std::string&) { return KilnOwner{0}; }) == KILN_ERR_UNAVAILABLE && o == 0,
          "no owner could be made: unavailable");
    check(gens.owner(&find3, &o, &make_owner) == KILN_OK && o && o != o2, "and a later call makes it then");

    // the bridge's answer for a retired generation: revoked, nothing handed out
    b = {};
    b.size = sizeof b;
    b.api = &fake_api;
    b.owner = 99;
    check(kgreeneye::bridge::answer(
              &find1, &b, &fake_api, [&](const void* t, std::string* i) { return gens.find(t, i); },
              [&](const void* t, const std::string&, KilnOwner* out) { return gens.owner(t, out, &make_owner); }) ==
                  KILN_ERR_REVOKED &&
              b.api == nullptr && b.owner == 0 && b.size == sizeof b,
          "the bridge refuses a retired generation's token: revoked, api and owner 0");
    b = {};
    b.size = KILN_GREENEYE_BRIDGE_V1_SIZE;
    check(kgreeneye::bridge::answer(
              &find2, &b, &fake_api, [&](const void* t, std::string* i) { return gens.find(t, i); },
              [&](const void* t, const std::string&, KilnOwner* out) { return gens.owner(t, out, &make_owner); }) == KILN_OK &&
              b.owner == o2 && b.api == &fake_api && b.size == KILN_GREENEYE_BRIDGE_V1_SIZE,
          "a version 1 caller of a live generation gets that generation's owner");

    // what a revoke releases, and on which thread (review of bugs-1206: kiln_api.h's owner_revoke runs on the tick thread
    // or before the first tick, and the loader's safe points are neither). kiln.hooks' hooks and patches of the owner go
    // at once (kiln.hooks takes that on any thread); the owner itself (ticks, posts, log lines, every service's state for
    // it) goes on Kiln's tick, followed by kiln.hooks again for what the old generation installed in between.
    using kgreeneye::bridge::Revoked;
    KilnApi api{};
    api.owner_revoke = &core_owner_revoke;
    api.post = &core_post;
    KilnHooksApi hooks{};
    hooks.revoke_owner = &core_hooks_revoke_owner;
    const KilnOwner by = 0x42;  // kiln-greeneye's own owner: the posted task's
    const std::string hooks1 = "hooks " + std::to_string(o1), revoke1 = "revoke " + std::to_string(o1);
    core.calls.clear();
    // before the first tick (on_ready): all at once
    check(kgreeneye::bridge::release(&api, &hooks, by, o1, true) == Revoked::now &&
              core.calls == std::vector<std::string>{hooks1, revoke1, hooks1} && !alive(o1) && core.posted.empty(),
          "release before the first tick: kiln.hooks, owner_revoke, kiln.hooks again, all now");
    // once ticks run: a safe point on another thread (the UI frame, the client-world step, the server's watcher)
    std::thread([] { core.tick(); }).join();  // the first tick has run, on its own thread
    const KilnOwner o4 = make_owner("find");
    const std::string h4 = "hooks " + std::to_string(o4), r4 = "revoke " + std::to_string(o4);
    core.calls.clear();
    check(kgreeneye::bridge::release(&api, &hooks, by, o4, false) == Revoked::at_tick && core.calls == std::vector<std::string>{h4} &&
              alive(o4) && core.posted.size() == 1,
          "release at a safe point: kiln.hooks now, the owner's revoke handed to Kiln's tick");
    check(core.off_tick == 0, "release at a safe point never revokes an owner off the tick thread");
    std::thread([] { core.tick(); }).join();  // the next tick, on the tick thread
    check(core.calls == std::vector<std::string>{h4, r4, h4} && !alive(o4) && core.posted.empty() && core.off_tick == 0,
          "...the tick revokes it on its own thread, then kiln.hooks again for what came in between");
    // no tick in this process (KilnApi.post: unavailable): there is no first tick to wait for
    const KilnOwner o5 = make_owner("find");
    core.calls.clear();
    core.post_answer = KILN_ERR_UNAVAILABLE;
    core.ticked = false;
    check(kgreeneye::bridge::release(&api, &hooks, by, o5, false) == Revoked::now && !alive(o5) && core.posted.empty(),
          "release without Kiln's tick: revoked now");
    // a post refused for another reason keeps the owner (kiln-greeneye's own owner is never revoked; defensive)
    const KilnOwner o6 = make_owner("find");
    core.calls.clear();
    core.post_answer = KILN_ERR_REVOKED;
    check(kgreeneye::bridge::release(&api, &hooks, by, o6, false) == Revoked::kept && alive(o6) &&
              core.calls == std::vector<std::string>{"hooks " + std::to_string(o6)},
          "release whose post is refused: kiln.hooks only, the owner kept");
    core.post_answer = KILN_OK;
    core.calls.clear();
    check(kgreeneye::bridge::release(&api, &hooks, by, 0, false) == Revoked::none &&
              kgreeneye::bridge::release(nullptr, &hooks, by, o6, false) == Revoked::none && core.calls.empty(),
          "release: owner 0 or no Kiln API: nothing");
    check(kgreeneye::bridge::release(&api, nullptr, by, o2, true) == Revoked::now &&
              core.calls == std::vector<std::string>{"revoke " + std::to_string(o2)},
          "release without kiln.hooks: owner_revoke alone");

    // a client (kiln_api.h: client worlds step on the game's main thread). With no server world of its own (joined to a
    // server, or in the main menu) Kiln runs mods on the client world's step, and so does the revoke; a server world it
    // hosts runs them on its tick, and so does the revoke (review of bugs-1206: a joined client has no server tick, so a
    // revoke posted only there would wait for good while the old generation's callbacks keep running)
    KilnApi capi{};
    capi.size = sizeof capi;
    capi.owner_revoke = &core_owner_revoke;
    capi.post = &core_post;
    capi.on_tick_thread = &core_on_tick_thread;
    capi.side = &core_side;
    capi.world = &core_world;
    capi.post_world = &core_post_world;
    capi.service = &core_service;
    core.side = KILN_SIDE_CLIENT;
    core.posted.clear();
    core.client_posted.clear();
    std::thread([] { core.tick(); }).join();  // a tick has run before (an earlier hosted session)
    {
        const KilnOwner c1 = make_owner("find");
        core.calls.clear();
        core.off_tick = core.on_client = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, c1, false) == Revoked::at_tick && alive(c1) &&
                  core.posted.size() == 1 && core.client_posted.size() == 1,
              "a joined client: the revoke goes to the client world's step and, in case it hosts first, the server tick");
        std::thread([] { core.client_step(); }).join();  // the main thread's next client-world step
        check(!alive(c1) && core.on_client == 1 && core.off_tick == 0 &&
                  core.calls == std::vector<std::string>{"hooks " + std::to_string(c1), "revoke " + std::to_string(c1),
                                                         "hooks " + std::to_string(c1)},
              "...the client world's step revokes it (where Kiln.Host revokes managed mods' owners on a joined client)");
        core.calls.clear();
        std::thread([] { core.tick(); }).join();
        check(core.calls.empty() && core.posted.empty(), "...and a later server tick does nothing more (revoked once)");
    }
    {
        core.server_world = true;  // the client hosts a world: Kiln runs mods on its tick
        const KilnOwner c2 = make_owner("find");
        core.calls.clear();
        core.off_tick = core.on_client = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, c2, false) == Revoked::at_tick && core.posted.size() == 1 &&
                  core.client_posted.empty(),
              "a client hosting a world: the revoke goes to its server tick only");
        std::thread([] { core.tick(); }).join();
        check(!alive(c2) && core.off_tick == 0 && core.on_client == 0, "...and the tick revokes it on the tick thread");
        core.server_world = false;
    }
    {
        const KilnOwner c3 = make_owner("find");  // in the main menu: no world at all
        core.calls.clear();
        core.off_tick = core.on_client = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, c3, false) == Revoked::at_tick && core.posted.size() == 1 &&
                  core.client_posted.size() == 1,
              "the main menu: both posted (whichever world steps first)");
        core.server_world = true;  // the player hosts: the client world's step comes first, on the main thread
        std::thread([] { core.client_step(); }).join();
        check(alive(c3) && core.off_tick == 0, "...a hosted session's client step leaves it to the server tick");
        std::thread([] { core.tick(); }).join();
        check(!alive(c3) && core.off_tick == 0 && core.on_client == 0, "...which revokes it on the tick thread");
        core.server_world = false;
    }

    // bisdat's Worst Map (a Greeneye mod on Kiln 32.23): it calls kiln_greeneye_bridge, finds kiln.render through the
    // answer's KilnApi, and stamps each map tile with gpu_frames' `next`, reusing it once `completed` reaches the stamp. On a
    // joined client it hot-reloads (the new generation asks the bridge again with its own token); another mod never reloads.
    // gpu_frames takes no owner: a revoke never refuses it, and the KilnApi and kiln.render tables are Kiln's, for the life
    // of the process, so pointers the old generation cached keep working (only owner-taking calls with its revoked owner are
    // refused from its revoke on).
    {
        kgreeneye::bridge::Tokens mods;
        kgreeneye::bridge::Retiring due;
        int wm1 = 0, wm2 = 0, steady = 0;  // Worst Map's generations 1 and 2; a mod that never reloads
        mods.add(&wm1, "worst-map");
        mods.add(&steady, "steady");
        const auto bridge = [&](const void* token, KilnGreeneyeBridge* b) {
            b->size = KILN_GREENEYE_BRIDGE_V1_SIZE;
            return kgreeneye::bridge::answer(
                token, b, &capi, [&](const void* t, std::string* i) { return mods.find(t, i); },
                [&](const void* t, const std::string&, KilnOwner* out) { return mods.owner(t, out, &make_owner); });
        };
        const auto stamp_and_reuse = [](const KilnApi* api, const KilnRenderApi* cached, const char* what) {
            const auto* render = static_cast<const KilnRenderApi*>(api->service(KilnStr{KILN_RENDER_SERVICE, 11}, 8));
            KilnRenderGpuFrames f{};
            f.size = sizeof f;
            const bool fresh = render && render->header.size >= offsetof(KilnRenderApi, gpu_frames) + sizeof(void*) &&
                               render->gpu_frames(&f) == KILN_OK && f.available == 1 && f.next != 0;
            const uint64_t stamp = f.next;
            gpu_next += 3;  // the game draws on
            KilnRenderGpuFrames g{};
            g.size = sizeof g;
            const bool old = cached && cached->gpu_frames(&g) == KILN_OK && g.available == 1 && g.completed >= stamp;
            check(fresh && old && render == cached, what);
        };
        gpu_next = 10;
        KilnGreeneyeBridge b1{}, s1{};
        check(bridge(&wm1, &b1) == KILN_OK && b1.api == &capi && b1.owner && name_of(b1.owner) == "greeneye:worst-map" &&
                  bridge(&steady, &s1) == KILN_OK && s1.owner && s1.owner != b1.owner,
              "Worst Map: generation 1 and a mod that never reloads each get the Kiln API and an owner of their own");
        const auto* cached = static_cast<const KilnRenderApi*>(b1.api->service(KilnStr{KILN_RENDER_SERVICE, 11}, 8));
        stamp_and_reuse(b1.api, cached, "Worst Map: generation 1 stamps a tile with gpu_frames and reuses it once completed");
        // the hot reload on a joined client: generation 2 starts and takes over (hot.cpp Swap), its owner made for kiln.gate
        // before generation 1's is released (plugin.cpp revoke_generation), then the safe point drains the queue
        mods.add(&wm2, "worst-map");
        due.push(&wm1, true);
        KilnOwner successor = 0;
        mods.owner(&wm2, &successor, &make_owner);
        core.posted.clear();
        core.client_posted.clear();
        due.drain(mods, [&](const void*, KilnOwner owner, bool) { kgreeneye::bridge::release(&capi, &hooks, by, owner, false); });
        KilnGreeneyeBridge b2{}, stale{};
        check(bridge(&wm1, &stale) == KILN_ERR_REVOKED && bridge(&wm2, &b2) == KILN_OK && b2.owner == successor &&
                  b2.owner != b1.owner && b2.api == &capi && alive(b2.owner),
              "Worst Map: after the reload generation 2 asks with its own token and gets its own live owner; generation 1's "
              "token is refused");
        stamp_and_reuse(b2.api, cached, "Worst Map: generation 2 reads gpu_frames, and so does generation 1's cached pointer");
        std::thread([] { core.client_step(); }).join();  // the hop: generation 1's owner is revoked on the client world's step
        check(!alive(b1.owner) && alive(b2.owner) && alive(s1.owner),
              "Worst Map: generation 1's owner is revoked; generation 2's and the other mod's stay");
        stamp_and_reuse(b2.api, cached, "Worst Map: after the revoke gpu_frames still answers (cached pointer and a new lookup)");
        KilnGreeneyeBridge s2{};
        check(bridge(&steady, &s2) == KILN_OK && s2.owner == s1.owner,
              "a Greeneye mod that never reloads keeps its one owner through another mod's reload");
        std::thread([] { core.tick(); }).join();
    }

    // greeneye-run-idle (owner pick 12-06): with KilnApi.run_idle (since 0.2.0-dev.32.24) and plugin.cpp's IdleRevokes, a
    // client with no world live (the main menu) revokes at once on the safe point's thread, inside run_idle; one in a world
    // keeps a third reference that the next UI frames hand to run_idle again, and whichever runs first revokes, once
    {
        kgreeneye::bridge::IdleRevokes idle;
        capi.run_idle = &core_run_idle;
        core.posted.clear();
        core.client_posted.clear();
        const auto revokes = [](KilnOwner o) {
            std::lock_guard l(core.mu);
            return std::count(core.calls.begin(), core.calls.end(), "revoke " + std::to_string(o));
        };
        const KilnOwner m1 = make_owner("find");
        core.calls.clear();
        core.off_tick = core.on_client = core.on_idle = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, m1, false, &idle) == Revoked::now && !alive(m1) &&
                  core.on_idle == 1 && core.off_tick == 0 && core.posted.empty() && core.client_posted.empty() &&
                  idle.size() == 0 &&
                  core.calls == std::vector<std::string>{"hooks " + std::to_string(m1), "revoke " + std::to_string(m1),
                                                         "hooks " + std::to_string(m1)},
              "the main menu: revoked now inside run_idle, then kiln.hooks again; nothing posted, nothing kept");

        core.idle_busy = true; // no world, but another thread's idle task is running
        const KilnOwner busy = make_owner("find");
        check(kgreeneye::bridge::release(&capi, &hooks, by, busy, false, &idle) == Revoked::at_tick &&
                  alive(busy) && revokes(busy) == 0 && idle.size() == 1 && core.posted.size() == 1 && core.client_posted.size() == 1,
              "a busy idle gate: both world posts and the menu retry keep the revoke pending");
        check(idle.retry(by) == 0 && idle.retry(by) == 0 && idle.size() == 1 && alive(busy) && revokes(busy) == 0,
              "...busy UI frames keep the reference and leave the exactly-once flag unset");
        core.idle_busy = false;
        check(idle.retry(by) == 1 && idle.size() == 0 && !alive(busy) && revokes(busy) == 1,
              "...the first free UI frame revokes once and removes its retry entry");
        std::thread([] { core.client_step(); }).join();
        std::thread([] { core.tick(); }).join();
        check(idle.retry(by) == 0 && revokes(busy) == 1 && core.posted.empty() && core.client_posted.empty(),
              "...both world posts and later UI frames do not revoke it again");

        core.client_world = true;  // a joined client in game
        const KilnOwner m2 = make_owner("find");
        core.on_idle = core.on_client = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, m2, false, &idle) == Revoked::at_tick && alive(m2) &&
                  core.posted.size() == 1 && core.client_posted.size() == 1 && idle.size() == 1,
              "a joined client in a world: run_idle refuses; both world posts, and a reference kept for the main menu");
        check(idle.retry(by) == 0 && alive(m2) && idle.size() == 1, "...a UI frame while the world is live keeps it");
        std::thread([] { core.client_step(); }).join();
        check(!alive(m2) && core.on_client == 1 && core.on_idle == 0, "...the client world's step revokes it");
        check(idle.retry(by) == 1 && idle.size() == 0 && revokes(m2) == 1,
              "...and the next UI frame lets go of it without a second revoke");
        std::thread([] { core.tick(); }).join();
        check(revokes(m2) == 1 && core.posted.empty(), "...nor does a later server tick");

        const KilnOwner m3 = make_owner("find");  // a reload in a world, and the player leaves before it steps again
        core.on_idle = core.off_tick = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, m3, false, &idle) == Revoked::at_tick && idle.size() == 1,
              "a reload in a world: kept for the main menu too");
        core.client_world = false;
        check(idle.retry(by) == 1 && !alive(m3) && core.on_idle == 1 && core.off_tick == 0 && idle.size() == 0,
              "...back in the main menu, the first UI frame revokes it inside run_idle");
        core.server_world = core.client_world = true;  // the player hosts right after
        std::thread([] { core.client_step(); }).join();
        std::thread([] { core.tick(); }).join();
        check(revokes(m3) == 1 && core.posted.empty() && core.client_posted.empty(),
              "...and hosting right after runs the world posts without a second revoke");

        const KilnOwner m4 = make_owner("find");  // hosting: Kiln runs mods on the server tick
        check(kgreeneye::bridge::release(&capi, &hooks, by, m4, false, &idle) == Revoked::at_tick && core.posted.size() == 1 &&
                  core.client_posted.empty() && idle.size() == 1,
              "a hosting client: the server tick, and a reference kept for the main menu");
        std::thread([] { core.tick(); }).join();
        check(!alive(m4) && revokes(m4) == 1 && idle.retry(by) == 1 && idle.size() == 0,
              "...the tick revokes it, and the next UI frame lets go of it");
        const KilnOwner m6 = make_owner("find");  // hosting, the game paused (no step advances), then back to the menu
        core.on_idle = core.off_tick = 0;
        check(kgreeneye::bridge::release(&capi, &hooks, by, m6, false, &idle) == Revoked::at_tick && idle.size() == 1,
              "a reload while hosting");
        core.server_world = core.client_world = false;
        check(idle.retry(by) == 1 && !alive(m6) && core.on_idle == 1 && core.off_tick == 0 && revokes(m6) == 1,
              "...left to the main menu before the hosted world ticked again: its first UI frame revokes it");
        core.server_world = core.client_world = true;  // hosting again: the old post runs and revokes nothing more
        std::thread([] { core.tick(); }).join();
        check(revokes(m6) == 1 && core.posted.empty(), "...and the next hosted world's tick does not revoke it again");
        core.server_world = core.client_world = false;

        KilnApi older = capi;  // a core before 0.2.0-dev.32.24: no run_idle in its KilnApi
        older.size = static_cast<uint32_t>(offsetof(KilnApi, run_idle));
        const KilnOwner m5 = make_owner("find");
        core.on_idle = 0;
        check(kgreeneye::bridge::release(&older, &hooks, by, m5, false, &idle) == Revoked::at_tick && alive(m5) &&
                  idle.size() == 0 && core.on_idle == 0,
              "a core without run_idle: the world posts only, as before");
        std::thread([] { core.client_step(); }).join();
        std::thread([] { core.tick(); }).join();
        check(!alive(m5) && revokes(m5) == 1, "...the next world step revokes it");

        // the exactly-once flag under a race (ThreadSanitizer run too): a UI frame's retry and a server tick running the
        // same revoke at once revoke it once, and the last reference frees it (AddressSanitizer: no leak, no use after free)
        core.client_world = true;
        std::vector<KilnOwner> racing;
        for (int i = 0; i != 100; ++i) {
            racing.push_back(make_owner("race"));
            kgreeneye::bridge::release(&capi, nullptr, by, racing.back(), false, &idle);
        }
        core.client_world = false;
        core.idle_always = true;  // the race only: run_idle runs while the tick does
        std::thread ticker([] { core.tick(); });
        idle.retry(by);
        ticker.join();
        std::thread([] { core.client_step(); }).join();
        core.idle_always = false;
        size_t once = 0;
        for (const KilnOwner o : racing) once += !alive(o) && revokes(o) == 1;
        check(once == racing.size() && idle.size() == 0 && core.posted.empty() && core.client_posted.empty(),
              "a revoke run by a UI frame and a server tick at once: revoked once each");
        capi.run_idle = nullptr;
    }
    core.side = KILN_SIDE_SERVER;

    // the retire queue: Swap/Decline queue a generation under the hook owner's locks; a safe point drains it later
    kgreeneye::bridge::Tokens q;
    int r1 = 0, r2 = 0, r3 = 0;
    q.add(&r1, "worst-map");
    q.add(&r2, "worst-map");
    q.add(&r3, "worst-map");
    KilnOwner w1 = 0, w2 = 0;
    q.owner(&r1, &w1, &make_owner);
    q.owner(&r2, &w2, &make_owner);
    Retiring retiring;
    retiring.push(&r1, true);  // superseded: Swap's
    retiring.push(&r3);        // a generation that never asked (a declined start)
    check(q.owner(&r1, &o, &make_owner) == KILN_OK && o == w1 && alive(w1), "queued, not yet retired: still answered");
    std::vector<std::pair<const void*, KilnOwner>> released;
    bool was_superseded = false;
    const size_t drained = retiring.drain(q, [&](const void* t, KilnOwner owner, bool superseded) {
        released.emplace_back(t, owner);
        was_superseded = superseded;
    });
    check(drained == 2 && released.size() == 1 && released[0].first == &r1 && released[0].second == w1 && was_superseded,
          "drain retires every queued generation and releases each owner one had, saying whether it was superseded");
    check(q.owner(&r1, &o, &make_owner) == KILN_ERR_REVOKED && q.owner(&r3, &o, &make_owner) == KILN_ERR_REVOKED,
          "drained generations are refused");
    check(q.owner(&r2, &o, &make_owner) == KILN_OK && o == w2, "a generation not queued keeps its owner");
    released.clear();
    check(retiring.drain(q, [&](const void* t, KilnOwner owner, bool) { released.emplace_back(t, owner); }) == 0 && released.empty(),
          "a drained queue is empty");

    // a bridge call racing the retirement of its generation never leaves a live owner behind (ThreadSanitizer run too)
    {
        kgreeneye::bridge::Tokens race;
        std::vector<int> racers(300);
        for (auto& g : racers) race.add(&g, "racer");
        std::mutex made_mu;
        std::map<const void*, std::set<KilnOwner>> made;  // every owner made, by generation
        auto make_racer = [&](const void* t) {
            return [&, t](const std::string& rid) {
                const KilnOwner m = make_owner(rid);
                std::lock_guard l(made_mu);
                made[t].insert(m);
                return m;
            };
        };
        std::atomic<bool> done{false};
        std::atomic<int> after_retire{0};
        Retiring rq;
        std::vector<std::thread> callers;
        for (int i = 0; i != 3; ++i)
            callers.emplace_back([&, i] {
                for (size_t k = static_cast<size_t>(i); !done; k = (k + 1) % racers.size()) {
                    KilnOwner got = 0;
                    race.owner(&racers[k], &got, make_racer(&racers[k]));
                }
            });
        std::thread retirer([&] {
            for (auto& g : racers) {
                rq.push(&g);
                rq.drain(race, [&](const void*, KilnOwner owner, bool) { kgreeneye::bridge::release(&api, nullptr, 0, owner, true); });
                KilnOwner got = 0;
                if (race.owner(&g, &got, make_racer(&g)) != KILN_ERR_REVOKED || got) ++after_retire;
            }
            done = true;
        });
        retirer.join();
        for (auto& t : callers) t.join();
        size_t made_count = 0, left = 0;
        for (const auto& [t, owners] : made) {
            made_count += owners.size();
            check(owners.size() == 1, "a generation's owner is made once, however many threads ask");
            for (const KilnOwner m : owners) left += alive(m);
        }
        check(after_retire == 0, "after its retirement no call gets an owner for the generation");
        check(left == 0, "every owner made for a retired generation was revoked");
        std::printf("bridge_test: race: %zu of %zu generations asked before their retirement\n", made_count, racers.size());
    }

    std::printf("bridge_test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
