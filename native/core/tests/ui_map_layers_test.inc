// SPDX-License-Identifier: MIT
// Host tests of kiln.map v4's glue (src/services/ui_map_layers.cpp, kiln#184 lane b), included by ui_map_test.cpp after
// ui_map_native_test.inc (the control's fakes: the UI frame, the thread, the qualification). The game's calls Kiln makes
// for map layers (the sub-layer push and pop, DrawImageSubUv, the guarded callbacks) are fakes that record them; the
// scope's UI context is a fake with the measured path (node + 0x50, + 0x18, kind at + 8, the draw list at + 0x6ce0);
// kiln-ui's native images are a fake seam whose supplied keys are READY at once. The pure parts have their own test
// (map_layers_test.cpp); this one checks what only the glue does: the table, the plan and its reasons, the gate of
// each drawing call, the sub-layers sigdb gives, the frame's view, the thread, the session, the owner, a fault.

namespace lay {

// the measured clients (map-layers.json on all 4): the sub-layers, the gate's path, the three sites
constexpr int64_t kBelow = 0x81, kFog = 0x82, kOwner = 0x50, kCtx = 0x18, kKind = 8, kKindDraw = 4, kList = 0x6ce0;
constexpr uintptr_t kPush = 0xa100, kPop = 0xa200, kDraw = 0xa300;

struct Gate {  // the scope's node -> its owner -> the UI context (draw-capable: kind 4, a draw list)
    alignas(16) uint8_t owner[0x40] = {};
    std::vector<uint8_t> ctx = std::vector<uint8_t>(0x6d00);
    uint64_t list = 0x1234;
    void wire(FakeGame& g, bool drawing) {
        FakeGame::put(g.node_scaled, kOwner, reinterpret_cast<uintptr_t>(owner));
        FakeGame::put(owner, kCtx, reinterpret_cast<uintptr_t>(ctx.data()));
        FakeGame::put(ctx.data(), kKind, uint32_t{drawing ? 4u : 2u});
        FakeGame::put(ctx.data(), kList, drawing ? reinterpret_cast<uintptr_t>(&list) : uintptr_t{0});
    }
};
Gate g_gate;

// the game's calls, recorded
std::vector<std::string> calls;  // "push 81", "pop", "draw <id>"
struct Image {
    const void* widget;
    float rect[4];
    uint32_t id;
};
std::vector<Image> images;
bool image_faults = false;
std::vector<std::string> offs;

// a fake seam: every supplied key READY at once (ui id = 0x100 + key)
std::set<std::pair<KilnHandle, uint64_t>> held;
KilnHandle next_pool = 500;
std::set<KilnHandle> pools, destroyed;
KilnResult KILN_CALL s_create(KilnOwner, KilnHandle* out) {
    *out = next_pool++;
    pools.insert(*out);
    return KILN_OK;
}
KilnResult KILN_CALL s_destroy(KilnHandle p) {
    destroyed.insert(p);
    return pools.erase(p) ? KILN_OK : KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL s_supply(KilnHandle p, uint64_t key, uint32_t, uint32_t, const uint8_t*, uint32_t, uint32_t* st,
                              uint32_t* why) {
    held.insert({p, key});
    *st = KILN_MAP_SUPPLY_ACCEPTED;
    *why = KILN_MAP_SUPPLY_WHY_NONE;
    return KILN_OK;
}
KilnResult KILN_CALL s_release(KilnHandle p, uint64_t key) {
    held.erase({p, key});
    return KILN_OK;
}
KilnResult KILN_CALL s_clear(KilnHandle) { return KILN_OK; }
KilnResult KILN_CALL s_resolve(KilnHandle p, uint64_t key, const void*, KilnNativeImageUse* out) {
    out->state = held.count({p, key}) ? KILN_NIMG_READY : KILN_NIMG_MISSING;
    out->ui_id = static_cast<uint32_t>(0x100 + key);
    return KILN_OK;
}
KilnResult KILN_CALL s_idle(KilnHandle, uint32_t) { return KILN_OK; }
KilnResult KILN_CALL s_status(KilnHandle, KilnNativeImageStatus* out) {
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->available = 1;
    return KILN_OK;
}
const KilnNativeImageApi seam = {{sizeof(KilnNativeImageApi), KILN_NATIVE_IMAGE_VERSION},
                                 &s_create, &s_destroy, &s_supply, &s_release, &s_clear, &s_resolve, &s_idle, &s_status};
bool have_seam = true;

void install() {
    Env& e = env();
    e.call_map_sublayer = [](uintptr_t fn, void* scratch, uint8_t sub, bool push) {
        char t[16];
        std::snprintf(t, sizeof t, "push %x", sub);
        calls.emplace_back(push ? t : "pop");
        return scratch && fn == (push ? kPush : kPop);
    };
    e.call_map_image = [](uintptr_t fn, const void* w, const float* r, uint32_t id, uint64_t, uint64_t, uint64_t) {
        calls.emplace_back("draw " + std::to_string(id));
        images.push_back({w, {r[0], r[1], r[2], r[3]}, id});
        return fn == kDraw && !image_faults;
    };
    e.call_map_layer = [](KilnMapLayerDrawFn fn, const KilnMapLayerFrame* f, void* user) {
        fn(f, user);
        return true;
    };
    e.call_map_layer_release = [](KilnMapLayerReleaseFn fn, void* user) {
        fn(user);
        return true;
    };
    e.native_image = []() -> const KilnNativeImageApi* { return have_seam ? &seam : nullptr; };
    e.row_off = [](const char* n, const char*) {
        fake::rows_off.push_back(n);
        offs.emplace_back(n);
    };
}

void measured() {
    fake::rows.insert("map.layers");
    fake::symbols["ui/SubLayerPush"] = kPush;
    fake::symbols["ui/SubLayerPop"] = kPop;
    fake::symbols["ui/DrawImageSubUv"] = kDraw;
    fake::constants["map/layer.terrain"] = 0x80;
    fake::constants["map/layer.below_fog"] = kBelow;
    fake::constants["map/layer.fog"] = kFog;
    fake::constants["map/layer.icons"] = 0x83;
    fake::constants["ui/node.owner"] = kOwner;
    fake::constants["ui/owner.ctx"] = kCtx;
    fake::constants["ui/ctx.kind"] = kKind;
    fake::constants["ui/ctx.kind_draw"] = kKindDraw;
    fake::constants["ui/ctx.draw_list"] = kList;
}

void reset() {
    ctl::reset();  // the control's measured clients, map_reset_for_tests (also the layers')
    measured();
    calls.clear();
    images.clear();
    image_faults = false;
    offs.clear();
    held.clear();
    pools.clear();
    destroyed.clear();
    have_seam = true;
}

// One UI frame on the M map: the clip mid, then MapCanvasDraw once per pass in `passes` (true: that pass's UI context
// records draws).
std::vector<bool> g_passes = {true};
bool g_map = true, g_clip_now = true;
void inner(void*, void*) {
    ++fake::frame_calls;
    if (!g_map) return;
    if (g_clip_now)
        if (KilnMidFn m = clip_mid()) {
            KilnRegisters r{};
            r.rsp = reinterpret_cast<uintptr_t>(g_game->stack);
            m(&r, nullptr);
        }
    for (bool drawing : g_passes) {
        g_gate.wire(*g_game, drawing);
        if (DrawHook d = draw_hook()) d(g_game->scope_scaled, g_game->view);
    }
    fake::screen.hud_screen = ctl::kMap;
}
uint64_t g_frame = 500;
void frame(FakeGame& g) {
    g_game = &g;
    fake::screen.frame = ++g_frame;
    for (auto& r : fake::raws)
        if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&inner);
    frame_hook()(g.sys10(), nullptr);
}

// a layer that draws one tile (key 9 over 3000..3256 x 2600..2856: inside the test view) and records its frames
struct Seen {
    std::vector<KilnMapLayerFrame> frames;
    std::vector<KilnMapView> views;
    std::vector<uint32_t> tiles;
    std::vector<KilnResult> rcs;
    int released = 0;
};
void KILN_CALL draw(const KilnMapLayerFrame* f, void* user) {
    auto* s = static_cast<Seen*>(user);
    s->frames.push_back(*f);
    if (f->view) s->views.push_back(*f->view);
    const KilnMapWorldBounds b{3000, 2600, 3256, 2856};
    uint32_t t = 0;
    s->rcs.push_back(map_table()->layer_draw_tile(f, 9, &b, &t));
    s->tiles.push_back(t);
}
void KILN_CALL release(void* user) { ++static_cast<Seen*>(user)->released; }

KilnResult create(Seen* s, KilnHandle* h, uint32_t fog = KILN_MAP_LAYER_BELOW_FOG, KilnOwner owner = 9) {
    KilnMapLayerDesc d{};
    d.size = sizeof d;
    d.fog = fog;
    d.display_name = KilnStr{"Roads", 5};
    return map_table()->layer_create(owner, &d, &draw, &release, s, h);
}
KilnMapLayerInfo info(KilnHandle h = 0, KilnResult* rc = nullptr) {
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    const KilnResult r = map_table()->layer_info(h, &i);
    if (rc) *rc = r;
    return i;
}

void table() {
    reset();
    const KilnMapApi* t = map_table();
    CHECK(t->header.version == 4 && t->header.size == KILN_MAP_V4_SIZE && t->layer_create && t->layer_update &&
              t->layer_destroy && t->layer_draw_tile && t->layer_supply && t->layer_release_tile && t->layer_clear &&
              t->layer_info,
          "the table is v4 (160 bytes) with every layer slot");
    // a v3 caller reads the first 96 bytes: the same members at the same places
    CHECK(offsetof(KilnMapApi, fog_extent) == 88 && reinterpret_cast<const char*>(&t->fog_extent) -
                                                        reinterpret_cast<const char*>(t) == 88 &&
              t->fog_extent == &map_fog_extent,
          "a 96-byte (v3) caller's table is unchanged");
    KilnMapLayerInfo i{};
    i.size = 343;
    CHECK(t->layer_info(0, &i) == KILN_ERR_INVALID_ARGUMENT, "info: a short struct refused");
    Seen s;
    KilnHandle h = 0;
    KilnMapLayerDesc small{};
    small.size = 36;
    small.display_name = KilnStr{"x", 1};
    CHECK(t->layer_create(9, &small, &draw, nullptr, &s, &h) == KILN_ERR_INVALID_ARGUMENT, "create: a short desc refused");
}

void server_and_plan() {
    reset();
    fake::client_side = false;
    Seen s;
    KilnHandle h = 0;
    KilnResult rc;
    CHECK(create(&s, &h) == KILN_ERR_UNAVAILABLE, "a server: create unavailable");
    KilnMapLayerInfo i = info(0, &rc);
    CHECK(rc == KILN_OK && i.available == 0 && std::string(i.reason).find("client-only") != std::string::npos &&
              std::string(i.display_name) == "Map layers",
          "a server: info says layers are client-only (%s)", i.reason);
    fake::client_side = true;

    // map.layers not resolved: off with the reason, nothing of it hooked
    reset();
    fake::rows.erase("map.layers");
    CHECK(create(&s, &h) == KILN_ERR_UNAVAILABLE, "map.layers off: create unavailable");
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("map.layers did not resolve") != std::string::npos,
          "map.layers off: info says why (%s)", i.reason);
    // not qualified
    reset();
    ctl::unqualified.insert("map.layers");
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("measured on") != std::string::npos,
          "map.layers unqualified: info gives the qualification's reason (%s)", i.reason);
    // a wrong order of the sub-layers
    reset();
    fake::constants["map/layer.fog"] = 0x80;
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("look wrong") != std::string::npos,
          "sub-layers out of order: off (%s)", i.reason);
    // no clip (map.view.clip off)
    reset();
    fake::rows.erase("map.view.clip");
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("clip") != std::string::npos, "no clip feature: off (%s)", i.reason);
    // kiln.map's view refused for the process: the layers with it
    reset();
    fake::constants.erase("map/view.size");
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("map view is off") != std::string::npos,
          "the map view refused: layers off (%s)", i.reason);
    // waiting: planned, the hooks wait for the tick; create works
    reset();
    CHECK(create(&s, &h) == KILN_OK && h, "planned: create works before the hooks are in");
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("start") != std::string::npos, "waiting: info says so (%s)", i.reason);
    fake::tick();
    i = info();
    CHECK(i.available == 1 && i.reason[0] == 0, "after kiln.ui's tick: available (%s)", i.reason);
    have_seam = false;
    g_seam = nullptr;
    g_seam_tried_ms = 0;
    i = info();
    CHECK(i.available == 0 && std::string(i.reason).find("native images") != std::string::npos,
          "without kiln-ui's native images: not available, and why (%s)", i.reason);
}

