// SPDX-License-Identifier: MIT
// gate: binder localMap (the game's world map as this client draws it: map layers draw inside it, client-owned kind
// localMap, schema/registry/localMap.json; DESIGN 8.1 G15)
// kiln.map v4 (abi/services/kiln_map.h, kiln#184 lane b): map layers, the game side. The pure parts (the layer table,
// the projection and crop, the order, layer_draw_tile's rules, the tile generations, the end of a layer) are
// ui_map_layers_core.cpp; this file gives them an Engine over Env and calls them from kiln.map's own links
// (ui_map.cpp). Plain C++ over Env, so native/core/tests/ui_map_test.cpp builds it against fakes.
// Evidence: docs/re/map.md "Map layers"; definitions: sigdb/symbols/client.d/map-layers.json (4 client builds).
//
//   plan (plan_map, inst_mu)     map.layers resolved and qualified for this build, its sites (SubLayerPush, SubLayerPop,
//                                DrawImageSubUv) and values (the two sub-layers, the draw gate's path) there and sane,
//                                map.view.clip on: else off with the reason layer_info gives;
//   hook (install_map)           kiln.map's links went in: layers draw from the next frame;
//   frame (GameUiFrame's link)   the UI thread's id (layer_draw_tile's thread check) and the client session: a new world
//                                starts every layer's next tile generation;
//   draw (MapCanvasDraw's link)  after the game drew the map, in every call whose UI context records draws (the gate the
//                                game's own draw has: the scope's node, its owner's context, kind == draw, a draw list):
//                                BelowFog layers in map/layer.below_fog's sub-layer, AboveFog layers in map/layer.fog's,
//                                each layer's callback under a structured-exception guard, its tiles through kiln-ui's
//                                native images (kiln.ui.native_image, looked up the first time) and DrawImageSubUv.
// A fault in a game call turns map.layers off for the session (the row says why); a fault in a layer's callback turns
// that layer off. No game memory is written; the game calls are the ones the map's own draw makes, in its own scope.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include "ui_map_layers_core.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {
namespace {

constexpr const char* kLayersRow = "map.layers";

struct LayerSites {
    uintptr_t push = 0, pop = 0, draw = 0;
    int64_t below_fog = 0, fog = 0;                      // the sub-layers (map/layer.*)
    int64_t scope_node = 0, node_owner = 0, owner_ctx = 0;  // the draw gate's path from the scope
    int64_t ctx_kind = 0, kind_draw = 0, draw_list = 0;
};
LayerSites g_ls;                      // map_layers_plan's (inst_mu), read on the UI thread once the hooks are in
std::atomic<bool> g_planned{false};   // the plan found everything
std::atomic<uint32_t> g_ui_thread{0}; // the game's UI thread (GameUiFrame's link)
std::atomic<uint64_t> g_session{0};   // the client session the generations are for
std::atomic<bool> g_session_seen{false};
std::atomic<const KilnNativeImageApi*> g_seam{nullptr};
std::atomic<uint64_t> g_seam_tried_ms{0};

// The engine the pure table runs on: the game's calls through Env's guards.
struct HostEngine final : maplayers::Engine {
    alignas(16) uint8_t scratch[64] = {};  // SubLayerScope's rcx (only returned by it; the pop ignores its argument)

