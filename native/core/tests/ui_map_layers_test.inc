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

void run() {
    install();
    table();
    server_and_plan();
    draws();
    threads_sessions_owners();
    a_fault();
    g_passes = {true};
}
}  // namespace lay