void draws() {
    reset();
    FakeGame g;
    Seen s;
    KilnHandle h = 0;
    create(&s, &h);
    fake::tick();
    std::vector<uint8_t> px(4 * 4 * 4, 0xff);
    uint32_t st = 0, why = 0;
    CHECK(map_table()->layer_supply(h, 1, 9, 4, 4, px.data(), px.size(), 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "supply through the table: accepted by the seam");
    // a layout pass (no draw list) and two passes that record draws, in one frame
    g_passes = {false, true, true};
    frame(g);
    CHECK(s.frames.size() == 2, "callbacks only in the drawing calls: 2 of 3 (%zu)", s.frames.size());
    const std::vector<std::string> one = {"push 81", "draw 265", "pop"};
    std::vector<std::string> want = one;
    want.insert(want.end(), one.begin(), one.end());
    CHECK(calls == want, "each drawing call: push the below-fog sub-layer sigdb gives (0x81), the tile, pop");
    if (!s.frames.empty()) {
        const KilnMapLayerFrame& f = s.frames[0];
        const KilnMapView& v = s.views[0];
        CHECK(f.size == sizeof(KilnMapLayerFrame) && f.layer == h && f.screen == KILN_MAP_SCREEN_STANDALONE &&
                  f.generation == 1 && f.frame == fake::screen.frame + 1 && f.view && v.frame == f.frame,
              "the frame: size, layer, screen, generation 1, the view's frame (size %u, layer %d, screen %u, gen %llu, "
              "frame %llu want %llu, view frame %llu)",
              f.size, f.layer == h, f.screen, (unsigned long long)f.generation, (unsigned long long)f.frame,
              (unsigned long long)(fake::screen.frame + 1), (unsigned long long)v.frame);
        CHECK((v.flags & KILN_MAP_VIEW_OPEN) && (v.flags & KILN_MAP_VIEW_CLIP) && v.map_x == -400 && v.clip_x == 100 &&
                  v.world_width == 10240,
              "the view: open, with the clip and the map's numbers");
        CHECK(s.rcs[0] == KILN_OK && s.tiles[0] == KILN_MAP_TILE_DRAWN, "draw_tile inside the callback: drawn");
    }
    CHECK(!images.empty() && images[0].widget == g.scope_scaled && images[0].id == 0x100 + 9 &&
              std::fabs(images[0].rect[0] - (-400 + 3000 * 0.25f)) < 1e-3f &&
              std::fabs(images[0].rect[1] - (-1200 + (10240 - 2856) * 0.25f)) < 1e-3f,
          "the game's draw: the mapScaled scope as the widget, the seam's id, MapView's projection");
    // AboveFog: the fog's sub-layer
    calls.clear();
    KilnMapLayerDesc d{};
    d.size = sizeof d;
    d.fog = KILN_MAP_LAYER_ABOVE_FOG;
    d.display_name = KilnStr{"Route", 5};
    map_table()->layer_update(h, &d);
    g_passes = {true};
    frame(g);
    CHECK(!calls.empty() && calls.front() == "push 82", "AboveFog: the fog's sub-layer (0x82)");
    // the map closed, the clip not seen, the layer hidden: no callback
    const size_t n = s.frames.size();
    g_map = false;
    frame(g);
    g_map = true;
    g_clip_now = false;
    frame(g);
    g_clip_now = true;
    d.flags = KILN_MAP_LAYER_HIDDEN;
    map_table()->layer_update(h, &d);
    frame(g);
    CHECK(s.frames.size() == n, "map closed, no clip this frame, or hidden: no callback");
    // the menu's map tab
    d.flags = 0;
    map_table()->layer_update(h, &d);
    ctl::g_ui.menu = true;
    ctl::g_ui.tab = ctl::kTabMap;
    for (auto& r : fake::raws)
        if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&ctl::inner);
    ctl::frame(g);
    CHECK(s.frames.size() == n + 1 && s.frames.back().screen == KILN_MAP_SCREEN_MENU_TAB,
          "the in-game menu's map tab: screen MENU_TAB");
    ctl::g_ui = ctl::Ui{};
    // the last frame's HUD screen is the in-game menu (its tab read not seen yet): the menu tab too
    fake::screen.hud_screen = ctl::kMenu;
    frame(g);
    CHECK(s.frames.size() == n + 2 && s.frames.back().screen == KILN_MAP_SCREEN_MENU_TAB,
          "the HUD screen was the in-game menu: screen MENU_TAB");
    fake::screen.hud_screen = ctl::kInGame;  // the M map's first frame: the HUD still says InGame
    frame(g);
    CHECK(s.frames.size() == n + 3 && s.frames.back().screen == KILN_MAP_SCREEN_STANDALONE,
          "the M map's first frame (the HUD screen still InGame): screen STANDALONE");
}

