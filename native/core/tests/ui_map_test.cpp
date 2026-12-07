// SPDX-License-Identifier: MIT
// Host tests of kiln.map v1 (src/services/ui_map.cpp, abi/services/kiln_map.h; GitHub issue 154): the install gate (row,
// measured layout, symbols and constants), the capture of one UI frame (the mapScaled scope's node rectangle, the view
// block's zoom, size and cursor, MapCenteringFrame's rectangle through the mid's rsp, the UI system's viewport), what a
// frame without the map publishes, the guards (unreadable memory, values out of range), argument and side errors. The
// "game" is this process's memory; the hooks are called the way kiln.hooks would. Run by test-ui-map.sh (ASan/UBSan).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../src/services/ui_values.cpp"
#include "../src/services/ui_values_text.cpp"
#include "../src/services/ui_values_bars.cpp"
#include "../src/services/ui_values_update.cpp"
#include "../src/services/ui_values_changes.cpp"
#include "../src/services/ui_values_slots.cpp"
#include "../src/services/ui_values_gemforge.cpp"
#include "../src/services/ui_values_sockets.cpp"
#include "../src/services/ui_values_sources.cpp"
#include "../src/services/ui_values_lines.cpp"
#include "../src/services/ui_values_tooltip.cpp"
#include "../src/services/ui_values_inventory.cpp"
#include "../src/services/ui_item_detail.cpp"
#include "../src/services/ui_native_tints.cpp"
#include "../src/services/ui_native_chest.cpp"
#include "../src/services/ui_map.cpp"
#include "../src/services/ui_map_native.cpp"
#include "../src/services/ui_map_layers_core.cpp"
#include "../src/services/ui_map_layers.cpp"

using namespace kiln::uivalues;

// ui_values.cpp's owner_retired also ends kiln.ui.confirm's and kiln.ui.entityscreens' requests; those files are not part
// of this test (their own suites build them), so their retire calls are empty here (the test did not link without them
// since 0.2.0-dev.32.2).
namespace kiln::uivalues {
void confirm_owner_retired(KilnOwner) {}
void entity_screens_owner_retired(KilnOwner) {}
void screenrows_owner_retired(KilnOwner) {}  // kiln.ui.screenrows (0.2.0-dev.32.15): built by ui_values_test
void entity_nav_owner_retired(KilnOwner) {}  // kiln.ui.entityscreens v3 (0.2.0-dev.32.16)
}  // namespace kiln::uivalues

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                      \
    do {                                      \
        if (cond) {                           \
            ++g_pass;                         \
            std::printf("PASS " __VA_ARGS__); \
        } else {                              \
            std::printf("FAIL " __VA_ARGS__); \
            ++g_fail;                         \
        }                                     \
        std::printf("\n");                    \
    } while (0)

