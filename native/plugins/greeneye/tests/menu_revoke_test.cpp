// SPDX-License-Identifier: MIT
// greeneye-run-idle (owner pick 12-06, from the greeneye-menu-revoke probe): a Greeneye hot reload in the main menu revokes
// the old generation's owner at that UI frame, before kiln.ui calls any of its callbacks again. The real
// kgreeneye::bridge::release and IdleRevokes (src/bridge.h) and kiln.ui's real after_frame dispatch (services/ui/game.cpp)
// on a client, with a fake core: KilnApi.post queues for the server world's Pre, post_world(CLIENT) for the client world's
// step (neither steps in the main menu), and run_idle runs its fn while no world is live, as tick.cpp does. owner_revoke
// tells kiln.ui as owner_retire.cpp does.
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "game.cpp"
#include "bridge.h"

namespace kui {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
void logf(int, const char*, ...) {}
void set_error(const char*, ...) {}
void start_drawn(const char*) {}
void chat_input_frame_end(uintptr_t) {}
void chat_click_after_frame(uintptr_t) {}
void input_poll_window() {}
void own_world_poll() {}
void page_after_frame(uintptr_t, uint64_t) {}
void popups_after_frame(uintptr_t, uint64_t) {}
void footer_after_frame(uintptr_t) {}
void scale_after_frame(uintptr_t, uint64_t) {}
void scroll_after_frame(uint64_t) {}
void chat_rich_after_frame() {}
bool in_frame() { return false; }
KilnResult input_feed_subscribe(KilnOwner, KilnUiWindowInputFn, void*, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
// owner_retire.cpp's game part: the owner is gone, its game-UI records go
void retire_owner(KilnOwner owner) {
    {
        auto& g = gone_owners();
        std::lock_guard lk(g.mu);
        if (!g.owners.insert(owner).second) return;
    }
    game_owner_retired(owner);
}
}  // namespace kui

namespace {
std::map<KilnOwner, bool> g_live;
std::map<KilnOwner, int> g_revokes;
std::vector<std::pair<KilnTaskFn, void*>> g_server_q, g_client_q;
uintptr_t g_worlds[KILN_WORLD_KINDS] = {};
int callbacks = 0, idle_runs = 0, checks = 0, failed = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", what); }
}
void KILN_CALL fake_revoke(KilnOwner o) {
    g_live[o] = false;
    ++g_revokes[o];
    kui::retire_owner(o);
}
KilnResult KILN_CALL fake_post(KilnOwner, KilnTaskFn fn, void* user) { return g_server_q.emplace_back(fn, user), KILN_OK; }
KilnResult KILN_CALL fake_post_world(KilnOwner, uint32_t kind, KilnTaskFn fn, void* user) {
    if (kind != KILN_WORLD_CLIENT) return KILN_ERR_INVALID_ARGUMENT;
    return g_client_q.emplace_back(fn, user), KILN_OK;
}
// tick.cpp run_idle: fn now while no world of any kind is live (a world's first step would wait for it)
KilnResult KILN_CALL fake_run_idle(KilnOwner, KilnTaskFn fn, void* user) {
    for (const uintptr_t w : g_worlds)
        if (w) return KILN_ERR_UNAVAILABLE;
    ++idle_runs;
    fn(user);
    return KILN_OK;
}
uint32_t KILN_CALL fake_side() { return KILN_SIDE_CLIENT; }
uintptr_t KILN_CALL fake_world(uint32_t kind) { return kind < KILN_WORLD_KINDS ? g_worlds[kind] : 0; }
bool KILN_CALL fake_on_tick_thread() { return false; }
KilnResult KILN_CALL fake_hooks_revoke(KilnOwner) { return KILN_OK; }
void KILN_CALL old_screen(const KilnUiScreen*, const KilnUiScreen*, void*) { ++callbacks; }
void KILN_CALL old_tick(const KilnUiScreen*, void*) { ++callbacks; }
void KILN_CALL old_frame(uint64_t, void*) { ++callbacks; }
// the old generation's main-menu UI: a screen subscription, a UI tick and a UI frame tick (kiln.ui / kiln.ui.tick)
void old_generation_ui(KilnOwner owner, KilnHandle first) {
    g_live[owner] = true;
    kui::g_screen_subs.push_back({first, owner, &old_screen, nullptr});
    kui::g_tick_subs.push_back({first + 1, owner, &old_tick, nullptr});
    kui::g_ftick_subs.push_back({first + 2, owner, &old_frame, nullptr});
}
// a world step: the server world's Pre (tick.cpp server_step drain_posts) and the client world's (other_step drain_tasks)
void world_steps() {
    std::vector<std::pair<KilnTaskFn, void*>> run;
    run.swap(g_server_q);
    for (auto& [fn, user] : run) fn(user);
    run.clear();
    run.swap(g_client_q);
    for (auto& [fn, user] : run) fn(user);
}
}  // namespace