    bool owner_alive(KilnOwner o) override { return env().owner_alive && env().owner_alive(o); }
    bool main_thread() override {
        const uint32_t ui = g_ui_thread.load(std::memory_order_relaxed);
        return ui && env().thread_id && env().thread_id() == ui;
    }
    const KilnNativeImageApi* seam() override {
        if (const KilnNativeImageApi* s = g_seam.load(std::memory_order_acquire)) return s;
        // kiln-ui publishes its table after the core started: looked up again at most once a second until it is there
        const uint64_t now = env().tick_ms ? env().tick_ms() : 0;
        const uint64_t last = g_seam_tried_ms.load(std::memory_order_relaxed);
        if (last && now >= last && now - last < 1000) return nullptr;
        g_seam_tried_ms.store(now ? now : 1, std::memory_order_relaxed);
        const KilnNativeImageApi* s = env().native_image ? env().native_image() : nullptr;
        if (s) g_seam.store(s, std::memory_order_release);
        return s;
    }
    bool push(uint8_t sub) override {
        return env().call_map_sublayer && env().call_map_sublayer(g_ls.push, scratch, sub, true);
    }
    bool pop() override { return env().call_map_sublayer && env().call_map_sublayer(g_ls.pop, scratch, 0, false); }
    bool draw(const void* widget, const float rect[4], uint32_t id, uint64_t uv0, uint64_t uv1, uint64_t colour) override {
        return env().call_map_image && env().call_map_image(g_ls.draw, widget, rect, id, uv0, uv1, colour);
    }
    bool call(KilnMapLayerDrawFn fn, const KilnMapLayerFrame* f, void* user) override {
        return env().call_map_layer && env().call_map_layer(fn, f, user);
    }
    bool release(KilnMapLayerReleaseFn fn, void* user) override {
        return env().call_map_layer_release && env().call_map_layer_release(fn, user);
    }
    void log(int level, const char* text) override { logf(level, "kiln.map: %s", text); }
    void off(const char* why) override {
        if (env().row_off) env().row_off(kLayersRow, why);
    }
};
HostEngine g_engine;

maplayers::Layers& layers() {
    static auto* l = new maplayers::Layers(g_engine);  // never destroyed (a worker may still call a slot at exit)
    return *l;
}

// A slot's start: false on a dedicated server. Plans kiln.map's hooks on first use (as view() does); kiln.map's hooks
// refused for the process turn the layers off with them.
bool ensure() {
    if (!env().client_side || !env().client_side()) return false;
    if (!map_native_ensure() && map_refused() && layers().state() != maplayers::State::off)
        layers().set_state(maplayers::State::off,
                           "kiln.map's map view is off on this build (kiln.log says why): map layers do not draw");
    return true;
}

// The UI context the scope draws into records draws now (the game's own gate: GetUiDrawList(uiCtx) non-null). `step` (the
// trace's) says where it stopped: 0 passes, 1 the scope's node, 2 the node's owner, 3 the owner's context, 4 the context's
// kind (`kind` is what it held), 5 the context's draw list.
bool drawing_context(uintptr_t scope, int* step = nullptr, uint32_t* kind_seen = nullptr) {
    uintptr_t node = 0, owner = 0, ctx = 0, list = 0;
    uint32_t kind = 0;
    int at = 0;
    if (!scope || !game_read(scope + static_cast<uintptr_t>(g_ls.scope_node), &node) || !node) at = 1;
    else if (!game_read(node + static_cast<uintptr_t>(g_ls.node_owner), &owner) || !owner) at = 2;
    else if (!game_read(owner + static_cast<uintptr_t>(g_ls.owner_ctx), &ctx) || !ctx) at = 3;
    else if (!game_read(ctx + static_cast<uintptr_t>(g_ls.ctx_kind), &kind) || kind != static_cast<uint32_t>(g_ls.kind_draw))
        at = 4;
    else if (!game_read(ctx + static_cast<uintptr_t>(g_ls.draw_list), &list) || !list) at = 5;
    if (step) *step = at;
    if (kind_seen) *kind_seen = kind;
    return at == 0;
}

}  // namespace