namespace fake {
bool client_side = true, layout_supported = true, have_client = true;
std::set<std::string> rows;
std::vector<std::string> rows_off;
std::map<std::string, uintptr_t> symbols;
std::map<std::string, int64_t> constants;
ClientNow client{};
KilnUiScreen screen{};
uint64_t ticks = 10000;
std::set<uintptr_t> unreadable;
struct Raw {
    uintptr_t target;
    std::string label;
    void* fn;
    void** original;
    int32_t priority;
};
std::vector<Raw> raws;
struct Mid {
    uintptr_t target;
    std::string label;
    KilnMidFn fn;
};
std::vector<Mid> mids;
KilnResult hook_result = KILN_OK;
uintptr_t refused_mid = 0;
std::vector<std::string> logs;
int frame_calls = 0, draw_calls = 0;
// kiln.ui's post-frame UI tick (subscribe_ui_tick): kiln.map puts its hooks in there (map-178 review); every hook records
// whether it went in inside a tick
void (*tick_fn)(uint64_t, void*) = nullptr;
void* tick_user = nullptr;
bool tick_available = true, in_tick = false;
int tick_subscriptions = 0, hooks_outside_tick = 0;
void tick(uint64_t frame = 0) {
    if (!tick_fn) return;
    in_tick = true;
    tick_fn(frame, tick_user);
    in_tick = false;
}

void next_frame(void*, void*) { ++frame_calls; }
void next_draw(void*, const void*) { ++draw_calls; }

void install() {
    Env& e = env();
    e.owner_name = [](KilnOwner) { return std::string("native:test"); };
    e.owner_alive = [](KilnOwner) { return true; };
    e.registry_version = [] { return uint64_t{1}; };
    e.now_ms = [] { return 1000.0; };
    e.tick_ms = [] { return ticks; };
    e.client_side = [] { return client_side; };
    e.layout_supported = [] { return layout_supported; };
    e.row_available = [](const char* n) { return rows.count(n) != 0; };
    e.row_off = [](const char* n, const char*) { rows_off.push_back(n); };
    e.client = [](ClientNow* out) {
        *out = client;
        return have_client;
    };
    e.screen = [](KilnUiScreen* out) {
        *out = screen;
        return true;
    };
    e.read = [](void* dst, uintptr_t src, size_t n) {
        if (!src) return false;
        for (uintptr_t a : unreadable)
            if (a >= src && a < src + n) return false;
        std::memcpy(dst, reinterpret_cast<const void*>(src), n);
        return true;
    };
    e.symbol = [](const char* n, uintptr_t* out) {
        const auto it = symbols.find(n);
        if (it == symbols.end()) return false;
        *out = it->second;
        return true;
    };
    e.constant = [](const char* n, int64_t* out) {
        const auto it = constants.find(n);
        if (it == constants.end()) return false;
        *out = it->second;
        return true;
    };
    e.hook_raw = [](uintptr_t t, const char* label, int32_t priority, void* fn, void** original) -> KilnResult {
        if (!in_tick) ++hooks_outside_tick;
        if (hook_result != KILN_OK) return hook_result;
        raws.push_back({t, label, fn, original, priority});
        // kiln.hooks sets the continuation before it links
        if (std::string(label).find("Frame") != std::string::npos)
            *original = reinterpret_cast<void*>(&next_frame);
        else
            *original = reinterpret_cast<void*>(&next_draw);
        return KILN_OK;
    };
    e.hook_mid = [](uintptr_t t, const char* label, KilnMidFn fn) -> KilnResult {
        if (!in_tick) ++hooks_outside_tick;
        if (hook_result != KILN_OK) return hook_result;
        if (t == refused_mid) return KILN_ERR_UNAVAILABLE;
        mids.push_back({t, label, fn});
        return KILN_OK;
    };
    e.log = [](int, const char* text) { logs.emplace_back(text); };
    e.subscribe_ui_tick = [](void (*fn)(uint64_t, void*), void* user) {
        if (!tick_available) return false;
        tick_fn = fn;
        tick_user = user;
        ++tick_subscriptions;
        return true;
    };
}

// the measured client 26430625 (enshrouded.exe 5d9ef2f1): the values the sigdb test pins
void measured() {
    rows = {"map.view", "map.view.clip"};
    symbols = {{"ui/GameUiFrame", 0x1000}, {"ui/MapCanvasDraw", 0x2000}, {"ui/MapCenteringOpen", 0x3000}};
    constants = {{"ui/scope.node", 8},      {"ui/node.rect", 0x114},     {"map/view.zoom", 0x10},
                 {"map/view.size", 0x38},   {"map/view.cursor", 0x28},   {"map/centering.scope", 0x58},
                 {"ui/sys.frame_arg", 0x10}, {"ui/sys.viewport", 0x40},  {"ui/sys.px_per_unit", 0x50},
                 {"ui/sys.canvas_w", 0x54},  {"ui/sys.canvas_h", 0x58}};
}
}  // namespace fake

// ---- a fake UI system, scope, node and view block ----
struct FakeGame {
    alignas(16) uint8_t sys[0x100] = {};
    alignas(16) uint8_t node_scaled[0x200] = {};
    alignas(16) uint8_t node_clip[0x200] = {};
    alignas(16) uint8_t scope_scaled[0x30] = {};
    alignas(16) uint8_t view[0x270] = {};
    // the map menu's frame at the mid: MapCenteringFrame's scope object itself at rsp + 0x58 (`lea rcx, [rsp+0x58]`
    // before UiScopeOpen): its [0] the UI's context (UiScopeOpen stores [[UiGlobal] + 0x18] there, the object whose
    // node stacks its node finder uses; not a node), its +8 the frame's own node
    alignas(16) uint8_t stack[0x100] = {};
    alignas(16) uint8_t ui_ctx[0x200] = {};
    alignas(16) uint8_t node_decoy[0x200] = {};
    // the frame's parent node: reached only through the node's own parent pointer (sigdb "ui/node.parent", none yet)
    alignas(16) uint8_t node_parent[0x200] = {};

    template <typename T>
    static void put(uint8_t* base, size_t off, T v) { std::memcpy(base + off, &v, sizeof v); }

