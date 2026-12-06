// SPDX-License-Identifier: MIT
// Exercise the real game-UI snapshot dispatch when an earlier callback retires another owner.
#include <memory>
#include "../game.cpp"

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
void native_images::ui_frame() {}
bool in_frame() { return false; }
KilnResult input_feed_subscribe(KilnOwner, KilnUiWindowInputFn, void*, KilnHandle*) { return KILN_ERR_UNAVAILABLE; }
void retire_test_owner(KilnOwner owner) {
    {
        auto& g = gone_owners();
        std::lock_guard lk(g.mu);
        g.owners.insert(owner);
    }
    game_owner_retired(owner);
}
}

namespace {
int entries = 0, screens = 0, ticks = 0, frames = 0, live = 0, checks = 0, failed = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) { ++failed; std::printf("FAIL %s\n", what); }
}
void KILN_CALL retire_entry(KilnHandle, void*) { kui::retire_test_owner(42); }
void KILN_CALL dead_entry(KilnHandle, void*) { ++entries; }
void KILN_CALL dead_screen(const KilnUiScreen*, const KilnUiScreen*, void*) { ++screens; }
void KILN_CALL dead_tick(const KilnUiScreen*, void*) { ++ticks; }
void KILN_CALL dead_frame(uint64_t, void*) { ++frames; }
void KILN_CALL live_tick(const KilnUiScreen*, void*) { ++live; }
}

int main() {
    using namespace kui;
    const std::string text = "test";
    g_entries.push_back({1, 1, KILN_UI_MENU_MAIN, 0, 1, &retire_entry, nullptr, &text, 0, 0});
    g_entries.push_back({2, 42, KILN_UI_MENU_MAIN, 0, 2, &dead_entry, nullptr, &text, 0, 0});
    g_screen_subs.push_back({3, 42, &dead_screen, nullptr});
    g_tick_subs.push_back({4, 42, &dead_tick, nullptr});
    g_ftick_subs.push_back({5, 42, &dead_frame, nullptr});
    g_tick_subs.push_back({6, 1, &live_tick, nullptr});
    g_pending = {1, 2};
    after_frame(0);
    check(entries == 0, "a retired menu activation in the snapshot is skipped");
    check(screens == 0, "a retired screen callback in the snapshot is skipped");
    check(ticks == 0, "a retired UI-tick callback in the snapshot is skipped");
    check(frames == 0, "a retired frame-tick callback in the snapshot is skipped");
    check(live == 1 && g_entries.size() == 1 && g_tick_subs.size() == 1 && g_screen_subs.empty() && g_ftick_subs.empty(),
          "retirement removes only the dead owner's live records");
    after_frame(0);
    check(live == 2 && entries + screens + ticks + frames == 0, "later frames still call only the live owner");
    std::printf("game_retire_host_test: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