// ---- the draw-pass trace (see ui_values_internal.h; state is the UI thread's only) ----
namespace {

enum Counter : int {
    kLink, kLinkFirst, kLinkViewOk,                                                          // 1 MapCanvasDraw's link
    kCentering, kCenteringRead, kCenteringClip,                                              // 2 MapCenteringOpen's mid
    kGate, kStopView, kStopClip, kStopPlan, kStopState, kStopLayers, kReached,               // 3 the link's gate
    kDraw, kDrawOpen, kDrawClip, kCtxOk, kCtxNode, kCtxOwner, kCtxCtx, kCtxKind, kCtxList,   // 4 map_layers_draw
    kPass, kPassState, kPassBounds, kPassEmpty, kEligible, kCalled, kFaulted, kDrawn, kPending, kMissing,  // 5 Layers::draw
    kCounters
};
struct Trace {
    uint32_t n[kCounters] = {};
    uint32_t frames = 0;
    float rect[4] = {}, parent[4] = {}, screen[4] = {}, canvas[2] = {}, used[4] = {};
    bool have_rect = false, have_parent = false, have_screen = false;
    ClipSource src = kClipNone;  // where the rectangle layers clip to (used) came from, in the last frame that had one
    uint32_t kind = 0;  // the context kind the last failed kind check read
    KilnMapWorldBounds visible{};
    double ppm = 0;
    bool had_pass = false;
};
struct Window {
    Trace t;
    uint64_t start_ms = 0;
    uint32_t emits = 0;
    bool shown = false;
};
Trace g_tf;                     // this UI frame's
Window g_win[2];                // 0 the M map, 1 the menu's map tab
int g_shown = -1;               // the window the last frame with the map fed, -1 none
uint32_t g_trace_blocks = 0;    // blocks written this session
uint64_t g_nolink_ms = 0;       // the last "HUD shows the map, the link did not run" line
std::atomic<int> g_trace_state{-1};  // -1 not asked yet, 0 off, 1 on

// kiln-game-value: not a game value: Kiln's own trace pacing (milliseconds, blocks)
constexpr uint64_t kTraceFirstMs = 2000, kTraceSecondMs = 10000, kTraceLaterMs = 30000, kTraceNoLinkMs = 5000;
constexpr uint32_t kTraceMaxBlocks = 150;
const char* const kScreenName[2] = {"M map", "menu map tab"};

void trace_merge(Trace& to, const Trace& f) {
    for (int i = 0; i < kCounters; ++i) to.n[i] += f.n[i];
    to.frames += f.frames;
    if (f.have_rect) std::memcpy(to.rect, f.rect, sizeof to.rect), to.have_rect = true;
    if (f.have_parent) std::memcpy(to.parent, f.parent, sizeof to.parent), to.have_parent = true;
    if (f.src != kClipNone) std::memcpy(to.used, f.used, sizeof to.used), to.src = f.src;
    if (f.have_screen) {
        std::memcpy(to.screen, f.screen, sizeof to.screen);
        std::memcpy(to.canvas, f.canvas, sizeof to.canvas);
        to.have_screen = true;
    }
    if (f.n[kCtxKind]) to.kind = f.kind;
    if (f.had_pass) to.visible = f.visible, to.ppm = f.ppm, to.had_pass = true;
}

std::string rect_text(bool have, const float r[4]) {
    if (!have) return "none";
    char t[96];
    std::snprintf(t, sizeof t, "(%.1f,%.1f,%.1f,%.1f)", static_cast<double>(r[0]), static_cast<double>(r[1]),
                  static_cast<double>(r[2]), static_cast<double>(r[3]));
    return t;
}

// One block: a line per stage, the counts of the window since the last block (UI frames in which the map drew).
void trace_emit(int w, uint64_t now, const char* why) {
    Window& win = g_win[w];
    const Trace& t = win.t;
    if (!t.frames) return;
    const auto* n = t.n;
    char head[96];
    std::snprintf(head, sizeof head, "kiln.map trace [%s #%u, %.1f s, %s]", kScreenName[w], g_trace_blocks + 1,
                  static_cast<double>(now - win.start_ms) / 1000.0, why);
    logf(KILN_LOG_INFO, "%s 1 link: frames=%u link_calls=%u first_calls=%u view_read_ok=%u (the game's map draw reached Kiln's "
                        "link; its numbers read)", head, t.frames, n[kLink], n[kLinkFirst], n[kLinkViewOk]);
    static const char* const kSource[] = {"none", "node", "parent", "ancestor", "window"};
    logf(KILN_LOG_INFO, "%s 2 clip: centering_mid=%u rect_read=%u rect_valid=%u rect=%s parent=%s window=%s canvas=%.0fx%.0f "
                        "source=%s used=%s", head, n[kCentering], n[kCenteringRead], n[kCenteringClip],
         rect_text(t.have_rect, t.rect).c_str(), rect_text(t.have_parent, t.parent).c_str(),
         rect_text(t.have_screen, t.screen).c_str(), static_cast<double>(t.canvas[0]), static_cast<double>(t.canvas[1]),
         kSource[t.src], rect_text(t.src != kClipNone, t.used).c_str());
    logf(KILN_LOG_INFO, "%s 3 gate: calls=%u stopped[view=%u no_clip=%u not_planned=%u state_not_on=%u no_visible_layer=%u] "
                        "reached=%u (planned=%d state=%d layers=%zu)", head, n[kGate], n[kStopView], n[kStopClip], n[kStopPlan],
         n[kStopState], n[kStopLayers], n[kReached], g_planned.load() ? 1 : 0, static_cast<int>(layers().state()),
         layers().count());
    logf(KILN_LOG_INFO, "%s 4 draw: calls=%u view_open=%u view_clip=%u context_ok=%u stopped[node=%u owner=%u ctx=%u kind=%u "
                        "list=%u] last_kind=%u", head, n[kDraw], n[kDrawOpen], n[kDrawClip], n[kCtxOk], n[kCtxNode],
         n[kCtxOwner], n[kCtxCtx], n[kCtxKind], n[kCtxList], t.kind);
    char vis[128];
    std::snprintf(vis, sizeof vis, "x %.0f..%.0f z %.0f..%.0f m, %.4f px/m", t.visible.min_x, t.visible.max_x, t.visible.min_z,
                  t.visible.max_z, t.ppm);
    logf(KILN_LOG_INFO, "%s 5 layers: passes=%u stopped[state=%u bounds=%u no_layers=%u] eligible=%u callbacks=%u faulted=%u "
                        "tiles[drawn=%u pending=%u missing=%u] visible=%s", head, n[kPass], n[kPassState], n[kPassBounds],
         n[kPassEmpty], n[kEligible], n[kCalled], n[kFaulted], n[kDrawn], n[kPending], n[kMissing],
         t.had_pass ? vis : "none");
    ++g_trace_blocks;
    if (g_trace_blocks == kTraceMaxBlocks)
        logf(KILN_LOG_INFO, "kiln.map trace: %u blocks written; no more this session", kTraceMaxBlocks);
    win.t = Trace{};
    win.start_ms = now;
    ++win.emits;
}

}  // namespace