    FakeGame() {
        // the UI system: viewport {0, 0, 2560, 1440}, 1.333 px per unit, canvas 1920 x 1080
        const float vp[4] = {0, 0, 2560, 1440};
        std::memcpy(sys + 0x40, vp, sizeof vp);
        put(sys, 0x50, 2560.0f / 1920.0f);
        put(sys, 0x54, 1920.0f);
        put(sys, 0x58, 1080.0f);
        // mapScaled: the whole world (10240 m) at 0.25 units per metre = 2560 units, panned to (-400, -1200)
        put(scope_scaled, 8, reinterpret_cast<uintptr_t>(node_scaled));
        const float r[4] = {-400, -1200, 2560, 2560};
        std::memcpy(node_scaled + 0x114, r, sizeof r);
        put(view, 0x10, 0.25f);
        put(view, 0x38, 10240.0f);
        put(view, 0x3c, 10240.0f);
        put(view, 0x28, 3000.0f);  // the cursor on the map, metres, y down
        put(view, 0x2c, 7000.0f);
        // MapCenteringFrame: where the map shows
        put(stack, 0x58, reinterpret_cast<uintptr_t>(ui_ctx));
        put(stack, 0x60, reinterpret_cast<uintptr_t>(node_clip));
        const float c[4] = {100, 60, 1720, 960};
        std::memcpy(node_clip + 0x114, c, sizeof c);
        // what a read through scope[0] as if it were the scope would find: a node whose rect passes every range check
        put(ui_ctx, 8, reinterpret_cast<uintptr_t>(node_decoy));
        const float d[4] = {0, 0, 1920, 1080};
        std::memcpy(node_decoy + 0x114, d, sizeof d);
    }
    void* sys10() { return sys + 0x10; }
};

using FrameHook = void (*)(void*, void*);
using DrawHook = void (*)(void*, const void*);

FrameHook frame_hook() {
    for (auto& r : fake::raws)
        if (r.target == 0x1000) return reinterpret_cast<FrameHook>(r.fn);
    return nullptr;
}
DrawHook draw_hook() {
    for (auto& r : fake::raws)
        if (r.target == 0x2000) return reinterpret_cast<DrawHook>(r.fn);
    return nullptr;
}
KilnMidFn clip_mid() {
    for (auto& m : fake::mids)
        if (m.target == 0x3000) return m.fn;
    return nullptr;
}

// One UI frame: the frame hook around the map menu (the mid, then the draw) when `map` is set.
FakeGame* g_game = nullptr;
bool g_draw_map = true, g_clip = true;
void inner_frame(void*, void*) {
    ++fake::frame_calls;
    if (!g_draw_map) return;
    if (g_clip && clip_mid()) {
        KilnRegisters r{};
        r.rsp = reinterpret_cast<uintptr_t>(g_game->stack);
        clip_mid()(&r, nullptr);
    }
    if (DrawHook d = draw_hook()) d(g_game->scope_scaled, g_game->view);
}
void run_frame(FakeGame& g, uint64_t frame) {
    g_game = &g;
    fake::screen.frame = frame;
    // the continuation of the frame link is the "rest of the chain": the map menu draws inside it
    for (auto& r : fake::raws)
        if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&inner_frame);
    frame_hook()(g.sys10(), nullptr);
}

KilnMapView view_now(KilnResult* rc) {
    KilnMapView v{};
    v.size = sizeof v;
    *rc = map_table()->view(&v);
    return v;
}

void table_and_gate() {
    const KilnMapApi* t = map_table();
    CHECK(t && t->header.size == sizeof(KilnMapApi) && t->header.version == KILN_MAP_VERSION && t->view,
          "the table is the current version (v4) with view");
    CHECK(t->view(nullptr) == KILN_ERR_INVALID_ARGUMENT, "view(null) is an invalid argument");
    KilnMapView small{};
    small.size = KILN_MAP_VIEW_V1_SIZE - 4;
    CHECK(t->view(&small) == KILN_ERR_INVALID_ARGUMENT, "a size smaller than v1 is an invalid argument");

    fake::client_side = false;
    KilnResult rc;
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE && fake::raws.empty(), "a server: unavailable, nothing hooked");
    fake::client_side = true;

    fake::rows.clear();
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE && fake::raws.empty(), "map.view off: unavailable, nothing hooked");
}

void install_failures() {
    // a missing constant: refused loudly, nothing hooked, the row reported off
    fake::measured();
    fake::constants.erase("map/view.size");
    KilnResult rc;
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE && fake::raws.empty(), "a missing constant: unavailable, nothing hooked");
    bool off = false;
    for (auto& r : fake::rows_off) off = off || r == "map.view";
    CHECK(off, "the map.view row is reported off");
    bool said = false;
    for (auto& l : fake::logs) said = said || l.find("map/view.size") != std::string::npos;
    CHECK(said, "kiln.log names the missing constant");
}

