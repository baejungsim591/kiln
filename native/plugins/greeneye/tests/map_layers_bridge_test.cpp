// SPDX-License-Identifier: MIT
// A Greeneye mod's map layer through Kiln's Greeneye bridge (kiln#184 lane b): the mod asks the bridge with its token, takes
// kiln.map v4 from the KilnApi it gets (service("kiln.map", 4), header.size >= KILN_MAP_V4_SIZE) and makes a layer with the
// owner the bridge gave it. A hot reload retires that generation (bridge.h: Retiring, release) and revokes its owner at
// the next tick; kiln.map ends the old owner's layers there (its owner-retiring observer: Layers::owner_retired), so the
// old layer is gone (no callback after the revoke, its release once, its handle NOT_FOUND) while the new generation's
// owner makes and draws its own. The kiln.map side is kiln.map v4's real layer table (ui_map_layers_core.cpp) behind a
// table like ui_map_layers.cpp's; the core is faked (owners, the tick, the retiring observer). No Windows code runs.
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "../src/bridge.h"
#include "../../../core/src/services/ui_map_layers_core.cpp"

using namespace kiln::uivalues::maplayers;

static int failed = 0, checks = 0;
static void check(bool ok, const char* what) {
    ++checks;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failed += !ok;
}

namespace {
// ---- the core: owners, the tick, and owner_revoke telling kiln.map (subscribe_owner_retiring's observer) ----
std::mutex mu;
KilnOwner next_owner = 100;
std::set<KilnOwner> live;
std::vector<std::pair<KilnTaskFn, void*>> posted;
Layers* layers = nullptr;

KilnOwner KILN_CALL owner_create(KilnStr) {
    std::lock_guard l(mu);
    live.insert(next_owner);
    return next_owner++;
}
void KILN_CALL owner_revoke(KilnOwner o) {
    {
        std::lock_guard l(mu);
        live.erase(o);
    }
    layers->owner_retired(o);  // kiln.map's owner-retiring observer (map_owner_retired -> map_layers_owner_retired)
}
KilnResult KILN_CALL post(KilnOwner, KilnTaskFn fn, void* user) {
    std::lock_guard l(mu);
    posted.emplace_back(fn, user);
    return KILN_OK;
}
uint32_t KILN_CALL side() { return KILN_SIDE_CLIENT; }
uintptr_t KILN_CALL world(uint32_t kind) { return kind == KILN_WORLD_SERVER ? 0x5e5e : 0; }  // a client hosting
void tick() {
    std::vector<std::pair<KilnTaskFn, void*>> run;
    {
        std::lock_guard l(mu);
        run.swap(posted);
    }
    for (auto& [fn, user] : run) fn(user);
}

// ---- kiln.ui.native_image: one pool per layer; every supplied key is ready at once ----
std::map<KilnHandle, std::set<uint64_t>> pools;
KilnHandle next_pool = 1;
std::set<KilnHandle> pools_gone;
KilnResult KILN_CALL pool_create(KilnOwner, KilnHandle* out) {
    std::lock_guard l(mu);
    pools[*out = next_pool++];
    return KILN_OK;
}
KilnResult KILN_CALL pool_destroy(KilnHandle p) {
    std::lock_guard l(mu);
    pools_gone.insert(p);
    return pools.erase(p) ? KILN_OK : KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL nimg_supply(KilnHandle p, uint64_t key, uint32_t, uint32_t, const uint8_t*, uint32_t, uint32_t* st,
                                 uint32_t* why) {
    std::lock_guard l(mu);
    if (!pools.count(p)) return KILN_ERR_NOT_FOUND;
    pools[p].insert(key);
    *st = KILN_MAP_SUPPLY_ACCEPTED;
    *why = KILN_MAP_SUPPLY_WHY_NONE;
    return KILN_OK;
}
KilnResult KILN_CALL nimg_release(KilnHandle, uint64_t) { return KILN_OK; }
KilnResult KILN_CALL nimg_clear(KilnHandle) { return KILN_OK; }
KilnResult KILN_CALL nimg_resolve(KilnHandle p, uint64_t key, const void*, KilnNativeImageUse* out) {
    std::lock_guard l(mu);
    const bool ready = pools.count(p) && pools[p].count(key);
    out->size = sizeof *out;
    out->state = ready ? KILN_NIMG_READY : KILN_NIMG_MISSING;
    out->ui_id = ready ? 0x100 : 0;
    out->width = out->height = 4;
    return KILN_OK;
}
KilnResult KILN_CALL nimg_idle(KilnHandle, uint32_t) { return KILN_OK; }
KilnResult KILN_CALL nimg_status(KilnHandle, KilnNativeImageStatus* out) {
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->available = 1;
    return KILN_OK;
}
const KilnNativeImageApi seam_api = {{sizeof(KilnNativeImageApi), KILN_NATIVE_IMAGE_VERSION}, &pool_create, &pool_destroy,
                                     &nimg_supply, &nimg_release, &nimg_clear, &nimg_resolve, &nimg_idle, &nimg_status};

// ---- kiln.map's engine: the game's draws recorded, callbacks called as they are ----
struct Host : Engine {
    int draws = 0;
    bool owner_alive(KilnOwner o) override {
        std::lock_guard l(mu);
        return live.count(o) != 0;
    }
    bool main_thread() override { return true; }
    const KilnNativeImageApi* seam() override { return &seam_api; }
    bool push(uint8_t) override { return true; }
    bool pop() override { return true; }
    bool draw(const void*, const float*, uint32_t, uint64_t, uint64_t, uint64_t) override { return ++draws, true; }
    bool call(KilnMapLayerDrawFn fn, const KilnMapLayerFrame* f, void* user) override { return fn(f, user), true; }
    bool release(KilnMapLayerReleaseFn fn, void* user) override { return fn(user), true; }
    void log(int, const char*) override {}
    void off(const char*) override {}
} host;
Layers table_layers(host);

// ---- the kiln.map v4 table a Greeneye mod gets from service("kiln.map", 4): the layer slots on table_layers ----
KilnResult KILN_CALL t_create(KilnOwner o, const KilnMapLayerDesc* d, KilnMapLayerDrawFn fn, KilnMapLayerReleaseFn r,
                              void* u, KilnHandle* out) {
    return table_layers.create(o, d, fn, r, u, out);
}
KilnResult KILN_CALL t_update(KilnHandle h, const KilnMapLayerDesc* d) { return table_layers.update(h, d); }
KilnResult KILN_CALL t_destroy(KilnHandle h) { return table_layers.destroy(h); }
KilnResult KILN_CALL t_draw_tile(const KilnMapLayerFrame* f, uint64_t k, const KilnMapWorldBounds* b, uint32_t* t) {
    return table_layers.draw_tile(f, k, b, t);
}
KilnResult KILN_CALL t_supply(KilnHandle h, uint64_t g, uint64_t k, uint32_t w, uint32_t ht, const uint8_t* px, uint64_t n,
                              uint32_t s, uint32_t* st, uint32_t* why) {
    return table_layers.supply(h, g, k, w, ht, px, n, s, st, why);
}
KilnResult KILN_CALL t_release_tile(KilnHandle h, uint64_t k) { return table_layers.release_tile(h, k); }
KilnResult KILN_CALL t_clear(KilnHandle h) { return table_layers.clear(h); }
KilnResult KILN_CALL t_info(KilnHandle h, KilnMapLayerInfo* out) { return table_layers.info(h, out); }
KilnMapApi map_api = [] {
    KilnMapApi t{};
    t.header = {KILN_MAP_V4_SIZE, KILN_MAP_VERSION};
    t.layer_create = &t_create, t.layer_update = &t_update, t.layer_destroy = &t_destroy;
    t.layer_draw_tile = &t_draw_tile, t.layer_supply = &t_supply, t.layer_release_tile = &t_release_tile;
    t.layer_clear = &t_clear, t.layer_info = &t_info;
    return t;
}();
const void* KILN_CALL service(KilnStr name, uint32_t min_version) {
    return std::string(name.ptr, name.len) == KILN_MAP_SERVICE && min_version <= KILN_MAP_VERSION ? &map_api : nullptr;
}

// ---- one drawing call of the open map ----
KilnMapView view{};
void draw_map() {
    DrawPass p;
    p.widget = &view;
    p.numbers.map_x = -400, p.numbers.map_y = -1200, p.numbers.map_w = 2560, p.numbers.map_h = 2560;
    p.numbers.clip_x = 100, p.numbers.clip_y = 60, p.numbers.clip_w = 1720, p.numbers.clip_h = 960;
    p.numbers.world_w = p.numbers.world_d = 10240;
    p.numbers.pixels_per_unit = 1.3333;
    p.view = &view;
    p.frame = ++view.frame;
    p.below_fog = 0x81, p.fog = 0x82;
    table_layers.draw(p);
}

// ---- a Greeneye mod's generation: what it does with the bridge's answer ----
struct ModGen {
    const KilnMapApi* map = nullptr;
    KilnOwner owner = 0;
    KilnHandle layer = 0;
    int frames = 0, released = 0;
    uint32_t last_tile = 0;
    uint64_t generation = 0;
};
void KILN_CALL mod_draw(const KilnMapLayerFrame* f, void* user) {
    auto* g = static_cast<ModGen*>(user);
    ++g->frames;
    g->generation = f->generation;
    const KilnMapWorldBounds b{3000, 2600, 3256, 2856};
    g->map->layer_draw_tile(f, 7, &b, &g->last_tile);
}
void KILN_CALL mod_release(void* user) { ++static_cast<ModGen*>(user)->released; }
}  // namespace

int main() {
    layers = &table_layers;
    table_layers.set_state(State::on, "");
    KilnApi api{};
    api.size = sizeof api;
    api.owner_create = &owner_create;
    api.owner_revoke = &owner_revoke;
    api.post = &post;
    api.side = &side;
    api.world = &world;
    api.service = &service;
    const KilnOwner by = owner_create(KilnStr{"kiln-greeneye", 13});

    kgreeneye::bridge::Tokens tokens;
    kgreeneye::bridge::Retiring retiring;
    int gen1_token = 0, gen2_token = 0;
    tokens.add(&gen1_token, "roads");
    auto ask = [&](const void* token, ModGen& g) -> KilnResult {
        KilnGreeneyeBridge b{};
        b.size = sizeof b;
        const KilnResult rc = kgreeneye::bridge::answer(
            token, &b, &api, [&](const void* t, std::string* id) { return tokens.find(t, id); },
            [&](const void* t, const std::string&, KilnOwner* o) {
                return tokens.owner(t, o, [](const std::string& id) {
                    const std::string n = "greeneye:" + id;
                    return owner_create(KilnStr{n.data(), n.size()});
                });
            });
        if (rc != KILN_OK) return rc;
        g.owner = b.owner;
        g.map = static_cast<const KilnMapApi*>(b.api->service(KilnStr{KILN_MAP_SERVICE, sizeof KILN_MAP_SERVICE - 1}, 4));
        if (!g.map || g.map->header.size < KILN_MAP_V4_SIZE) return KILN_ERR_UNAVAILABLE;
        KilnMapLayerDesc d{};
        d.size = sizeof d;
        d.display_name = KilnStr{"Roads", 5};
        return g.map->layer_create(g.owner, &d, &mod_draw, &mod_release, &g, &g.layer);
    };

    // the first generation: the bridge, kiln.map v4, a layer under the generation's own owner, drawn and supplied
    ModGen g1;
    check(ask(&gen1_token, g1) == KILN_OK && g1.map == &map_api && g1.owner && g1.layer, "a Greeneye mod reaches kiln.map v4 "
                                                                                          "through the bridge and makes a layer "
                                                                                          "under its generation's owner");
    draw_map();
    uint8_t px[4 * 4 * 4] = {};
    uint32_t st = 0, why = 0;
    check(g1.frames == 1 && g1.last_tile == KILN_MAP_TILE_MISSING && g1.generation == 1, "drawn: the tile is missing at first");
    check(g1.map->layer_supply(g1.layer, g1.generation, 7, 4, 4, px, sizeof px, 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "its pixels are accepted");
    draw_map();
    check(g1.frames == 2 && g1.last_tile == KILN_MAP_TILE_DRAWN && host.draws == 1, "then drawn");

    // a hot reload: the next generation takes over (Swap queues the old one), the loader's safe point drains the queue
    tokens.add(&gen2_token, "roads");
    retiring.push(&gen1_token, true);
    KilnOwner released_owner = 0;
    retiring.drain(tokens, [&](const void*, KilnOwner o, bool) {
        released_owner = o;
        kgreeneye::bridge::release(&api, nullptr, by, o, false);
    });
    check(released_owner == g1.owner, "the old generation's owner is released");
    draw_map();
    check(g1.frames == 3 && g1.released == 0, "until Kiln's next tick its layer still draws (the owner lives until then)");
    tick();  // the revoke runs on the tick: kiln.map ends the old owner's layers
    check(g1.released == 1, "the old layer is released once, at the revoke");
    draw_map();
    check(g1.frames == 3, "no callback after the revoke");
    KilnMapLayerInfo info{};
    info.size = sizeof info;
    check(g1.map->layer_destroy(g1.layer) == KILN_ERR_NOT_FOUND && g1.map->layer_info(g1.layer, &info) == KILN_ERR_NOT_FOUND &&
              g1.map->layer_supply(g1.layer, 1, 7, 4, 4, px, sizeof px, 0, &st, &why) == KILN_ERR_NOT_FOUND,
          "the old handle answers NOT_FOUND");
    check(pools_gone.size() == 1, "its tiles' pool is gone");
    ModGen stale;
    check(ask(&gen1_token, stale) == KILN_ERR_REVOKED && stale.layer == 0, "the old token is refused (REVOKED)");

    // the new generation: its own owner, its own layer, drawn
    ModGen g2;
    check(ask(&gen2_token, g2) == KILN_OK && g2.owner && g2.owner != g1.owner && g2.layer && g2.layer != g1.layer,
          "the new generation makes its layer under its own owner");
    draw_map();
    check(g2.frames == 1 && g1.frames == 3, "the new layer draws, the old one does not");
    check(g2.map->layer_supply(g2.layer, g2.generation, 7, 4, 4, px, sizeof px, 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "and takes pixels");
    draw_map();
    check(g2.last_tile == KILN_MAP_TILE_DRAWN && g2.released == 0, "and draws them");
    check(g2.map->layer_destroy(g2.layer) == KILN_OK && g2.released == 1, "the mod can end its layer itself (release once)");

    std::printf("map_layers_bridge_test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