int main() {
    using kgreeneye::bridge::Revoked;
    KilnApi api{};
    api.size = sizeof api;
    api.abi_version = KILN_ABI_VERSION;
    api.owner_revoke = &fake_revoke;
    api.post = &fake_post;
    api.post_world = &fake_post_world;
    api.side = &fake_side;
    api.world = &fake_world;
    api.on_tick_thread = &fake_on_tick_thread;
    api.run_idle = &fake_run_idle;
    kui::g_api = &api;
    KilnHooksApi hooks{};
    hooks.header.size = sizeof hooks;
    hooks.revoke_owner = &fake_hooks_revoke;
    kgreeneye::bridge::IdleRevokes idle;  // plugin.cpp's; hot.cpp RetireDue retries it at the top of every UI frame
    const KilnOwner by = 7;

    // 1. a reload in the main menu: RetireDue at the top of a main-menu UI frame (hot.cpp UiLoopHook) -> plugin.cpp
    //    revoke_generation -> release; then the rest of that UI frame (game.cpp hk_frame -> after_frame)
    {
        const KilnOwner old = 42;
        old_generation_ui(old, 3);
        callbacks = 0;
        const Revoked how = kgreeneye::bridge::release(&api, &hooks, by, old, false, &idle);
        idle.retry(by);
        kui::after_frame(0);
        std::printf("main menu: release=%d queued=%zu kept=%zu owner_live=%d callbacks=%d\n", static_cast<int>(how),
                    g_server_q.size() + g_client_q.size(), idle.size(), g_live[old] ? 1 : 0, callbacks);
        check(!g_live[old] && g_revokes[old] == 1, "one main-menu UI frame after release: the old generation's owner is revoked");
        check(callbacks == 0, "one main-menu UI frame after release: none of its kiln.ui callbacks ran");
        check(how == Revoked::now && idle_runs == 1, "...revoked at once through KilnApi.run_idle");
        check(g_server_q.empty() && g_client_q.empty() && idle.size() == 0,
              "...so nothing waits for a world: hosting right after has no revoke left to run");
    }

    // 2. a reload on a joined client in a world, and the player leaves to the main menu before the client world steps
    //    again: the menu's next UI frame revokes it, not the next world
    {
        const KilnOwner old = 43;
        old_generation_ui(old, 6);
        g_worlds[KILN_WORLD_CLIENT] = 0xC1;
        g_worlds[KILN_WORLD_PREDICTION] = 0xB1;
        const Revoked how = kgreeneye::bridge::release(&api, &hooks, by, old, false, &idle);
        check(how == Revoked::at_tick && g_live[old] && g_server_q.size() == 1 && g_client_q.size() == 1 && idle.size() == 1,
              "in a world: run_idle refuses, the revoke waits for the client world's step (or a hosted tick), and the menu");
        idle.retry(by);
        check(g_live[old] && idle.size() == 1, "...a UI frame while the world is live leaves it to the world");
        g_worlds[KILN_WORLD_CLIENT] = g_worlds[KILN_WORLD_PREDICTION] = 0;  // back to the main menu, no step in between
        callbacks = 0;
        idle.retry(by);  // RetireDue at the top of the menu's first UI frame
        kui::after_frame(0);
        check(!g_live[old] && g_revokes[old] == 1 && callbacks == 0 && idle.size() == 0,
              "...the first main-menu UI frame revokes it before kiln.ui calls the old generation again");
        g_worlds[KILN_WORLD_SERVER] = 0x5E;  // the player hosts right after: the queued posts run, and revoke nothing more
        g_worlds[KILN_WORLD_CLIENT] = 0xC2;
        world_steps();
        check(g_revokes[old] == 1, "...and the first world steps after it do not revoke it again");
        g_worlds[KILN_WORLD_SERVER] = g_worlds[KILN_WORLD_CLIENT] = 0;
    }

    // 2b. hosting, the game paused (a hosted world steps only when it advances) and the player quits to the main menu
    //     before the hosted world ticks again: the menu's first UI frame revokes it
    {
        const KilnOwner old = 45;
        old_generation_ui(old, 12);
        g_worlds[KILN_WORLD_SERVER] = 0x5F;
        g_worlds[KILN_WORLD_CLIENT] = 0xC3;
        const Revoked how = kgreeneye::bridge::release(&api, &hooks, by, old, false, &idle);
        check(how == Revoked::at_tick && g_live[old] && g_server_q.size() == 1 && g_client_q.empty() && idle.size() == 1,
              "hosting: the revoke waits for the hosted world's tick, and the menu");
        g_worlds[KILN_WORLD_SERVER] = g_worlds[KILN_WORLD_CLIENT] = 0;
        callbacks = 0;
        idle.retry(by);
        kui::after_frame(0);
        check(!g_live[old] && g_revokes[old] == 1 && callbacks == 0 && idle.size() == 0,
              "...quit to the main menu before that tick: its first UI frame revokes it before kiln.ui calls it again");
        g_worlds[KILN_WORLD_SERVER] = 0x60;
        world_steps();
        check(g_revokes[old] == 1, "...and the next hosted world's tick does not revoke it again");
        g_worlds[KILN_WORLD_SERVER] = 0;
    }

    // 3. a core before 0.2.0-dev.32.24 (no run_idle in its KilnApi): the revoke waits for a world step, as in 32.24's
    //    first form
    {
        KilnApi older = api;
        older.size = static_cast<uint32_t>(offsetof(KilnApi, run_idle));
        const KilnOwner old = 44;
        old_generation_ui(old, 9);
        const int runs = idle_runs;
        const Revoked how = kgreeneye::bridge::release(&older, &hooks, by, old, false, &idle);
        idle.retry(by);
        check(how == Revoked::at_tick && g_live[old] && idle.size() == 0 && idle_runs == runs,
              "a core without run_idle: run_idle is never called, the revoke waits for the next world's step");
        world_steps();
        check(!g_live[old] && g_revokes[old] == 1, "...which revokes it");
    }

    std::printf("menu_revoke_test: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