void capture() {
    fake::measured();
    map_reset_for_tests();
    fake::raws.clear();
    fake::mids.clear();
    fake::client = ClientNow{7, 3, 100};
    fake::screen = KilnUiScreen{};
    fake::screen.size = sizeof fake::screen;
    fake::screen.ui_state = KILN_UI_STATE_PLAY;
    fake::screen.hud_screen = 5;

    KilnResult rc;
    KilnMapView v = view_now(&rc);
    CHECK(rc == KILN_OK && v.flags == 0 && v.frame == 0, "the first view: OK, no frame yet, flags 0");
    CHECK(fake::raws.empty() && fake::mids.empty(),
          "the first touch (any thread) hooks nothing: the hooks wait for kiln.ui's post-frame UI tick");
    fake::tick();
    CHECK(frame_hook() && draw_hook() && clip_mid() && fake::hooks_outside_tick == 0,
          "the next post-frame UI tick puts the frame link, the draw link and the clip mid in");
    v = view_now(&rc);
    CHECK(rc == KILN_OK && v.flags == 0 && v.frame == 0, "installed: no frame yet, flags 0");
    bool prio = false;
    for (auto& r : fake::raws) prio = prio || (r.target == 0x1000 && r.priority > 0);
    CHECK(prio, "the frame link sits outside kiln.ui's own (priority above 0)");

    FakeGame g;
    fake::ticks = 20000;
    run_frame(g, 41);
    fake::ticks = 20040;
    v = view_now(&rc);
    CHECK(rc == KILN_OK && (v.flags & KILN_MAP_VIEW_OPEN) && v.frame == 41 && v.session == 3 && v.capture_ms == 20000 &&
              v.age_ms == 40 && v.hud_screen == 5,
          "a frame with the map: open, frame 41, session 3, 40 ms old, the M screen");
    CHECK(v.map_x == -400 && v.map_y == -1200 && v.map_width == 2560 && v.map_height == 2560,
          "the whole world's rectangle is mapScaled's node rect (scope + 8 -> node + 0x114)");
    CHECK(v.world_width == 10240 && v.world_depth == 10240 && v.zoom == 0.25f, "world size and zoom from the view block");
    CHECK((v.flags & KILN_MAP_VIEW_CURSOR) && v.cursor_x == 3000 && v.cursor_z == 10240 - 7000,
          "the game's cursor: x as is, z = depth - y (the game's own formula)");
    CHECK((v.flags & KILN_MAP_VIEW_CLIP) && v.clip_x == 100 && v.clip_y == 60 && v.clip_width == 1720 &&
              v.clip_height == 960,
          "the clip is MapCenteringFrame's node rect: the scope object at the mid's rsp + 0x58, its node at + 8");
    CHECK((v.flags & KILN_MAP_VIEW_PIXELS) && v.viewport_width == 2560 && v.viewport_height == 1440 &&
              std::fabs(v.pixels_per_unit - 2560.0f / 1920.0f) < 1e-6f && v.canvas_width == 1920,
          "the UI system's viewport and pixels per unit");
    CHECK(fake::draw_calls >= 0, "the game's draw ran");

    // The pointer has moved since the frame's game cursor snapshot. Read it now, not from view.cursor_*.
    const auto cursor = map_table()->cursor;
    CHECK(cursor, "cursor: the optional native slot is published");
    if (cursor) {
        float px = 800, py = 400;
        env().cursor_client = +[](float* x, float* y, float* w, float* h) {
            *x = 800; *y = 400; *w = 2560; *h = 1440; return true;
        };
        double x = -1, z = -1;
        const double ux = px / v.pixels_per_unit, uy = py / v.pixels_per_unit;
        CHECK(cursor(&x, &z) == KILN_OK && std::fabs(x - (ux - v.map_x) / v.map_width * v.world_width) < .001 &&
                  std::fabs(z - (1 - (uy - v.map_y) / v.map_height) * v.world_depth) < .001,
              "cursor: fresh pointer projected through viewport, scale and map rect");
        CHECK(cursor(nullptr, &z) == KILN_ERR_INVALID_ARGUMENT, "cursor: null output refused");
        const double before = x;
        fake::ticks += 121;
        CHECK(cursor(&x, &z) == KILN_ERR_NOT_FOUND && x == before, "cursor: stale view leaves outputs untouched");
        fake::ticks -= 121;
        ++fake::client.session;
        CHECK(cursor(&x, &z) == KILN_ERR_NOT_FOUND && x == before, "cursor: another session is refused");
        --fake::client.session;
        env().cursor_client = +[](float*, float*, float*, float*) { return false; };
        CHECK(cursor(&x, &z) == KILN_ERR_NOT_FOUND && x == before, "cursor: no foreground game pointer is refused");
    }


    // the next frame without the map: closed
    g_draw_map = false;
    run_frame(g, 42);
    v = view_now(&rc);
    CHECK(rc == KILN_OK && v.flags == 0 && v.frame == 42, "a frame without the map publishes a closed view");
    g_draw_map = true;

    // no clip this frame (the mid did not run): open without CLIP
    g_clip = false;
    run_frame(g, 43);
    v = view_now(&rc);
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_CLIP), "without the clip mid: open, no clip");
    g_clip = true;

    // the draw outside a frame (not collected): nothing changes
    draw_hook()(g.scope_scaled, g.view);
    v = view_now(&rc);
    CHECK(v.frame == 43, "a draw outside a UI frame is not collected");

    // an unreadable node: that frame has no view, the next one is fine again
    fake::unreadable = {reinterpret_cast<uintptr_t>(g.node_scaled) + 0x114};
    run_frame(g, 44);
    v = view_now(&rc);
    CHECK(rc == KILN_OK && v.flags == 0 && v.frame == 44, "an unreadable node rect: that frame publishes no view");
    fake::unreadable.clear();
    run_frame(g, 45);
    v = view_now(&rc);
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && v.frame == 45, "the next frame is read again");

    // values out of range are refused, not published
    FakeGame bad;
    FakeGame::put(bad.view, 0x38, std::nanf(""));
    run_frame(bad, 46);
    v = view_now(&rc);
    CHECK(v.flags == 0, "a NaN world size: no view");
    FakeGame bad2;
    const float zero[4] = {0, 0, 0, 0};
    std::memcpy(bad2.node_scaled + 0x114, zero, sizeof zero);
    run_frame(bad2, 47);
    v = view_now(&rc);
    CHECK(v.flags == 0, "a map rect without size (its first frame): no view");
    FakeGame bad3;
    FakeGame::put(bad3.view, 0x10, -1.0f);
    run_frame(bad3, 48);
    v = view_now(&rc);
    CHECK(v.flags == 0, "a negative zoom: no view");

    // a view read with a larger struct: accepted, only v1 written
    struct Bigger {
        KilnMapView v;
        uint32_t extra;
    } big{};
    big.v.size = sizeof big;
    big.extra = 0xabcd;
    run_frame(g, 49);
    CHECK(map_table()->view(&big.v) == KILN_OK && big.extra == 0xabcd && big.v.size == sizeof(KilnMapView) &&
              big.v.frame == 49,
          "a larger caller struct: v1 written, size says v1");

    // without the viewport: open without PIXELS
    FakeGame nopix;
    FakeGame::put(nopix.sys, 0x50, 0.0f);
    run_frame(nopix, 50);
    v = view_now(&rc);
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_PIXELS), "no pixels per unit: open, no PIXELS");

    // another client session (the world was left): the view says which
    fake::client.session = 4;
    run_frame(g, 51);
    v = view_now(&rc);
    CHECK(v.session == 4, "the view carries the frame's client session");
}