bool map_trace_on() {
    int s = g_trace_state.load(std::memory_order_relaxed);
    if (s < 0) {
        s = env().map_trace && env().map_trace() ? 1 : 0;
        g_trace_state.store(s, std::memory_order_relaxed);
        if (s) logf(KILN_LOG_INFO, "kiln.map trace: on (KILN_MAP_LAYERS_TRACE / kiln.json \"mapLayersTrace\"): one block of "
                                   "lines per map screen while the map shows, rate-limited");
    }
    return s == 1 && g_trace_blocks < kTraceMaxBlocks;
}

void map_trace_frame_begin() { g_tf = Trace{}; }

void map_trace_centering(bool read, const float rect[4], bool parent_read, const float parent[4], bool clip) {
    ++g_tf.n[kCentering];
    if (read) {
        ++g_tf.n[kCenteringRead];
        std::memcpy(g_tf.rect, rect, sizeof g_tf.rect);
        g_tf.have_rect = true;
    }
    if (parent_read) std::memcpy(g_tf.parent, parent, sizeof g_tf.parent), g_tf.have_parent = true;
    if (clip) ++g_tf.n[kCenteringClip];
}

void map_trace_link(bool first, bool view_ok) {
    ++g_tf.n[kLink];
    if (first) ++g_tf.n[kLinkFirst], g_tf.n[kLinkViewOk] += view_ok ? 1 : 0;
}

void map_trace_gate(bool view_ok, bool clip) {
    ++g_tf.n[kGate];
    if (!view_ok) ++g_tf.n[kStopView];
    else if (!clip) ++g_tf.n[kStopClip];
    else if (!g_planned.load()) ++g_tf.n[kStopPlan];
    else if (layers().state() != maplayers::State::on) ++g_tf.n[kStopState];
    else if (!layers().any_visible()) ++g_tf.n[kStopLayers];
    else ++g_tf.n[kReached];
}

