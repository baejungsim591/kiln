// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.ui: the game's own UI (docs/re/game-ui.md, sigdb/symbols/client.d/ui.json).
//  - GameUiFrame: the game's UI update, once per UI frame on the UI thread (also in the main menu). After it Kiln reads
//    the UI state (keen::UiState, keen::HudScreenType, the interaction entity, the crafting menu's selection, the
//    text language), delivers menu-entry activations, screen changes and UI ticks.
//  - MainMenuEntry / SystemMenuEntry: the game's menu-entry renderers (immediate mode: the call draws the entry, takes
//    part in focus and gamepad/keyboard navigation and returns true on activation). Called from the menu builders'
//    Settings entry (identified by the call's return address), Kiln first draws its own entries through the same
//    renderer. Technique credit: ShroudForge 1.7.6 (MIT, modules/game-runtime/native/
//    main-menu/manage_native_main_menu.cpp), which put a "ShroudForge" entry before the main menu's Settings entry
//    the same way (there by patching the two call sites; here by one inline hook on the renderer).
//  - CraftingMenu: the crafting menu builder, every frame while a crafting menu is open: station entity and the
//    selected recipe.
#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "hud_screens.h"
#include "kiln_game_enum.hpp"
#include "kiln_hook.hpp"
#include "menu_rows.h"
#include "menu_site.h"
#include "native_images.h"
#include "overlay_guard_runtime.h"
#include "ui.h"
#include "ui_text.h"
#include "theme.h"

namespace kui {
namespace {
// The Mods entry's caption with the overlay drawing off ("Mods: <why>", in the language of Kiln's texts): interned, so the
// menu hooks on the UI thread read a stable string while set_texts swaps it
std::atomic<const std::string*> g_native_mods_status{nullptr};

// ---- layout (sigdb) ----
struct Layout {
    uintptr_t ui_app = 0;           // ui/UiApp: the UI frame context while a UI frame runs, else stale/null
    int64_t ui_data = 0;            // ctx + ui.data -> GameUiData*
    int64_t sys_data = 0;           // GameUiFrame's first argument + sys.data -> GameUiData*
    int64_t state_ui = 0;           // *(GameUiData) = state; + state.ui_state: u8 keen::UiState
    int64_t state_play = 0;         // state + state.play -> play data
    int64_t play_hud = 0;           // play + play.hud_screen: u8 keen::HudScreenType
    int64_t play_interaction = 0;   // play + play.interaction: u32 (the station's keen::WorkshopId at a crafting station [rt])
    int64_t play_target = 0;        // play + play.target: u32 entity the screen is about (0: the constant did not resolve)
    int64_t data_loca = 0;          // GameUiData + data.loca_pool -> LocaPool*
    int64_t loca_language = 0;      // LocaPool + content/loca.language: u32 keen::LanguageId
    int64_t craft_recipe = 0;       // GameUiData + data.craft_recipe: u32 (the player's own crafting menu)
    int64_t station_recipe = 0;     // GameUiData + data.station_recipe -> u32* (a station's)
    uintptr_t main_ret_a = 0, main_ret_b = 0, sys_ret = 0;
    uintptr_t image_lo = 0, image_hi = 0;  // the game's executable image (menu_site.h)
    bool screens = false, main_menu = false, system_menu = false, crafting = false, language = false;
} L;

// ---- the game's text and menu-entry arguments ----
struct GameText {  // the UI's string view: UTF-8, byte length, FNV-1a 64 of the bytes (sign-extended, like the game)
    const char* p;
    uint64_t n;
    uint64_t fnv;
};
static_assert(sizeof(GameText) == 24);
struct MainDesc {  // MainMenuEntry's descriptor: text + 8 option bytes (copied from the entry Kiln draws before)
    GameText text;
    uint8_t options[8];
};
static_assert(sizeof(MainDesc) == 32);

uint64_t fnv64(const char* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(p[i])));
        h *= 0x100000001b3ull;
    }
    return h;
}

// Labels live for the process (the UI may keep a pointer to a drawn string until it renders): interned, never freed.
std::mutex g_text_mu;
std::deque<std::string> g_text_arena;
std::unordered_map<std::string, const std::string*> g_text_index;
const std::string* intern(KilnStr s) {
    std::string v(s.ptr ? s.ptr : "", s.ptr ? s.len : 0);
    std::lock_guard lk(g_text_mu);
    auto it = g_text_index.find(v);
    if (it != g_text_index.end()) return it->second;
    g_text_arena.push_back(v);
    const std::string* p = &g_text_arena.back();
    g_text_index.emplace(v, p);
    return p;
}

GameText status_text() {
    const std::string* s = g_native_mods_status.load(std::memory_order_acquire);
    static const std::string empty;
    if (!s) s = &empty;
    return GameText{s->c_str(), s->size(), fnv64(s->data(), s->size())};
}

struct Entry {
    KilnHandle handle;
    KilnOwner owner;
    uint32_t menu;
    int32_t order;
    uint64_t seq;
    KilnUiMenuFn fn;
    void* user;
    const std::string* text;  // interned
    uint64_t fnv;
    uint32_t flags;
};
std::mutex g_mu;  // entries, subscribers, pending
std::vector<Entry> g_entries;
uint64_t g_seq = 0;
std::atomic<uint64_t> g_entries_version{0};

struct ScreenSub {
    KilnHandle handle;
    KilnOwner owner;
    KilnUiScreenFn fn;
    void* user;
};
struct TickSub {
    KilnHandle handle;
    KilnOwner owner;
    KilnUiTickFn fn;
    void* user;
};
struct FrameTickSub {
    KilnHandle handle;
    KilnOwner owner;
    KilnUiFrameTickFn fn;
    void* user;
};
std::vector<ScreenSub> g_screen_subs;
std::vector<TickSub> g_tick_subs;
std::vector<FrameTickSub> g_ftick_subs;
std::vector<KilnHandle> g_pending;  // activated entries, delivered after the frame
std::atomic<uint64_t> g_draws{0}, g_clicks{0}, g_frames{0};