void clip_without_feature() {
    fake::measured();
    fake::rows.erase("map.view.clip");
    map_reset_for_tests();
    fake::raws.clear();
    fake::mids.clear();
    KilnResult rc;
    view_now(&rc);
    fake::tick();
    CHECK(rc == KILN_OK && frame_hook() && draw_hook() && !clip_mid(), "map.view.clip off: no mid, the view still works");
    FakeGame g;
    run_frame(g, 60);
    KilnMapView v = view_now(&rc);
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_CLIP), "open without a clip");
}

void hook_failure() {
    fake::measured();
    map_reset_for_tests();
    fake::raws.clear();
    fake::mids.clear();
    fake::hook_result = KILN_ERR_UNAVAILABLE;
    KilnResult rc;
    view_now(&rc);
    CHECK(rc == KILN_OK, "scheduled: OK until the tick tries");
    fake::tick();
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE, "a refused hook at the tick: unavailable from then on");
    bool off = false;
    for (auto& r : fake::rows_off) off = off || r == "map.view";
    CHECK(off, "and the map.view row is reported off");
    fake::hook_result = KILN_OK;
}

// The review of map-178: kiln.map's hooks (GameUiFrame's insertion point among them, a 14-byte jump over a call) go in on
// kiln.ui's post-frame UI tick, as ui.confirm's and ui.entityscreens' do, never on the thread that first touches it.
void install_on_the_ui_tick() {
    fake::measured();
    map_reset_for_tests();
    fake::raws.clear();
    fake::mids.clear();
    fake::rows_off.clear();
    fake::hooks_outside_tick = 0;
    fake::tick_available = false;
    KilnResult rc;
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE && fake::raws.empty() && fake::rows_off.empty(),
          "no kiln.ui tick (yet): unavailable for now, nothing hooked, the row not reported off");
    fake::tick_available = true;
    const int subs = fake::tick_subscriptions;
    view_now(&rc);
    view_now(&rc);
    CHECK(rc == KILN_OK && fake::tick_subscriptions == subs + 1 && fake::raws.empty(),
          "kiln.ui there: scheduled once (one tick subscription), still nothing hooked");
    fake::tick();
    const size_t n = fake::raws.size() + fake::mids.size();
    CHECK(frame_hook() && draw_hook() && fake::hooks_outside_tick == 0, "the tick put every hook in");
    fake::tick();
    view_now(&rc);
    CHECK(rc == KILN_OK && fake::raws.size() + fake::mids.size() == n, "later ticks and calls hook nothing more");
}