void map_trace_frame_end(const MapTraceEnd& e) {
    try {  // inside the game's UI frame: a trace that cannot be written (out of memory) is dropped, never thrown through it
        const uint64_t now = env().tick_ms ? env().tick_ms() : 0;
        const int w = e.screen == KILN_MAP_SCREEN_MENU_TAB ? 1 : 0;
        if (g_shown >= 0 && (!e.drawn || g_shown != w)) {  // the map the last frame showed is gone: what it saw so far
            trace_emit(g_shown, now, "closed");
            g_win[g_shown].shown = false;
            g_shown = -1;
        }
        if (!e.drawn) {
            // the HUD says the M map shows and Kiln's link did not run: stage 1 failing, said at most every few seconds
            if (e.hud_map_no_link && (!g_nolink_ms || now < g_nolink_ms || now - g_nolink_ms >= kTraceNoLinkMs)) {
                g_nolink_ms = now ? now : 1;
                logf(KILN_LOG_INFO, "kiln.map trace [M map]: the HUD shows the map, but kiln.map's MapCanvasDraw link did not "
                                    "run in this UI frame (stage 1)");
            }
            return;
        }
        Window& win = g_win[w];
        if (!win.shown) {  // opened: a fresh window
            win = Window{};
            win.shown = true;
            win.start_ms = now;
            g_shown = w;
        }
        g_tf.frames = 1;
        g_tf.src = e.clip_src;
        std::memcpy(g_tf.used, e.clip_used, sizeof g_tf.used);
        if (e.window_ok) {
            std::memcpy(g_tf.screen, e.window, sizeof g_tf.screen);
            std::memcpy(g_tf.canvas, e.canvas, sizeof g_tf.canvas);
            g_tf.have_screen = true;
        }
        trace_merge(win.t, g_tf);
        const uint64_t every = win.emits == 0 ? kTraceFirstMs : win.emits == 1 ? kTraceSecondMs : kTraceLaterMs;
        if (now >= win.start_ms && now - win.start_ms >= every) trace_emit(w, now, "open");
    } catch (...) {
    }
}

void map_layers_plan(bool clip) {
    LayerSites s;
    std::string why;
    std::string q;
    struct Need {
        const char* name;
        int64_t* out;
        int64_t lo, hi;
    };
    const Need need[] = {{"map/layer.below_fog", &s.below_fog, 1, 0xff}, {"map/layer.fog", &s.fog, 1, 0xff},
                         {"ui/scope.node", &s.scope_node, 0, 0x40},      {"ui/node.owner", &s.node_owner, 0, 0x1000},
                         {"ui/owner.ctx", &s.owner_ctx, 0, 0x1000},      {"ui/ctx.kind", &s.ctx_kind, 0, 0x1000},
                         {"ui/ctx.kind_draw", &s.kind_draw, 1, 0xff},    {"ui/ctx.draw_list", &s.draw_list, 8, 0x100000}};
    int64_t terrain = 0, icons = 0;
    if (!env().row_available || !env().row_available(kLayersRow)) {
        why = "map.layers did not resolve on this build (or what it needs is off: map.view, map.view.clip, Kiln's native "
              "images)";
    } else if (!env().qualified || !env().qualified(kLayersRow, &q)) {
        why = q.empty() ? "map.layers is not qualified for this build" : q;
    } else if (!env().symbol("ui/SubLayerPush", &s.push) || !s.push || !env().symbol("ui/SubLayerPop", &s.pop) ||
               !s.pop || !env().symbol("ui/DrawImageSubUv", &s.draw) || !s.draw) {
        why = "map.layers: the game's sub-layer push, pop or image draw did not resolve";
    } else {
        bool ok = env().constant("map/layer.terrain", &terrain) && env().constant("map/layer.icons", &icons);
        for (const Need& n : need) ok = ok && env().constant(n.name, n.out) && *n.out >= n.lo && *n.out <= n.hi;
        // the order the placements rely on (sigdb's test proves it per build; checked again here)
        if (!ok || !(terrain < s.below_fog && s.below_fog < s.fog && s.fog < icons) || (s.draw_list & 7) ||
            (s.node_owner & 7) || (s.owner_ctx & 7) || (s.scope_node & 7))
            why = "map.layers: the map's sub-layers or the draw gate's values did not resolve or look wrong";
        else if (!clip)
            why = "map.view.clip is off on this build: map layers need the map's clip rectangle";
    }
    g_ls = s;
    g_planned = why.empty();
    if (why.empty()) {
        layers().set_state(maplayers::State::waiting, "map layers start with kiln.map's hooks at the next UI frame");
    } else {
        layers().set_state(maplayers::State::off, why);
        logf(KILN_LOG_INFO, "kiln.map: map layers are off (%s)", why.c_str());
    }
}