void threads_sessions_owners() {
    reset();
    FakeGame g;
    Seen s;
    KilnHandle h = 0;
    create(&s, &h);
    fake::tick();
    g_passes = {true};
    frame(g);
    CHECK(!s.frames.empty() && s.frames.back().generation == 1, "generation 1");
    // draw_tile from another thread than the UI thread: refused
    {
        KilnMapLayerFrame copy = s.frames.back();
        const KilnMapWorldBounds b{1, 1, 2, 2};
        uint32_t t = 0;
        ctl::this_thread = 78;
        CHECK(map_table()->layer_draw_tile(&copy, 9, &b, &t) == KILN_ERR_WRONG_THREAD, "another thread: wrong thread");
        ctl::this_thread = ctl::ui_thread;
        CHECK(map_table()->layer_draw_tile(&copy, 9, &b, &t) == KILN_ERR_INVALID_ARGUMENT,
              "the UI thread outside the callback: invalid");
    }
    // another world: the next generation; an older one's pixels refused
    fake::client.session = 4;
    frame(g);
    CHECK(s.frames.back().generation == 2, "a new client session: generation 2");
    std::vector<uint8_t> px(16, 1);
    uint32_t st = 0, why = 0;
    CHECK(map_table()->layer_supply(h, 1, 3, 2, 2, px.data(), px.size(), 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_REFUSED && why == KILN_MAP_SUPPLY_WHY_STALE,
          "the last world's generation: refused, stale");
    // the owner retires (kiln.map's owner observer): the layer ends, its release runs once
    map_owner_retired(9);
    const size_t n = s.frames.size();
    frame(g);
    KilnResult rc;
    info(h, &rc);
    CHECK(s.frames.size() == n && s.released == 1 && rc == KILN_ERR_NOT_FOUND,
          "owner retired: no callback, released once, the handle unknown");
}

void a_fault() {
    reset();
    FakeGame g;
    Seen s;
    KilnHandle h = 0;
    create(&s, &h);
    fake::tick();
    std::vector<uint8_t> px(16, 1);
    uint32_t st = 0, why = 0;
    map_table()->layer_supply(h, 1, 9, 2, 2, px.data(), px.size(), 0, &st, &why);
    image_faults = true;
    g_passes = {true};
    frame(g);
    bool off = false;
    for (auto& o : offs) off = off || o == "map.layers";
    const KilnMapLayerInfo i = info();
    CHECK(off && i.available == 0 && std::string(i.reason).find("faulted") != std::string::npos,
          "the game's draw faulted: map.layers reported off, info says why (%s)", i.reason);
    CHECK(!calls.empty() && calls.back() == "pop", "the sub-layer is still popped");
    image_faults = false;
    const size_t n = s.frames.size();
    frame(g);
    CHECK(s.frames.size() == n, "off for the session: no more callbacks");
    CHECK(map_table()->layer_destroy(h) == KILN_OK && s.released == 1, "off: a layer can still be ended, its release runs");
}

// ---- the draw-pass trace (kiln.map v4; docs/kiln/services/map.md "Diagnosing a layer that never draws") ----
bool g_trace_switch = false;
int count_logs(const char* needle) {
    int n = 0;
    for (const std::string& l : fake::logs)
        if (l.find(needle) != std::string::npos) ++n;
    return n;
}
std::string last_log(const char* needle) {
    for (size_t i = fake::logs.size(); i-- > 0;)
        if (fake::logs[i].find(needle) != std::string::npos) return fake::logs[i];
    return {};
}
bool has(const std::string& line, const char* part) { return line.find(part) != std::string::npos; }

void trace() {
    env().map_trace = +[] { return g_trace_switch; };
    // off by default: frames of a map that draws a layer write no trace line
    reset();
    g_trace_switch = false;
    fake::logs.clear();
    {
        FakeGame g;
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_passes = {true};
        fake::ticks = 100000;
        for (int i = 0; i < 5; ++i) frame(g), fake::ticks += 1000;
        g_map = false;
        frame(g);
        g_map = true;
        CHECK(count_logs("kiln.map trace") == 0, "the trace is off by default: no trace line, whatever the map did");
    }

    // The shape the real game gave on 32.25 (kiln#184): MapCenteringFrame is a zero-size anchor, so its rectangle is no game
    // clip (rect_valid=0, as before); no build gives a node's parent pointer yet, so layers clip to the game window,
    // and each stage's line says what it saw. (The choice of the rectangle: anchor() below.)
    reset();
    g_trace_switch = true;
    fake::logs.clear();
    {
        FakeGame g;
        const float anchor[4] = {960, 540, 0, 0};
        std::memcpy(g.node_clip + 0x114, anchor, sizeof anchor);
        // the scope object's [0] is the UI's context, not a node: numbers at its + 0x114 are never a parent's rectangle
        const float not_a_rect[4] = {20, 30, 1880, 1020};
        std::memcpy(g.ui_ctx + 0x114, not_a_rect, sizeof not_a_rect);
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_passes = {true, true};
        fake::ticks = 200000;
        frame(g);
        CHECK(count_logs("kiln.map trace: on") == 1, "the first frame says the trace is on, once");
        for (int i = 0; i < 9; ++i) fake::ticks += 150, frame(g);
        CHECK(count_logs("kiln.map trace [") == 0, "inside the first window (2 s): no block yet");
        fake::ticks = 202000;
        frame(g);
        CHECK(count_logs(" 1 link:") == 1 && count_logs(" 5 layers:") == 1, "after 2 s: one block of five stage lines");
        const std::string link = last_log(" 1 link:"), clip = last_log(" 2 clip:"), gate = last_log(" 3 gate:"),
                          draw = last_log(" 4 draw:"), lay5 = last_log(" 5 layers:");
        CHECK(has(link, "[M map #1,") && has(link, "frames=11 link_calls=22 first_calls=11 view_read_ok=11"),
              "stage 1: the draw link ran in all 11 frames (two passes each) and read the view (%s)", link.c_str());
        CHECK(has(clip, "centering_mid=11 rect_read=11 rect_valid=0 rect=(960.0,540.0,0.0,0.0) parent=none"),
              "stage 2: the clip mid ran, read the zero-size rect, took no clip; no parent pointer, no parent (%s)",
              clip.c_str());
        CHECK(has(clip, "window=(0.0,0.0,1920.0,1080.0) canvas=1920x1080"),
              "stage 2: the game window in UI units and the canvas are there for the next decision (%s)", clip.c_str());
        CHECK(has(gate, "calls=22 stopped[view=0 no_clip=0 not_planned=0 state_not_on=0 no_visible_layer=0] reached=22 "
                        "(planned=1 state=1 layers=1)"),
              "stage 3: every call passed the clip gate on the window's rectangle (%s)", gate.c_str());
        CHECK(has(clip, "source=window used=(0.0,0.0,1920.0,1080.0)"),
              "stage 2 names where the layers' clip came from (%s)", clip.c_str());
        CHECK(has(draw, "calls=22 view_open=22 view_clip=22 context_ok=22") && has(lay5, "passes=22") &&
                  s.frames.size() == 22,
              "stages 4 and 5 ran, and the callbacks with them (%s | %s)", draw.c_str(), lay5.c_str());
    }

    // The same map with a real clip: every stage reaches the callbacks, and the counts say so.
    reset();
    g_trace_switch = true;
    fake::logs.clear();
    {
        FakeGame g;
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        std::vector<uint8_t> px(4 * 4 * 4, 0xff);
        uint32_t st = 0, why = 0;
        map_table()->layer_supply(h, 1, 9, 4, 4, px.data(), px.size(), 0, &st, &why);
        g_passes = {false, true};
        fake::ticks = 300000;
        frame(g);
        fake::ticks = 302500;
        frame(g);
        CHECK(count_logs(" 1 link:") == 1, "a clip: one block after 2.5 s");
        const std::string clip = last_log(" 2 clip:"), gate = last_log(" 3 gate:"), draw = last_log(" 4 draw:"),
                          lay5 = last_log(" 5 layers:");
        CHECK(has(clip, "rect_valid=2 rect=(100.0,60.0,1720.0,960.0)"), "stage 2: the clip rect was valid (%s)", clip.c_str());
        CHECK(has(gate, "calls=4 stopped[view=0 no_clip=0 not_planned=0 state_not_on=0 no_visible_layer=0] reached=4"),
              "stage 3: all four calls passed (%s)", gate.c_str());
        CHECK(has(draw, "calls=4 view_open=4 view_clip=4 context_ok=2 stopped[node=0 owner=0 ctx=0 kind=2 list=0]") &&
                  has(draw, "last_kind=2"),
              "stage 4: the two layout passes stopped at the context's kind (2, not draw), the two drawing passes went on (%s)",
              draw.c_str());
        CHECK(has(lay5, "passes=2 stopped[state=0 bounds=0 no_layers=0] eligible=2 callbacks=2 faulted=0 tiles[drawn=2 pending=0 "
                        "missing=0] visible=x"),
              "stage 5: two passes, one layer each, two callbacks, two tiles drawn (%s)", lay5.c_str());
        // a map whose own rectangle reads as nothing has no view at all: stage 1 sees it, stage 3 stops there
        FakeGame bad;
        const float none[4] = {0, 0, 0, 0};
        std::memcpy(bad.node_scaled + 0x114, none, sizeof none);
        fake::logs.clear();
        fake::ticks = 310000;
        frame(bad);
        fake::ticks = 312600;  // 10 s after the last block: the second window's length
        frame(bad);
        const std::string l1 = last_log(" 1 link:"), g3 = last_log(" 3 gate:");
        CHECK(has(l1, "first_calls=2 view_read_ok=0") && has(g3, "stopped[view=4"),
              "a map whose rectangle reads as nothing: stage 1 reads no view, stage 3 stops at the view (%s)", g3.c_str());
    }

    // Rate limit: a block 2 s after the map opened, the next 10 s after that, then every 30 s; one when the map closes;
    // the menu tab has its own window and name
    reset();
    g_trace_switch = true;
    fake::logs.clear();
    {
        FakeGame g;
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_passes = {true};
        uint64_t t = 400000;
        auto run_to = [&](uint64_t until) {
            while (t < until) fake::ticks = t, frame(g), t += 100;
        };
        run_to(401900);
        CHECK(count_logs(" 1 link:") == 0, "1.9 s: nothing yet");
        run_to(402100);
        CHECK(count_logs(" 1 link:") == 1, "2 s: the first block");
        run_to(411900);
        CHECK(count_logs(" 1 link:") == 1, "9.8 s after it: still one block (hundreds of frames' worth of calls)");
        run_to(412100);
        CHECK(count_logs(" 1 link:") == 2, "10 s after the first: the second block");
        run_to(441900);
        CHECK(count_logs(" 1 link:") == 2, "29.8 s after the second: no third yet");
        run_to(442100);
        CHECK(count_logs(" 1 link:") == 3, "30 s after the second: the third block");
        const std::string l1 = last_log(" 1 link:");
        CHECK(has(l1, "[M map #3,") && has(l1, "frames=300"), "a block counts its own window only (%s)", l1.c_str());
        run_to(442500);
        // closing the map writes what the window saw
        g_map = false;
        fake::ticks = t;
        frame(g);
        g_map = true;
        CHECK(count_logs(" 1 link:") == 4 && has(last_log(" 1 link:"), "closed]"), "the map closing writes a last block");
        // the menu's map tab: its own window
        ctl::g_ui.menu = true;
        ctl::g_ui.tab = ctl::kTabMap;
        for (auto& r : fake::raws)
            if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&ctl::inner);
        fake::ticks = t += 100;
        ctl::frame(g);
        fake::ticks = t += 2100;
        ctl::frame(g);
        CHECK(has(last_log(" 1 link:"), "[menu map tab #5,"), "the menu tab: its own window and name (%s)",
              last_log(" 1 link:").c_str());
        ctl::g_ui = ctl::Ui{};
    }

    // the HUD shows the M map and the draw link does not run: said, at most every 5 s
    reset();
    g_trace_switch = true;
    fake::logs.clear();
    {
        FakeGame g;
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_map = false;
        fake::screen.hud_screen = ctl::kMap;
        fake::ticks = 500000;
        frame(g);
        fake::ticks = 501000;
        frame(g);
        CHECK(count_logs("the HUD shows the map, but kiln.map's MapCanvasDraw link did not run") == 1,
              "the HUD says map, the link did not run: one line, not one per frame");
        fake::ticks = 505100;
        frame(g);
        CHECK(count_logs("the HUD shows the map, but kiln.map's MapCanvasDraw link did not run") == 2, "and again after 5 s");
        g_map = true;
        fake::screen.hud_screen = ctl::kInGame;
    }

    // a session writes at most 150 blocks, then says so once
    reset();
    g_trace_switch = true;
    fake::logs.clear();
    {
        FakeGame g;
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_passes = {true};
        uint64_t t = 600000;
        for (int i = 0; i < 160; ++i) {  // each open and close writes one block
            fake::ticks = t += 100;
            frame(g);
            g_map = false;
            fake::ticks = t += 100;
            frame(g);
            g_map = true;
        }
        CHECK(count_logs(" 1 link:") == 150 && count_logs("150 blocks written; no more this session") == 1,
              "the cap: 150 blocks (%d), one closing line", count_logs(" 1 link:"));
    }
    g_trace_switch = false;
    env().map_trace = nullptr;
}