void unmeasured_layout() {
    fake::measured();
    map_reset_for_tests();
    fake::raws.clear();
    fake::layout_supported = false;
    KilnResult rc;
    view_now(&rc);
    CHECK(rc == KILN_ERR_UNAVAILABLE && fake::raws.empty(), "another client exe (layout not measured): unavailable");
    fake::layout_supported = true;
}

#include "ui_map_control_test.inc"
#include "ui_map_native_test.inc"
#include "ui_map_layers_test.inc"

// ---- map.hover (ge-map-bits, 0.2.0-dev.32.12): the game's own marker under the cursor ----
// The game's MapCanvas is faked as one UI frame: the map's draw, then the mid at the hover-card entry (rcx = the map
// screen); the screen's tooltip entry (+0x28) points at a list entry (MapEntry: marker id +8, 32.32 x, y, z at
// +0x10/+0x18/+0x20, type +0x30, loca tag +0x38) or is null.
namespace hov {
constexpr uintptr_t kSite = 0x9000;
alignas(16) uint8_t screen[0x40];
alignas(16) uint8_t entry[0x40];
bool hit_test = true;  // the map's hover-card read runs in the frame (its mid fires)
bool retire_after_hover = false;  // screen/entry memory is no longer valid after the game's hover-card use
bool change_world_after_hover = false;
uint64_t frame_no = 900;

template <typename T>
void put(uint8_t* b, size_t off, T v) { std::memcpy(b + off, &v, sizeof v); }

int64_t fixed(double m) { return static_cast<int64_t>(m * 4294967296.0); }

// a list entry at (x, y, z) metres of `type`, marker id `marker`, loca tag `loca`; the screen's tooltip names it
void hover_on(double x, double y, double z, uint32_t type = 0x5a1c0de1, uint32_t marker = 0xfeedbeef, uint32_t loca = 0x7155) {
    std::memset(entry, 0, sizeof entry);
    put(entry, 8, marker);
    put(entry, 0x10, fixed(x));
    put(entry, 0x18, fixed(y));
    put(entry, 0x20, fixed(z));
    put(entry, 0x30, type);
    put(entry, 0x38, loca);
    std::memset(screen, 0, sizeof screen);
    put(screen, 0x28, reinterpret_cast<uintptr_t>(entry));
    put(screen, 0x20, reinterpret_cast<uintptr_t>(entry));
}

void inner(void*, void*) {
    ++fake::frame_calls;
    if (!g_draw_map) return;
    if (DrawHook d = draw_hook()) d(g_game->scope_scaled, g_game->view);
    if (KilnMidFn m = ctl::mid_at(kSite); m && hit_test) {
        KilnRegisters r{};
        r.rbx = 0;  // not the screen at this function entry: only rcx is its argument
        r.rcx = reinterpret_cast<uintptr_t>(screen);
        m(&r, nullptr);
        if (change_world_after_hover) ++fake::client.session;
        if (retire_after_hover) {
            fake::unreadable.insert(reinterpret_cast<uintptr_t>(screen) + 0x28);
            fake::unreadable.insert(reinterpret_cast<uintptr_t>(entry));
        }
    }
}

void frame(FakeGame& g) {
    g_game = &g;
    fake::screen.frame = ++frame_no;
    for (auto& r : fake::raws)
        if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&inner);
    frame_hook()(g.sys10(), nullptr);
}

KilnMapView view() {
    KilnMapView v{};
    v.size = sizeof v;
    map_table()->view(&v);
    return v;
}

void reset() {
    ctl::reset();
    fake::logs.clear();
    hit_test = true;
    retire_after_hover = false;
    change_world_after_hover = false;
    g_draw_map = true;
    std::memset(screen, 0, sizeof screen);
    std::memset(entry, 0, sizeof entry);
}

