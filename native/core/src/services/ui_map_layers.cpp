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

// The UI context the scope draws into records draws now (the game's own gate: GetUiDrawList(uiCtx) non-null).
bool drawing_context(uintptr_t scope) {
    uintptr_t node = 0, owner = 0, ctx = 0, list = 0;
    uint32_t kind = 0;
    return scope && game_read(scope + static_cast<uintptr_t>(g_ls.scope_node), &node) && node &&
           game_read(node + static_cast<uintptr_t>(g_ls.node_owner), &owner) && owner &&
           game_read(owner + static_cast<uintptr_t>(g_ls.owner_ctx), &ctx) && ctx &&
           game_read(ctx + static_cast<uintptr_t>(g_ls.ctx_kind), &kind) && kind == static_cast<uint32_t>(g_ls.kind_draw) &&
           game_read(ctx + static_cast<uintptr_t>(g_ls.draw_list), &list) && list;
}

}  // namespace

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
    if (!d.view || !(d.view->flags & KILN_MAP_VIEW_OPEN) || !(d.view->flags & KILN_MAP_VIEW_CLIP)) return;
    if (!drawing_context(d.scope)) return;  // a pass that does not record draws (layout): the game draws nothing either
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
    layers().draw(p);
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