void map_layers_hook(bool clip) {
    if (!g_planned.load()) return;
    if (!clip) {
        layers().set_state(maplayers::State::off, "kiln.map could not hook the map's clip rectangle: map layers do not draw");
        return;
    }
    layers().set_state(maplayers::State::on, "");
    logf(KILN_LOG_INFO, "kiln.map: map layers draw inside the game's map (sub-layers 0x%llx and 0x%llx)",
         static_cast<unsigned long long>(g_ls.below_fog), static_cast<unsigned long long>(g_ls.fog));
}

void map_layers_frame() {
    if (env().thread_id) g_ui_thread.store(env().thread_id(), std::memory_order_relaxed);
    ClientNow now{};
    if (!env().client || !env().client(&now)) return;
    // another world (or back to the main menu): pixels painted for the last one are refused from now on
    const uint64_t was = g_session.exchange(now.session);
    if (g_session_seen.exchange(true) && was != now.session) layers().next_generation("a world change");
}

bool map_layers_drawing() { return g_planned.load() && layers().state() == maplayers::State::on && layers().any_visible(); }

void map_layers_draw(const MapLayerDraw& d) {
    const bool trace = map_trace_on();
    if (trace) {
        ++g_tf.n[kDraw];
        if (d.view && (d.view->flags & KILN_MAP_VIEW_OPEN)) ++g_tf.n[kDrawOpen];
        if (d.view && (d.view->flags & KILN_MAP_VIEW_CLIP)) ++g_tf.n[kDrawClip];
    }
    if (!d.view || !(d.view->flags & KILN_MAP_VIEW_OPEN) || !(d.view->flags & KILN_MAP_VIEW_CLIP)) return;
    int step = 0;
    uint32_t kind = 0;
    // a pass that does not record draws (layout): the game draws nothing either
    if (!drawing_context(d.scope, trace ? &step : nullptr, trace ? &kind : nullptr)) {
        if (trace) {
            static constexpr Counter at[] = {kCtxNode, kCtxNode, kCtxOwner, kCtxCtx, kCtxKind, kCtxList};
            ++g_tf.n[at[step]];
            if (step == 4) g_tf.kind = kind;
        }
        return;
    }
    if (trace) ++g_tf.n[kCtxOk];
    const KilnMapView& v = *d.view;
    maplayers::DrawPass p;
    p.widget = reinterpret_cast<const void*>(d.scope);
    p.numbers.map_x = v.map_x, p.numbers.map_y = v.map_y, p.numbers.map_w = v.map_width, p.numbers.map_h = v.map_height;
    p.numbers.clip_x = v.clip_x, p.numbers.clip_y = v.clip_y, p.numbers.clip_w = v.clip_width,
    p.numbers.clip_h = v.clip_height;
    p.numbers.world_w = v.world_width, p.numbers.world_d = v.world_depth;
    p.numbers.pixels_per_unit = (v.flags & KILN_MAP_VIEW_PIXELS) ? v.pixels_per_unit : 0;
    p.view = d.view;
    p.screen = d.screen;
    p.frame = v.frame;
    p.below_fog = static_cast<uint8_t>(g_ls.below_fog);
    p.fog = static_cast<uint8_t>(g_ls.fog);
    maplayers::DrawStats stats;
    if (trace) p.stats = &stats;
    layers().draw(p);
    if (!trace) return;
    ++g_tf.n[kPass];
    switch (stats.stop) {
        case maplayers::DrawStats::state_not_on: ++g_tf.n[kPassState]; break;
        case maplayers::DrawStats::bad_numbers: ++g_tf.n[kPassBounds]; break;
        case maplayers::DrawStats::no_layers: ++g_tf.n[kPassEmpty]; break;
        default: g_tf.had_pass = true, g_tf.visible = stats.visible, g_tf.ppm = stats.pixels_per_metre; break;
    }
    g_tf.n[kEligible] += stats.eligible, g_tf.n[kCalled] += stats.called, g_tf.n[kFaulted] += stats.faulted;
    g_tf.n[kDrawn] += stats.drawn, g_tf.n[kPending] += stats.pending, g_tf.n[kMissing] += stats.missing;
}