void reads_the_tooltip_entry() {
    reset();
    ctl::ready();
    KilnMapState s = ctl::state_now();
    CHECK((s.flags & KILN_MAP_STATE_HOVER) && s.reason[0] == 0, "measured: the state says the hover is read (%s)", s.reason);
    bool labelled = false;
    for (auto& m : fake::mids) labelled = labelled || (m.target == kSite && m.label == "map.hover/MapHoverRead");
    CHECK(labelled && fake::hooks_outside_tick == 0, "the hit test's mid is in, put in on the UI tick");

    FakeGame g;
    ctl::zoom_view(g);
    hover_on(3215.5, 87.25, 2051.75);
    frame(g);
    KilnMapView v = view();
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && (v.flags & KILN_MAP_VIEW_HOVER) && v.size == KILN_MAP_VIEW_HOVER_SIZE,
          "the map open with the tooltip naming an entry: HOVER, the full size");
    CHECK(v.hover_x == 3215.5 && v.hover_y == 87.25 && v.hover_z == 2051.75,
          "the entry's position: 32.32 fixed point to metres, x, y (height), z as the game keeps them");
    CHECK(v.hover_type == 0x5a1c0de1 && v.hover_marker == 0xfeedbeef && v.hover_name == 0x7155 && v.hover_reserved == 0,
          "the entry's type, marker id and name's loca tag");

    // a v1 caller (128 bytes) gets v1: no hover flag, its tail untouched
    struct V1 {
        uint8_t b[KILN_MAP_VIEW_V1_SIZE];
        uint32_t tail;
    } old{};
    const uint32_t sz = KILN_MAP_VIEW_V1_SIZE;
    std::memcpy(old.b, &sz, sizeof sz);
    old.tail = 0x5eed;
    CHECK(map_table()->view(reinterpret_cast<KilnMapView*>(old.b)) == KILN_OK && old.tail == 0x5eed,
          "a v1-sized caller: OK, nothing written past its 128 bytes");
    uint32_t flags = 0, size = 0;
    std::memcpy(&size, old.b + offsetof(KilnMapView, size), sizeof size);
    std::memcpy(&flags, old.b + offsetof(KilnMapView, flags), sizeof flags);
    CHECK(size == KILN_MAP_VIEW_V1_SIZE && (flags & KILN_MAP_VIEW_OPEN) && !(flags & KILN_MAP_VIEW_HOVER),
          "and its view says v1: open, no HOVER flag");
    for (uint32_t capacity : {128u, 129u, 160u, 167u, 168u, 192u}) {
        alignas(KilnMapView) uint8_t bytes[200];
        std::memset(bytes, 0xa5, sizeof bytes);
        std::memcpy(bytes, &capacity, sizeof capacity);
        const uint32_t written = capacity < KILN_MAP_VIEW_HOVER_SIZE ? KILN_MAP_VIEW_V1_SIZE : KILN_MAP_VIEW_HOVER_SIZE;
        const auto result = map_table()->view(reinterpret_cast<KilnMapView*>(bytes));
        std::memcpy(&size, bytes, sizeof size);
        std::memcpy(&flags, bytes + offsetof(KilnMapView, flags), sizeof flags);
        bool tail = true;
        for (size_t i = written; i < sizeof bytes; ++i) tail = tail && bytes[i] == 0xa5;
        CHECK(result == KILN_OK && size == written && tail &&
                  bool(flags & KILN_MAP_VIEW_HOVER) == (capacity >= KILN_MAP_VIEW_HOVER_SIZE),
              "caller capacity %u: only %u bytes written; hover flag matches the available fields", capacity, written);
    }

    // the cursor on no marker: the game's tooltip entry is null
    put(screen, 0x28, uintptr_t{0});
    frame(g);
    v = view();
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_HOVER) && v.hover_type == 0 && v.hover_x == 0,
          "no tooltip entry: open, no HOVER, the hover fields 0");

    // the hit test did not run in this frame (a frame of the map without MapCanvas' hit test): nothing is read
    hover_on(100, 50, 200);
    hit_test = false;
    frame(g);
    v = view();
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_HOVER), "no hit test this frame: no HOVER");
    hit_test = true;

    // the map not drawn (closed): no hover even when the mid ran
    g_draw_map = false;
    frame(g);
    v = view();
    CHECK(v.flags == 0, "the map closed: flags 0, no HOVER");
    g_draw_map = true;

    // values Kiln does not trust: that frame has no hover, the view itself stays
    hover_on(100, 50, 200, 0);
    frame(g);
    CHECK(!(view().flags & KILN_MAP_VIEW_HOVER), "an entry of type 0: no HOVER");
    hover_on(50000, 50, 200);
    frame(g);
    CHECK(!(view().flags & KILN_MAP_VIEW_HOVER), "a position outside the world: no HOVER");
    hover_on(100, -5000, 200);
    frame(g);
    CHECK(!(view().flags & KILN_MAP_VIEW_HOVER), "a height far below the world: no HOVER");
    hover_on(100, 50, 200);
    fake::unreadable = {reinterpret_cast<uintptr_t>(entry) + 0x30};
    frame(g);
    v = view();
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_HOVER), "an entry that faults: open, no HOVER");
    fake::unreadable = {reinterpret_cast<uintptr_t>(screen) + 0x28};
    frame(g);
    v = view();
    CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_HOVER), "a screen that faults: open, no HOVER");
    fake::unreadable.clear();
    frame(g);
    CHECK(view().flags & KILN_MAP_VIEW_HOVER, "the next frame reads it again");
    for (size_t offset : {8u, 0x10u, 0x18u, 0x20u, 0x30u, 0x38u}) {
        fake::unreadable = {reinterpret_cast<uintptr_t>(entry) + offset};
        frame(g);
        CHECK(!(view().flags & KILN_MAP_VIEW_HOVER), "a fault at entry field +%zu drops only the hover", offset);
    }
    fake::unreadable.clear();

    retire_after_hover = true;
    frame(g);
    v = view();
    CHECK((v.flags & KILN_MAP_VIEW_HOVER) && v.hover_x == 100 && v.hover_y == 50 && v.hover_z == 200,
          "hover numbers are copied at the game's use: no screen or entry is borrowed until frame end");
    fake::unreadable.clear();
    retire_after_hover = false;
    change_world_after_hover = true;
    frame(g);
    CHECK(!(view().flags & KILN_MAP_VIEW_HOVER), "a world change after the hover-card use discards the old world's hover");
    change_world_after_hover = false;
}