// last frame's screen (any thread reads a copy)
std::mutex g_screen_mu;
KilnUiScreen g_screen{};
KilnUiScreen g_prev{};
bool g_have_prev = false;

// crafting menu this frame (UI thread only)
struct Craft {
    uint64_t frame = 0;
    uint8_t kind = 0;
    uint32_t station = 0;
    uint32_t recipe = 0;
} g_craft;
std::atomic<uint32_t> g_workshop{0};
std::atomic<uint32_t> g_workshop_station{0xFFFFFFFFu};  // the station the workshop was seen with
thread_local bool t_in_builder = false;                 // inside the crafting menu builder (its list lookups)
thread_local uint32_t t_builder_station = 0;
uint64_t g_frame_no = 0;
DWORD g_ui_thread = 0;

kiln::RawHook g_frame_hook, g_main_hook, g_sys_hook, g_craft_hook;
KilnHandle g_builtin[2] = {0, 0};  // Kiln's own "Mods" entries (main menu, pause menu)
using MainEntryFn = bool(__fastcall*)(void*, const MainDesc*);
using SysEntryFn = bool(__fastcall*)(const GameText*, uint8_t, uint8_t);

// ---- guarded reads (no C++ objects in these frames: __try) ----
template <typename T>
bool rd(uintptr_t a, T& out) {
    if (a < 0x10000) return false;
    __try {
        out = *reinterpret_cast<const T*>(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct Raw {
    uint8_t ui_state, hud;
    uint32_t interaction, language;
    uint32_t target;  // play.target, read only while a chest-style transfer screen shows (target_screen)
};

// keen::HudScreenType FactoryCrafting: a production station's screen (kiln, smelter, loom). The game draws it with its
// chest-style transfer screen (PlayStateUi -> 0xb9d0f0 mode 2 on 26430625), not with CraftingMenu (docs/re/game-ui.md
// section 5): no builder frame names it, so Kiln.Ui reports it from the HUD screen, play.interaction and play.target.
// The screens PlayStateUi's switch (0xc61135) sends to the chest-style transfer screen 0xb9d0f0, which finds the other
// inventory by play.target: StorageChest (mode 0), CommerceProductChest (mode 1), FactoryCrafting (mode 2). Since
// 0.2.0-dev.30 (kiln.ui.inventory's screen view: a chest's entity) for all three; before, the factory only. Since
// 0.2.0-dev.32.16 their numbers come from the build's reflection by name (hud_screens.h; game_ready), published once.
hud_screens::TargetScreens g_hud_targets;
std::atomic<bool> g_hud_targets_read{false};
bool target_screen(uint8_t hud) {
    return g_hud_targets_read.load(std::memory_order_acquire) && hud_screens::is_target(g_hud_targets, hud);
}
std::atomic<uint32_t> g_target{0};  // play.target of the last UI frame while a target_screen showed, else 0

bool read_state(uintptr_t sys10, Raw* r) {
    r->ui_state = r->hud = 0;
    r->interaction = r->language = r->target = 0;
    uintptr_t data = 0, state = 0, play = 0;
    if (!rd(sys10 + L.sys_data, data) || !data) return false;
    if (!rd(data, state) || !state) return true;  // no state yet
    rd(state + L.state_ui, r->ui_state);
    if (rd(state + L.state_play, play) && play && r->ui_state == KILN_UI_STATE_PLAY) {
        rd(play + L.play_hud, r->hud);
        rd(play + L.play_interaction, r->interaction);
        if (target_screen(r->hud) && L.play_target) rd(play + L.play_target, r->target);
    }
    if (L.language) {
        uintptr_t pool = 0;
        if (rd(data + L.data_loca, pool) && pool) rd(pool + L.loca_language, r->language);
    }
    return true;
}

// The crafting menu's selected recipe, right after its builder ran (the UI context is still current).
uint32_t read_craft_recipe(uint32_t station) {
    uintptr_t ctx = 0, data = 0;
    if (!rd(L.ui_app, ctx) || !ctx || !rd(ctx + L.ui_data, data) || !data) return 0;
    uint32_t id = 0;
    if (!station) {
        rd(data + L.craft_recipe, id);
    } else {
        uintptr_t slot = 0;
        if (rd(data + L.station_recipe, slot) && slot) rd(slot, id);
    }
    return id;
}

// ---- guarded subscriber calls ----
bool call_entry(KilnUiMenuFn fn, KilnHandle h, void* user) {
    __try {
        fn(h, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool call_screen(KilnUiScreenFn fn, const KilnUiScreen* a, const KilnUiScreen* b, void* user) {
    __try {
        fn(a, b, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool call_tick(KilnUiTickFn fn, const KilnUiScreen* a, void* user) {
    __try {
        fn(a, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool call_ftick(KilnUiFrameTickFn fn, uint64_t frame, void* user) {
    __try {
        fn(frame, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool same_screen(const KilnUiScreen& a, const KilnUiScreen& b) {
    return a.ui_state == b.ui_state && a.hud_screen == b.hud_screen && a.crafting == b.crafting &&
           a.interaction == b.interaction && a.station == b.station && a.workshop == b.workshop && a.recipe == b.recipe &&
           a.language == b.language;
}

const char* state_name(uint8_t s) {
    static const char* names[] = {"None", "Preload", "PreGame", "Load", "LoreIntro", "LoreOutro", "Credits", "Play"};
    return s < 8 ? names[s] : "?";
}

// Which mods' entries the menus draw (menu_rows.h; KILN_UI_MENU_SHOW_*, set by Kiln.Ui from Kiln's setting).
std::atomic<uint32_t> g_shown{menu_rows::kNativeDefault};  // ALWAYS until Kiln.Ui (which lists them) says otherwise

bool is_builtin(const Entry& e) { return e.handle && (e.handle == g_builtin[0] || e.handle == g_builtin[1]); }
bool visible(const Entry& e) { return !(e.flags & KILN_UI_ENTRY_HIDDEN) && e.text && !e.text->empty(); }
bool drawing_order(const Entry& a, const Entry& b) { return a.order != b.order ? a.order < b.order : a.seq < b.seq; }

// The visible entries of one menu, in order (snapshot under the lock).
std::vector<Entry> visible_of(uint32_t menu) {
    std::vector<Entry> out;
    std::lock_guard lk(g_mu);
    for (const Entry& e : g_entries)
        if (e.menu == menu && visible(e)) out.push_back(e);
    std::stable_sort(out.begin(), out.end(), drawing_order);
    return out;
}

// Can this menu scroll in this process (menu_rows.h's `scrolls`)? Only the pause menu, while menu_scroll.cpp is on.
// Since dev.29 the pause menu is wrapped by the rows' height (menu_scroll.h), so AUTO draws every mod's row whether
// this call is wrapped or not: the rows must not change with the wrap, or the height read in one state would not hold
// in the other (wrapped: every row, too tall; unwrapped: the rule few, fits; and back).
bool scrolls(uint32_t menu) { return menu == KILN_UI_MENU_PAUSE && scroll_on(); }

// The entries one menu draws in this builder call: Kiln's own Mods entry always, the mods' as the mode says
// (menu_rows.h).
std::vector<Entry> entries_of(uint32_t menu) {
    return menu_rows::pick(visible_of(menu), g_shown.load(std::memory_order_relaxed), is_builtin, scrolls(menu));
}

void activated(KilnHandle h) {
    g_clicks.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lk(g_mu);
    if (g_pending.size() < 64) g_pending.push_back(h);
}

// ---- hooks ----
// Is this renderer call the main menu's Settings entry (menu_site.h)? `r` is the renderer's return address and `frame`
// this detour's own return-address slot. Another module that patched the game's Settings calls (ShroudForge's native
// runtime) calls the renderer from its own code; the game's return address is then above that module's frame. The
// slot holding `r` is looked for first (kiln.hooks may run code of its own between the renderer and this detour).
menu_site::OncePerFrame g_wrapped_frame;  // UI thread
std::atomic<bool> g_wrapped_said{false};

void say_wrapped(uintptr_t r) {
    if (g_wrapped_said.exchange(true)) return;
    char where[96] = "code of no module";
    HMODULE mod = nullptr;
    wchar_t path[1024];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(r), &mod) && mod) {
        const DWORD n = GetModuleFileNameW(mod, path, 1024);
        const wchar_t* name = path;
        for (DWORD i = 0; i < n && i < 1024; ++i)
            if (path[i] == L'\\' || path[i] == L'/') name = path + i + 1;
        char narrow[64] = "";
        if (n && n < 1024) WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof narrow - 1, nullptr, nullptr);
        std::snprintf(where, sizeof where, "%s+0x%llx", narrow[0] ? narrow : "a module",
                      static_cast<unsigned long long>(r - reinterpret_cast<uintptr_t>(mod)));
    }
    logf(KILN_LOG_INFO, "ui: the main menu's Settings entry is drawn through %s (it patched the game's call): Kiln's menu "
                        "entries are drawn before it all the same", where);
}

bool settings_entry(uintptr_t r, const uintptr_t* frame) {
    menu_site::Where w;
    w.caller = r;
    w.site[0] = L.main_ret_a;
    w.site[1] = L.main_ret_b;
    w.image_lo = L.image_lo;
    w.image_hi = L.image_hi;
    ULONG_PTR lo = 0, hi = 0;
    GetCurrentThreadStackLimits(&lo, &hi);
    const auto* top = reinterpret_cast<const uintptr_t*>(hi);
    if (frame && reinterpret_cast<ULONG_PTR>(frame) >= lo && frame < top) {
        const uintptr_t* slot = nullptr;  // where the renderer's return address is
        for (const uintptr_t* p = frame; p < top && p < frame + 64; ++p)
            if (*p == r) { slot = p; break; }
        if (slot) {
            w.above = slot + 1;
            w.slots = static_cast<size_t>(top - w.above);
        }
    }
    const menu_site::Call call = menu_site::classify(w);
    if (call == menu_site::Call::wrapped) say_wrapped(r);
    return menu_site::draws(call, g_wrapped_frame, g_frame_no);  // a second call in a frame (a wrapper's, a mod's detour's) draws no second set
}

bool __fastcall hk_main_entry(void* state, const MainDesc* d) {
    const uintptr_t r = g_main_hook.caller();  // the renderer's return address, read before the original
    if (d && settings_entry(r, static_cast<const uintptr_t*>(_AddressOfReturnAddress()))) {
        start_drawn("the main menu");  // progress.json: once (an atomic test on later frames)
        page_main_menu_drawn(state);  // a menu-key request for the main-menu page is served here (menu_page.cpp)
        for (const Entry& e : entries_of(KILN_UI_MENU_MAIN)) {
            MainDesc c = *d;  // the Settings entry's option bytes: same style, same behaviour
            // Full page contents require ImGui. Keep the same native row/slot and
            // toggle its status caption, never an empty Credits page or extra row.
            // With the drawing on, the row's own text and its hash as they were made (nothing changes for a normal start).
            // After Kiln's menu fell back to the game's own rows (no frame of the overlay showed), as with the drawing off.
            if (!menu_in_overlay() && g_menu_open.load() && e.handle == g_builtin[0])
                c.text = status_text();
            else
                c.text = GameText{e.text->c_str(), e.text->size(), e.fnv};
            g_draws.fetch_add(1, std::memory_order_relaxed);
            if (!g_main_hook.call<bool>(state, &c)) continue;
            // Kiln's own MODS entry: the game's own page switch, here as the game does for its entries (menu_page.cpp). The
            // page is Kiln's menu in the overlay too: watched for a frame of it on the screen (overlay_menu_ask)
            if (e.handle == g_builtin[0] && overlay_menu_ask() && page_open_from_entry(state)) {
                g_clicks.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            activated(e.handle);
        }

    }
    return g_main_hook.call<bool>(state, d);
}

bool __fastcall hk_sys_entry(const GameText* t, uint8_t p2, uint8_t attention) {
    const uintptr_t ret = g_sys_hook.caller();  // the game's call site, read before the original
    if (t && ret == L.sys_ret) {
        uint32_t rows = 0;
        for (const Entry& e : entries_of(KILN_UI_MENU_PAUSE)) {
            ++rows;
            const bool status_row = !menu_in_overlay() && g_menu_open.load() && e.handle == g_builtin[1];
            const GameText c = status_row
                ? status_text()
                : GameText{e.text->c_str(), e.text->size(), e.fnv};
            g_draws.fetch_add(1, std::memory_order_relaxed);
            if (g_sys_hook.call<bool>(&c, p2, static_cast<uint8_t>((e.flags & KILN_UI_ENTRY_ATTENTION) ? 1 : 0)))
                activated(e.handle);
        }
        scroll_rows_drawn(rows);  // Kiln's rows count among the pause menu's entries (menu_scroll.cpp)
    }
    // the scrolling pause menu's height probes: before the menu's first entry and after its last (menu_scroll.cpp)
    scroll_entry_next();
    const bool chosen = g_sys_hook.call<bool>(t, p2, attention);
    scroll_entry_drawn(chosen);
    return chosen;
}

void* __fastcall hk_craft(uint64_t packed, int32_t select) {
    const uint32_t station = static_cast<uint32_t>(packed >> 32);
    t_in_builder = true;
    t_builder_station = station;
    void* r = g_craft_hook.call<void*>(packed, select);
    t_in_builder = false;
    g_craft.frame = g_frame_no + 1;  // the frame being built (g_frame_no counts finished frames)
    g_craft.kind = ((packed >> 8) & 0xFF) == 1 ? KILN_UI_CRAFTING_JOURNAL : KILN_UI_CRAFTING_MENU;
    g_craft.station = station;
    g_craft.recipe = read_craft_recipe(station);
    return r;
}

void after_frame(uintptr_t sys10) {
    // Issue #44: end of the game's UI frame decides whether chat really has edit focus.
    chat_input_frame_end(sys10);
    chat_click_after_frame(sys10);  // issue #44 phase 3: this frame's clickable lines, after the chat field's rectangle
    if (!overlay_drawing_on()) input_poll_window();
    own_world_poll();  // kiln.ui.input: a press owned in a world that ended is nobody's now (input_own.cpp)
    ++g_frame_no;
    g_frames.store(g_frame_no, std::memory_order_relaxed);
    page_after_frame(sys10, g_frame_no);
    popups_after_frame(sys10, g_frame_no);  // the game's popup panels this frame drew (popups.cpp)
    footer_after_frame(sys10);  // the canvas for the mark next to Kiln's line in the main menu's footer (menu_footer.cpp)
    scale_after_frame(sys10, g_frame_no);  // the game's canvas: kiln.ui.theme's one UI scale (ui_scale.cpp)
    scroll_after_frame(g_frame_no);  // the scrolling pause menu's crash guard (menu_scroll.cpp)
    chat_rich_after_frame();  // rich chat lines: pins, their crash guard (chat_rich.cpp)
    g_ui_thread = GetCurrentThreadId();
    Raw raw{};
    const bool ok = read_state(sys10, &raw);
    KilnUiScreen s{};
    s.size = sizeof s;
    s.available = ok ? 1 : 0;
    s.ui_state = raw.ui_state;
    s.hud_screen = raw.ui_state == KILN_UI_STATE_PLAY ? raw.hud : 0;
    s.interaction = raw.interaction;
    s.language = raw.language;
    s.ui_thread = g_ui_thread;
    s.frame = g_frame_no;
    // a factory's station, a chest: the game may write play.target a frame after the screen opens; a change of it is a
    // change of the screen (subscribers read it again through screen_target)
    const uint32_t target = target_screen(s.hud_screen) ? raw.target : 0;
    const bool target_changed = g_target.exchange(target, std::memory_order_relaxed) != target;
    // the builder runs every frame while a crafting menu shows; a frame or two without it (a tab transition) is not a close
    if (g_craft.frame && g_craft.frame + 3 > g_frame_no) {
        s.crafting = g_craft.kind;
        s.station = g_craft.station;  // the builder's station argument is the station's workshop id [rt]
        s.recipe = g_craft.recipe;
        s.workshop = g_craft.station;
        if (g_workshop_station.load(std::memory_order_relaxed) == g_craft.station) s.workshop = g_workshop.load(std::memory_order_relaxed);
    }
    KilnUiScreen before{};
    bool changed = false;
    {
        std::lock_guard lk(g_screen_mu);
        before = g_screen;
        changed = !g_have_prev || !same_screen(before, s) || target_changed;
        g_prev = before;
        g_screen = s;
        g_have_prev = true;
    }
    if (changed && s.ui_state == KILN_UI_STATE_PLAY) start_drawn("the first world frame");  // a start straight into a world
    if (changed) {
        logf(KILN_LOG_DEBUG, "ui: game screen %s hud %u interaction %u crafting %u station %u workshop %08x recipe %08x language %u (frame %llu, thread %lu)",
             state_name(s.ui_state), s.hud_screen, s.interaction, s.crafting, s.station, s.workshop, s.recipe, s.language,
             static_cast<unsigned long long>(s.frame), static_cast<unsigned long>(s.ui_thread));
        if (before.ui_state != s.ui_state || before.hud_screen != s.hud_screen)
            logf(KILN_LOG_INFO, "ui: game screen %s/%u -> %s/%u", state_name(before.ui_state), before.hud_screen, state_name(s.ui_state),
                 s.hud_screen);
    }
    // activations of Kiln's menu entries (drawn during this frame)
    std::vector<KilnHandle> pending;
    std::vector<Entry> entries;
    std::vector<ScreenSub> ssubs;
    std::vector<TickSub> tsubs;
    std::vector<FrameTickSub> fsubs;
    {
        std::lock_guard lk(g_mu);
        pending.swap(g_pending);
        if (!pending.empty()) entries = g_entries;
        if (changed) ssubs = g_screen_subs;
        tsubs = g_tick_subs;
        fsubs = g_ftick_subs;
    }
    for (KilnHandle h : pending) {
        for (const Entry& e : entries) {
            if (e.handle != h || !e.fn || owner_gone(e.owner)) continue;  // a copied entry may have retired since the snapshot
            logf(KILN_LOG_INFO, "ui: menu entry '%s' activated", e.text ? e.text->c_str() : "");
            if (!call_entry(e.fn, h, e.user)) set_error("a menu entry callback faulted");
        }
    }
    if (changed)
        for (const ScreenSub& x : ssubs)
            if (!owner_gone(x.owner) && !call_screen(x.fn, &s, &before, x.user)) {
                set_error("a screen callback faulted; removed");
                std::lock_guard lk(g_mu);
                std::erase_if(g_screen_subs, [&](const ScreenSub& y) { return y.handle == x.handle; });
            }
    for (const TickSub& x : tsubs)
        if (!owner_gone(x.owner) && !call_tick(x.fn, &s, x.user)) {
            set_error("a UI tick callback faulted; removed");
            std::lock_guard lk(g_mu);
            std::erase_if(g_tick_subs, [&](const TickSub& y) { return y.handle == x.handle; });
        }
    for (const FrameTickSub& x : fsubs)
        if (!owner_gone(x.owner) && !call_ftick(x.fn, s.frame, x.user)) {
            set_error("a UI frame tick callback faulted; removed");
            std::lock_guard lk(g_mu);
            std::erase_if(g_ftick_subs, [&](const FrameTickSub& y) { return y.handle == x.handle; });
        }
}

void __fastcall hk_frame(void* sys10, void* p2) {
    popups_frame_begin();
    g_frame_hook.call<void>(sys10, p2);
    after_frame(reinterpret_cast<uintptr_t>(sys10));
    kui::native_images::ui_frame();  // the UI ids of Kiln's native images going back (nothing when it has none)
}

// ---- kiln.craftmenu: the workshop of the crafting menu being built ----
void KILN_CALL on_craftmenu(const KilnCraftMenuInfo* info, void*) {
    if (!info) return;
    if (!t_in_builder) return;  // another menu's lookup (the journal's recipe overview)
    g_workshop.store(info->workshop, std::memory_order_relaxed);
    g_workshop_station.store(t_builder_station, std::memory_order_relaxed);
}

// Kiln's own "Mods" entry in both menus: opens the Kiln menu (works without the managed host). In the main menu with
// feature ui.menu_page and a host, the entry hook opens the game page instead and this is not called. In the overlay the
// menu is watched for a frame of it on the screen (overlay_menu_ask). With the drawing off (a switch, the crash guard,
// Streamline, OptiScaler, or off since), or after Kiln's menu fell back because no frame of the overlay showed, the entry
// toggles its caption in the game's own menu instead: the game's own Mods rows, never a menu that cannot be seen.
void KILN_CALL on_builtin(KilnHandle, void*) {
    if (overlay_menu_ask()) g_menu_open = true;
    else g_menu_open = !g_menu_open.load();
    logf(KILN_LOG_DEBUG, "ui: Kiln menu opened from the game's menu");
}
KilnResult game_menu_add_impl(KilnOwner owner, uint32_t menu, int32_t order, KilnStr text, KilnUiMenuFn fn, void* user, KilnHandle* out);
void add_builtin_entries() {
    const std::string mods = text::get("native.menu.mods");  // English until Kiln.Ui hands the player's language over
    const KilnStr t{mods.data(), mods.size()};
    if (L.main_menu) game_menu_add_impl(g_owner, KILN_UI_MENU_MAIN, 1000, t, &on_builtin, nullptr, &g_builtin[0]);
    if (L.system_menu) game_menu_add_impl(g_owner, KILN_UI_MENU_PAUSE, 1000, t, &on_builtin, nullptr, &g_builtin[1]);
}

// The Mods entry's caption while Kiln's menu is not drawn by the overlay: its drawing off from the start
// (g_overlay_reason), turned off during this session (overlay_off_reason: ui.cpp overlay_turned_off), or the menu fell
// back because no frame of the overlay showed (overlay_menu_ask). Made with the drawing on too, so that the caption is
// there the moment the menu falls back (from a pool thread, while the menus draw).
void set_mods_status() {
    static const std::string not_shown = "Kiln's overlay did not appear";
    const std::string& reason = overlay_failed() ? overlay_off_reason() : overlay_drawing_on() ? not_shown : g_overlay_reason;
    const std::string s = text::fill(text::get("native.menu.mods_off"), {{"reason", reason}});
    g_native_mods_status.store(intern(KilnStr{s.data(), s.size()}), std::memory_order_release);
}

bool sym(const char* n, uintptr_t* out) {
    return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out;
}
bool cst(const char* n, int64_t* out) { return g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; }
bool feat(const char* n) { return g_api->feature(KilnStr{n, std::strlen(n)}); }

}  // namespace

bool game_install() {
    set_mods_status();
    uintptr_t frame_fn = 0, main_fn = 0, sys_fn = 0, craft_fn = 0;
    L.screens = feat("ui.screens") && sym("ui/GameUiFrame", &frame_fn) && cst("ui/sys.data", &L.sys_data) &&
                cst("ui/state.ui_state", &L.state_ui) && cst("ui/state.play", &L.state_play) &&
                cst("ui/play.hud_screen", &L.play_hud) && cst("ui/play.interaction", &L.play_interaction);
    if (!L.screens) {
        logf(KILN_LOG_WARN, "ui: game screens unavailable on this build (feature ui.screens off): no menu entries, no screen events");
        return false;
    }
    // the entity of a factory screen (0.2.0-dev.29.15): optional; without it Kiln.Ui reports a factory screen with no station
    if (!cst("ui/play.target", &L.play_target) || L.play_target <= 0 || L.play_target > 0x100000) {
        L.play_target = 0;
        logf(KILN_LOG_INFO, "ui: a factory screen's station is not read on this build (constant ui/play.target did not resolve): "
                            "Kiln.Ui reports factory screens without their station");
    }
    L.language = feat("ui.language") && cst("ui/data.loca_pool", &L.data_loca) && cst("content/loca.language", &L.loca_language);
    L.main_menu = feat("ui.main_menu") && sym("ui/MainMenuEntry", &main_fn) && sym("ui/MainMenuSettingsA", &L.main_ret_a) &&
                  sym("ui/MainMenuSettingsB", &L.main_ret_b);
    L.system_menu = feat("ui.system_menu") && sym("ui/SystemMenuEntry", &sys_fn) && sym("ui/SystemMenuSettings", &L.sys_ret);
    // the game's image: a renderer call from outside it may be a wrapper of the Settings call (menu_site.h)
    if (const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr))) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew < 4096) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                L.image_lo = reinterpret_cast<uintptr_t>(base);
                L.image_hi = L.image_lo + nt->OptionalHeader.SizeOfImage;
            }
        }
    }
    L.crafting = feat("ui.crafting") && sym("ui/CraftingMenu", &craft_fn) && sym("ui/UiApp", &L.ui_app) &&
                 cst("ui/ui.data", &L.ui_data) && cst("ui/data.craft_recipe", &L.craft_recipe) &&
                 cst("ui/data.station_recipe", &L.station_recipe);
    g_frame_hook.install(g_api, g_owner, frame_fn, reinterpret_cast<void*>(&hk_frame), "ui/GameUiFrame");
    if (!g_frame_hook) {
        logf(KILN_LOG_ERROR, "ui: hooking the game's UI frame failed: no game-UI integration");
        L.screens = L.main_menu = L.system_menu = L.crafting = false;
        return false;
    }
    if (L.main_menu) {
        g_main_hook.install(g_api, g_owner, main_fn, reinterpret_cast<void*>(&hk_main_entry), "ui/MainMenuEntry");
        L.main_menu = static_cast<bool>(g_main_hook);
    }
    const bool page = page_install(L.main_menu);
    const bool popups = popups_install();  // the game's popup panels, for Ui.Inventory's marks (issue 117)
    if (L.system_menu) {
        g_sys_hook.install(g_api, g_owner, sys_fn, reinterpret_cast<void*>(&hk_sys_entry), "ui/SystemMenuEntry");
        L.system_menu = static_cast<bool>(g_sys_hook);
    }
    if (L.system_menu) scroll_install(true);
    else scroll_install(false);
    if (L.crafting) {
        g_craft_hook.install(g_api, g_owner, craft_fn, reinterpret_cast<void*>(&hk_craft), "ui/CraftingMenu");
        L.crafting = static_cast<bool>(g_craft_hook);
    }
    add_builtin_entries();
    chat_input_probe_install();  // opt-in read-only probe or KILN_CHAT_HISTORY preview; default no hook
    chat_offline_install();      // the game's own chat in an offline world (chat.ui.offline; on unless switched off)
    chat_rich_install();  // Kiln's rich lines in the game's chat (chat_rich.cpp): its own log line
    chat_log_install();    // the chat log's store, memory only (chat_log.cpp): its own log line
    chat_click_install();  // clickable Kiln lines and the chat log's names (chat_click.cpp): after the two above
    const bool footer = footer_install();  // Kiln's line in the main menu's footer (menu_footer.cpp): its own log line
    // the Gate (localRender's gameUi, gate_kind.cpp): Kiln's own lines in the game's menus, once each, under kiln.ui
    if (L.main_menu || L.system_menu || L.crafting) gate_game_ui("kiln.ui game menus (Kiln's entries in the main, pause and crafting menus)");
    if (page) gate_game_ui("kiln.ui main-menu page");
    if (popups) gate_game_ui("kiln.ui popup panels");
    if (footer) gate_game_ui("kiln.ui main-menu footer line");
    logf(KILN_LOG_INFO, "ui: game UI hooked: screens on, main menu %s, pause menu %s, crafting %s, language %s, main-menu page %s, popups %s",
         L.main_menu ? "on" : "off", L.system_menu ? "on" : "off", L.crafting ? "on" : "off", L.language ? "on" : "off",
         page ? "on" : "off", popups ? "on" : "off");
    return true;
}

void game_ready() {
    // the chest-style transfer screens' keen::HudScreenType numbers, by name from kiln.types (it answers from on_ready on)
    const KilnTypesApi* types = kiln::game_enum::types(g_api);
    g_hud_targets = hud_screens::target_screens(
        [types](std::string_view type, std::string_view name) { return kiln::game_enum::value(types, type, name); });
    g_hud_targets_read.store(true, std::memory_order_release);
    if (const int lost = hud_screens::missing(g_hud_targets))
        logf(KILN_LOG_WARN, "ui: %d chest-style HUD screen(s) not in this build's keen::HudScreenType (%s; kiln.types %s): Kiln.Ui "
                            "reports them without their target entity", lost, hud_screens::first_missing(g_hud_targets),
             types ? "loaded" : "unavailable");
    // kiln.craftmenu (kiln.content) tells which workshop the crafting menu builds
    if (const auto* cm = static_cast<const KilnCraftMenuApi*>(g_api->service(KilnStr{KILN_CRAFTMENU_SERVICE, sizeof(KILN_CRAFTMENU_SERVICE) - 1}, 1))) {
        KilnHandle h = 0;
        if (cm->subscribe(g_owner, &on_craftmenu, nullptr, &h) == KILN_OK) logf(KILN_LOG_INFO, "ui: crafting menu workshops from kiln.craftmenu");
    }
}

bool game_screens_on() { return L.screens; }
uint64_t game_frames() { return g_frames.load(std::memory_order_relaxed); }
bool game_menu_on(uint32_t menu) { return menu == KILN_UI_MENU_MAIN ? L.main_menu : menu == KILN_UI_MENU_PAUSE ? L.system_menu : false; }

bool game_in_menu() {
    if (!L.screens) return false;
    return g_api->world(KILN_WORLD_SERVER) == 0 && g_api->world(KILN_WORLD_CLIENT) == 0;
}

uint32_t game_screen_target() { return L.screens ? g_target.load(std::memory_order_relaxed) : 0; }

KilnResult game_screen(KilnUiScreen* out) {
    if (!out || out->size < sizeof(KilnUiScreen)) return KILN_ERR_INVALID_ARGUMENT;
    if (!L.screens) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lk(g_screen_mu);
    *out = g_screen;
    out->size = sizeof(KilnUiScreen);
    return KILN_OK;
}

KilnResult game_subscribe_screen(KilnOwner owner, KilnUiScreenFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!L.screens) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lk(g_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    const KilnHandle h = next_handle();
    g_screen_subs.push_back({h, owner, fn, user});
    if (out) *out = h;
    return KILN_OK;
}

KilnResult game_subscribe_tick(KilnOwner owner, KilnUiTickFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!L.screens) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lk(g_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    const KilnHandle h = next_handle();
    g_tick_subs.push_back({h, owner, fn, user});
    if (out) *out = h;
    return KILN_OK;
}

KilnResult game_subscribe_frame_tick(KilnOwner owner, KilnUiFrameTickFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    if (!L.screens) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lk(g_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    const KilnHandle h = next_handle();
    g_ftick_subs.push_back({h, owner, fn, user});
    if (out) *out = h;
    return KILN_OK;
}

namespace {
KilnResult game_menu_add_impl(KilnOwner owner, uint32_t menu, int32_t order, KilnStr text, KilnUiMenuFn fn, void* user, KilnHandle* out) {
    if (menu != KILN_UI_MENU_MAIN && menu != KILN_UI_MENU_PAUSE) return KILN_ERR_INVALID_ARGUMENT;
    if (!game_menu_on(menu)) return KILN_ERR_UNAVAILABLE;
    const std::string* t = intern(text);
    std::lock_guard lk(g_mu);
    if (owner_gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retire.cpp)
    if (g_entries.size() >= 64) return KILN_ERR_UNAVAILABLE;
    const KilnHandle h = next_handle();
    g_entries.push_back(Entry{h, owner, menu, order, ++g_seq, fn, user, t, fnv64(t->data(), t->size()), 0});
    g_entries_version.fetch_add(1);
    if (out) *out = h;
    logf(KILN_LOG_INFO, "ui: %s menu entry '%s' added (order %d)", menu == KILN_UI_MENU_MAIN ? "main" : "pause", t->c_str(), order);
    return KILN_OK;
}
}  // namespace

KilnResult game_menu_add(KilnOwner owner, uint32_t menu, int32_t order, KilnStr text, KilnUiMenuFn fn, void* user, KilnHandle* out) {
    return game_menu_add_impl(owner, menu, order, text, fn, user, out);
}

KilnResult game_menu_set(KilnHandle entry, KilnStr text, uint32_t flags) {
    if (entry == 0) {  // Kiln's own "Mods" entries (both menus)
        KilnResult r = KILN_ERR_NOT_FOUND;
        for (KilnHandle b : g_builtin)
            if (b && game_menu_set(b, text, flags) == KILN_OK) r = KILN_OK;
        return r;
    }
    const std::string* t = text.ptr ? intern(text) : nullptr;
    std::lock_guard lk(g_mu);
    for (Entry& e : g_entries)
        if (e.handle == entry) {
            if (t) {
                e.text = t;
                e.fnv = fnv64(t->data(), t->size());
            }
            e.flags = flags & (KILN_UI_ENTRY_HIDDEN | KILN_UI_ENTRY_ATTENTION);
            g_entries_version.fetch_add(1);
            return KILN_OK;
        }
    return KILN_ERR_NOT_FOUND;
}

void game_menu_shown(uint32_t mode) {
    const uint32_t m = mode <= menu_rows::show_auto ? mode : menu_rows::show_few;
    if (g_shown.exchange(m) != m)
        logf(KILN_LOG_INFO, "ui: mods' entries in the game's menus: %s (%u at most per menu in mode few)",
             m == menu_rows::show_always ? "always"
             : m == menu_rows::show_never ? "never, only on Kiln's Mods page"
             : m == menu_rows::show_auto  ? (scroll_on() ? "auto: every one in the pause menu, which scrolls; few in the main menu"
                                                         : "auto: few (the pause menu does not scroll here)")
                                          : "few",
             menu_rows::kFew);
}

uint32_t game_menu_entries(KilnUiMenuEntry* out, uint32_t capacity) {
    std::vector<Entry> mods;
    {
        std::lock_guard lk(g_mu);
        for (const Entry& e : g_entries)
            if (!is_builtin(e)) mods.push_back(e);
    }
    std::stable_sort(mods.begin(), mods.end(), [](const Entry& a, const Entry& b) {
        return a.menu != b.menu ? a.menu < b.menu : drawing_order(a, b);
    });
    if (!out || capacity == 0 || out[0].size != sizeof(KilnUiMenuEntry)) return static_cast<uint32_t>(mods.size());
    const uint32_t mode = g_shown.load(std::memory_order_relaxed);
    size_t shown[3] = {0, 0, 0};  // visible mods' entries per menu
    for (const Entry& e : mods)
        if (e.menu < 3 && visible(e)) ++shown[e.menu];
    for (uint32_t i = 0; i < capacity && i < mods.size(); ++i) {
        const Entry& e = mods[i];
        KilnUiMenuEntry& o = out[i];
        o = KilnUiMenuEntry{};
        o.size = sizeof(KilnUiMenuEntry);
        o.menu = e.menu;
        o.entry = e.handle;
        o.text = e.text ? e.text->data() : "";
        o.text_len = e.text ? static_cast<uint32_t>(e.text->size()) : 0;
        o.flags = e.flags;
        o.order = e.order;
        o.drawn = visible(e) && e.menu < 3 && menu_rows::draws_mods(mode, shown[e.menu], scrolls(e.menu)) ? 1u : 0u;
    }
    return static_cast<uint32_t>(mods.size());
}

KilnResult game_menu_activate(KilnHandle entry) {
    uint8_t state = 0;
    {
        std::lock_guard lk(g_screen_mu);
        state = g_screen.ui_state;
    }
    {
        std::lock_guard lk(g_mu);
        const auto it = std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& e) { return e.handle == entry; });
        if (!entry || it == g_entries.end() || is_builtin(*it)) return KILN_ERR_NOT_FOUND;
        // only what a click could do now: an entry its mod shows, of the menu the player can open in this state
        if (!menu_rows::can_activate(it->menu, it->flags, state)) return KILN_ERR_UNAVAILABLE;
    }
    activated(entry);  // delivered after the next UI frame, as a click in the menu is
    return KILN_OK;
}

uint32_t game_menu_mode() { return g_shown.load(std::memory_order_relaxed); }

size_t game_pause_mods_rows() {
    size_t n = 0;
    std::lock_guard lk(g_mu);
    for (const Entry& e : g_entries)
        if (e.menu == KILN_UI_MENU_PAUSE && !is_builtin(e) && visible(e)) ++n;
    return n;
}

bool game_unsubscribe(KilnHandle h) {
    std::lock_guard lk(g_mu);
    const size_t n = g_entries.size() + g_screen_subs.size() + g_tick_subs.size() + g_ftick_subs.size();
    std::erase_if(g_entries, [&](const Entry& e) { return e.handle == h; });
    std::erase_if(g_screen_subs, [&](const ScreenSub& e) { return e.handle == h; });
    std::erase_if(g_tick_subs, [&](const TickSub& e) { return e.handle == h; });
    std::erase_if(g_ftick_subs, [&](const FrameTickSub& e) { return e.handle == h; });
    return g_entries.size() + g_screen_subs.size() + g_tick_subs.size() + g_ftick_subs.size() < n;
}

void game_owner_retired(KilnOwner owner) {
    if (!owner) return;
    std::lock_guard lk(g_mu);
    const auto mine = [&](const auto& e) { return e.owner == owner; };
    if (std::erase_if(g_entries, mine)) g_entries_version.fetch_add(1);
    std::erase_if(g_screen_subs, mine);
    std::erase_if(g_tick_subs, mine);
    std::erase_if(g_ftick_subs, mine);
}

void game_texts_changed() {
    const std::string mods = text::get("native.menu.mods");
    const std::string* t = intern(KilnStr{mods.data(), mods.size()});
    {
        std::lock_guard lk(g_mu);
        for (Entry& e : g_entries)
            if (is_builtin(e) && e.text != t) {
                e.text = t;
                e.fnv = fnv64(t->data(), t->size());
                g_entries_version.fetch_add(1);
            }
    }
    set_mods_status();
}

void game_overlay_turned_off() { set_mods_status(); }

void game_menu_fell_back() {
    set_mods_status();
    // the main menu's page was the one asked for: back to the game's main menu, where the entry shows its caption
    if (page_active()) {
        page_leave();
        g_menu_open.store(true);
    }
}

void game_status_line(char* out, size_t cap) {
    char page[192];
    page_status_line(page, sizeof page);
    std::snprintf(out, cap, "screens %s, main menu %s, pause menu %s, crafting %s; frames %llu, entries drawn %llu, activated %llu; %s",
                  L.screens ? "on" : "off", L.main_menu ? "on" : "off", L.system_menu ? "on" : "off", L.crafting ? "on" : "off",
                  static_cast<unsigned long long>(g_frames.load()), static_cast<unsigned long long>(g_draws.load()),
                  static_cast<unsigned long long>(g_clicks.load()), page);
}

}  // namespace kui