// ---- the real game's zero-size MapCenteringFrame (kiln#184): the clip map layers get ----
// The frame is a point at the view's centre (the game sizes it 0 x 0), so its rectangle is no clip. Layers clip to the nearest
// ancestor node that has an area (the parent first), through the node's own parent pointer where sigdb gives it
// ("ui/node.parent"; no build does yet), else to the game window; Map.View (HasVisibleFrame) is not touched. The scope
// object's [0] is the UI's context, never read as a node.
void anchor() {
    env().map_trace = +[] { return g_trace_switch; };
    struct Want {
        const char* name;
        const char* source;
        const char* parent;                 // the trace's parent= (the parent node's rectangle, or none)
        double min_x, max_x, min_z, max_z;  // the visible world the callback got (metres)
    };
    enum Shape { kToday, kParent, kGrandparent, kNothing, kLoop };
    const auto run_case = [&](const Want& w, Shape shape) {
        reset();
        g_trace_switch = true;
        fake::logs.clear();
        alignas(16) uint8_t grand[0x200] = {};
        FakeGame g;
        const float anchor[4] = {960, 540, 0, 0};  // MapCenteringFrame: a point at the centre
        std::memcpy(g.node_clip + 0x114, anchor, sizeof anchor);
        // numbers that would pass as a rectangle in the UI's context at the scope object's [0]: never taken
        const float not_a_rect[4] = {10, 10, 500, 500};
        std::memcpy(g.ui_ctx + 0x114, not_a_rect, sizeof not_a_rect);
        if (shape != kToday) {
            // a build that gives the parent pointer, at node + 0 (where the four clients keep it): 0 is an offset,
            // not "unknown"
            fake::constants["ui/node.parent"] = 0;
            FakeGame::put(g.node_clip, 0, reinterpret_cast<uintptr_t>(g.node_parent));
        }
        if (shape == kParent) {  // a parent with an area
            const float parent[4] = {20, 30, 1880, 1020};
            std::memcpy(g.node_parent + 0x114, parent, sizeof parent);
        } else if (shape == kGrandparent) {  // a zero-size parent, a grandparent with an area
            FakeGame::put(g.node_parent, 0, reinterpret_cast<uintptr_t>(grand));
            const float gp[4] = {50, 40, 1800, 1000};
            std::memcpy(grand + 0x114, gp, sizeof gp);
        } else if (shape == kLoop) {  // a parent chain that loops (a bad read): the walk is bounded, then the window
            FakeGame::put(g.node_parent, 0, reinterpret_cast<uintptr_t>(grand));
            FakeGame::put(grand, 0, reinterpret_cast<uintptr_t>(g.node_parent));
        }
        Seen s;
        KilnHandle h = 0;
        create(&s, &h);
        fake::tick();
        g_passes = {true};
        fake::ticks = 600000;
        frame(g);
        CHECK(s.frames.size() == 1, "%s: the layer's callback ran (%zu)", w.name, s.frames.size());
        if (s.frames.size() == 1) {
            const KilnMapWorldBounds& b = s.frames[0].visible;
            CHECK(std::fabs(b.min_x - w.min_x) < 0.5 && std::fabs(b.max_x - w.max_x) < 0.5 &&
                      std::fabs(b.min_z - w.min_z) < 0.5 && std::fabs(b.max_z - w.max_z) < 0.5,
                  "%s: the visible world is the chosen rectangle's (x %.1f..%.1f z %.1f..%.1f)", w.name, b.min_x, b.max_x,
                  b.min_z, b.max_z);
            CHECK((s.views[0].flags & KILN_MAP_VIEW_OPEN) && (s.views[0].flags & KILN_MAP_VIEW_CLIP),
                  "%s: the layer's view carries the clip (the ABI says so)", w.name);
        }
        KilnMapView pv{};
        pv.size = sizeof pv;
        map_table()->view(&pv);
        CHECK((pv.flags & KILN_MAP_VIEW_OPEN) && !(pv.flags & KILN_MAP_VIEW_CLIP) && pv.clip_width == 0,
              "%s: Map.View keeps its meaning: the game's frame has no area, so HasVisibleFrame is false", w.name);
        fake::ticks = 602500;
        frame(g);
        const std::string clip = last_log(" 2 clip:"), gate = last_log(" 3 gate:");
        char src[48], par[64];
        std::snprintf(src, sizeof src, "source=%s", w.source);
        std::snprintf(par, sizeof par, "parent=%s", w.parent);
        CHECK(has(clip, src) && has(clip, par) && has(clip, "rect_valid=0"),
              "%s: the trace's clip line names the source and the parent (%s)", w.name, clip.c_str());
        CHECK(has(gate, "no_clip=0") && has(gate, "reached=2"), "%s: the gate let both calls through (%s)", w.name,
              gate.c_str());
    };
    run_case({"the game today (no parent pointer): the window", "window", "none", 1600, 9280, 1120, 5440}, kToday);
    run_case({"parent first", "parent", "(20.0,30.0,1880.0,1020.0)", 1680, 9200, 1240, 5320}, kParent);
    run_case({"sized grandparent", "ancestor", "(0.0,0.0,0.0,0.0)", 1800, 9000, 1280, 5280}, kGrandparent);
    run_case({"no sized ancestor: the window", "window", "(0.0,0.0,0.0,0.0)", 1600, 9280, 1120, 5440}, kNothing);
    run_case({"a looping parent chain: the window", "window", "(0.0,0.0,0.0,0.0)", 1600, 9280, 1120, 5440}, kLoop);
    g_trace_switch = false;
    env().map_trace = nullptr;
}

void run() {
    install();
    table();
    server_and_plan();
    draws();
    threads_sessions_owners();
    a_fault();
    trace();
    anchor();
    g_passes = {true};
}
}  // namespace lay