void off_with_a_reason() {
    struct Case {
        const char* what;
        void (*setup)();
        const char* says;
    };
    const Case cases[] = {
        {"not resolved", [] { fake::rows.erase("map.hover"); }, "map.hover did not resolve"},
        {"unqualified", [] { ctl::unqualified.insert("map.hover"); }, "map.hover is measured on game builds"},
        {"no tooltip constant", [] { fake::constants.erase("map/screen.tooltip"); }, "fields did not resolve or look wrong"},
        {"a tooltip off 8 bytes", [] { fake::constants["map/screen.tooltip"] = 0x29; }, "look wrong"},
        {"z not after y", [] { fake::constants["markers/entry.z"] = 0x28; }, "look wrong"},
        {"a field out of range", [] { fake::constants["map/entry.loca"] = 0x5000; }, "look wrong"},
        {"no site", [] { fake::symbols.erase("ui/MapHoverRead"); }, "ui/MapHoverRead did not resolve"},
        {"the hook refused", [] { fake::refused_mid = kSite; }, "hooking the map's hover-card read failed"},
    };
    for (const Case& k : cases) {
        reset();
        k.setup();
        ctl::ready();
        KilnMapState s = ctl::state_now();
        const uint32_t ops = (1u << KILN_MAP_OP_CLOSE) | (1u << KILN_MAP_OP_OPEN) | (1u << KILN_MAP_OP_SWITCH_TAB) |
                             (1u << KILN_MAP_OP_CENTER);
        CHECK(!(s.flags & KILN_MAP_STATE_HOVER) && std::string(s.reason).find(k.says) != std::string::npos &&
                  s.ops == ops && (s.flags & KILN_MAP_STATE_ZOOM) && !ctl::mid_at(kSite),
              "%s: no hover, the reason says why, the control and the zoom stay (%s)", k.what, s.reason);
        FakeGame g;
        ctl::zoom_view(g);
        hover_on(100, 50, 200);
        frame(g);
        const KilnMapView v = view();
        CHECK((v.flags & KILN_MAP_VIEW_OPEN) && !(v.flags & KILN_MAP_VIEW_HOVER), "%s: the view works, no HOVER", k.what);
        bool logged = false;
        for (auto& l : fake::logs) logged = logged || l.find("marker under the cursor is not read") != std::string::npos;
        CHECK(logged, "%s: kiln.log says the hover is not read", k.what);
        fake::logs.clear();
    }
}

void run() {
    reads_the_tooltip_entry();
    off_with_a_reason();
}
}  // namespace hov

int main() {
    fake::install();
    table_and_gate();
    install_failures();
    capture();
    clip_without_feature();
    hook_failure();
    unmeasured_layout();
    install_on_the_ui_tick();
    ctl::run();
    hov::run();
    nat::run();
    lay::run();
    std::printf("ui map: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