void map_layers_owner_retired(KilnOwner owner) { layers().owner_retired(owner); }

void map_layers_reset_for_tests() {
    layers().reset();
    g_ls = LayerSites{};
    g_planned = false;
    g_ui_thread = 0;
    g_session = 0;
    g_session_seen = false;
    g_seam = nullptr;
    g_seam_tried_ms = 0;
    g_tf = Trace{};
    g_win[0] = g_win[1] = Window{};
    g_shown = -1;
    g_trace_blocks = 0;
    g_nolink_ms = 0;
    g_trace_state = -1;
}

// ---- the v4 slots ----
KilnResult KILN_CALL map_layer_create(KilnOwner owner, const KilnMapLayerDesc* desc, KilnMapLayerDrawFn draw,
                                      KilnMapLayerReleaseFn release, void* user, KilnHandle* out) {
    try {
        if (!ensure()) return KILN_ERR_UNAVAILABLE;
        return layers().create(owner, desc, draw, release, user, out);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_update(KilnHandle layer, const KilnMapLayerDesc* desc) {
    try {
        if (!ensure()) return KILN_ERR_UNAVAILABLE;
        return layers().update(layer, desc);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_destroy(KilnHandle layer) {
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        return layers().destroy(layer);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_draw_tile(const KilnMapLayerFrame* frame, uint64_t key, const KilnMapWorldBounds* bounds,
                                         uint32_t* tile) {
    try {
        return layers().draw_tile(frame, key, bounds, tile);  // only inside a callback, which only a client runs
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_supply(KilnHandle layer, uint64_t generation, uint64_t key, uint32_t width,
                                      uint32_t height, const uint8_t* rgba8, uint64_t bytes, uint32_t stride,
                                      uint32_t* status, uint32_t* why) {
    try {
        if (!ensure()) return KILN_ERR_UNAVAILABLE;
        return layers().supply(layer, generation, key, width, height, rgba8, bytes, stride, status, why);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_release_tile(KilnHandle layer, uint64_t key) {
    try {
        if (!ensure()) return KILN_ERR_UNAVAILABLE;
        return layers().release_tile(layer, key);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_clear(KilnHandle layer) {
    try {
        if (!ensure()) return KILN_ERR_UNAVAILABLE;
        return layers().clear(layer);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_layer_info(KilnHandle layer, KilnMapLayerInfo* out) {
    try {
        if (!out || out->size < sizeof(KilnMapLayerInfo)) return KILN_ERR_INVALID_ARGUMENT;
        if (!env().client_side || !env().client_side()) {
            if (layer) return KILN_ERR_NOT_FOUND;  // no layer is ever made on a server
            KilnMapLayerInfo i{};
            i.size = sizeof i;
            std::snprintf(i.display_name, sizeof i.display_name, "%s", "Map layers");
            std::snprintf(i.reason, sizeof i.reason, "%s", "map layers are client-only: this is a dedicated server");
            std::memcpy(out, &i, sizeof i);
            return KILN_OK;
        }
        ensure();
        return layers().info(layer, out);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

}  // namespace kiln::uivalues
