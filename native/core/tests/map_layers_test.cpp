// SPDX-License-Identifier: MIT
// Host tests of kiln.map v4's pure parts (src/services/ui_map_layers_core.h, kiln#184 lane b) with a fake engine and a
// fake native-image seam (kiln.ui.native_image v1; no lane-a code): the projection against MapView's own math, the crop
// at every edge and corner, the order by placement, sort order and age, the sub-layer each placement draws in, the
// callbacks and layer_draw_tile's frame and thread rules, destroy and owner retirement during a pass, the size guards, the
// fault guards, the supply answers and the seam's pools. Run by test-ui-map.sh (ASan/UBSan, and again under TSan).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../src/services/ui_map_layers_core.cpp"

using namespace kiln::uivalues::maplayers;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                      \
    do {                                      \
        if (cond) {                           \
            ++g_pass;                         \
        } else {                              \
            std::printf("FAIL " __VA_ARGS__); \
            std::printf("\n");                \
            ++g_fail;                         \
        }                                     \
    } while (0)

namespace {

// ---- a fake seam: pools of keyed tiles, each MISSING, PENDING or READY ----
struct FakeSeam {
    std::mutex mu;
    KilnHandle next = 100;
    std::map<KilnHandle, KilnOwner> pools;        // live pools and their owners
    std::set<KilnHandle> destroyed;
    std::map<std::pair<KilnHandle, uint64_t>, uint32_t> tiles;  // state per (pool, key)
    std::map<KilnHandle, uint32_t> idle;
    int resolves = 0, supplies = 0;  // resolves: of tile keys (the epoch's read, key 0, is counted in epoch_reads)
    int epoch_reads = 0, clears = 0;
    uint32_t epoch = 0;  // kiln_native_image.h "Epoch": every resolve answer carries it
    uint32_t supply_status = KILN_MAP_SUPPLY_ACCEPTED, supply_why = KILN_MAP_SUPPLY_WHY_NONE;
    uint32_t available = 1;
    const void* last_widget = nullptr;
    std::function<void()> during_supply;  // runs inside supply, after the copy (a clear racing it)
} seam;

KilnResult KILN_CALL s_pool_create(KilnOwner owner, KilnHandle* out) {
    std::lock_guard l(seam.mu);
    *out = seam.next++;
    seam.pools[*out] = owner;
    return KILN_OK;
}
KilnResult KILN_CALL s_pool_destroy(KilnHandle pool) {
    std::lock_guard l(seam.mu);
    if (!seam.pools.erase(pool)) return KILN_ERR_NOT_FOUND;
    seam.destroyed.insert(pool);
    return KILN_OK;
}
KilnResult KILN_CALL s_supply(KilnHandle pool, uint64_t key, uint32_t, uint32_t, const uint8_t* px, uint32_t,
                              uint32_t* status, uint32_t* why) {
    std::lock_guard l(seam.mu);
    ++seam.supplies;
    if (!seam.pools.count(pool)) return KILN_ERR_NOT_FOUND;
    (void)px[0];
    *status = seam.supply_status;
    *why = seam.supply_why;
    if (*status == KILN_MAP_SUPPLY_ACCEPTED) seam.tiles[{pool, key}] = KILN_NIMG_PENDING;
    if (seam.during_supply) {
        auto f = std::move(seam.during_supply);
        seam.during_supply = nullptr;
        seam.mu.unlock();
        f();
        seam.mu.lock();
    }
    return KILN_OK;
}
KilnResult KILN_CALL s_release(KilnHandle pool, uint64_t key) {
    std::lock_guard l(seam.mu);
    seam.tiles.erase({pool, key});
    return KILN_OK;
}
KilnResult KILN_CALL s_clear(KilnHandle pool) {
    std::lock_guard l(seam.mu);
    ++seam.clears;
    std::erase_if(seam.tiles, [&](const auto& t) { return t.first.first == pool; });
    return KILN_OK;
}
KilnResult KILN_CALL s_resolve(KilnHandle pool, uint64_t key, const void* widget, KilnNativeImageUse* out) {
    std::lock_guard l(seam.mu);
    ++(key ? seam.resolves : seam.epoch_reads);
    seam.last_widget = widget;
    const auto it = seam.tiles.find({pool, key});
    out->size = sizeof *out;
    out->state = it == seam.tiles.end() || !seam.pools.count(pool) ? KILN_NIMG_MISSING : it->second;
    out->ui_id = out->state == KILN_NIMG_READY ? static_cast<uint32_t>(0x7000 + key) : 0;
    out->width = out->height = 256;
    out->epoch = seam.epoch;
    return KILN_OK;
}
KilnResult KILN_CALL s_set_idle(KilnHandle pool, uint32_t idle) {
    std::lock_guard l(seam.mu);
    seam.idle[pool] = idle;
    return KILN_OK;
}
KilnResult KILN_CALL s_status(KilnHandle pool, KilnNativeImageStatus* out) {
    std::lock_guard l(seam.mu);
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->available = seam.available;
    if (!seam.available) std::snprintf(out->reason, sizeof out->reason, "native images are off (test)");
    // as the real seam: tiles counts every key held; a pending tile is a CPU copy with no GPU image yet, so images
    // counts the ready ones only
    for (const auto& [k, st] : seam.tiles)
        if (!pool || k.first == pool) {
            ++out->tiles;
            if (st == KILN_NIMG_READY) ++out->images;
            if (st == KILN_NIMG_PENDING) ++out->pending;
            out->gpu_bytes += st == KILN_NIMG_READY ? 256 * 256 * 4 : 0;
        }
    out->uploaded = 5;
    out->evicted = 2;
    return KILN_OK;
}
const KilnNativeImageApi seam_api = {{sizeof(KilnNativeImageApi), KILN_NATIVE_IMAGE_VERSION},
                                     &s_pool_create, &s_pool_destroy, &s_supply, &s_release, &s_clear,
                                     &s_resolve, &s_set_idle, &s_status};

// ---- a fake engine: the game's calls recorded in order ----
struct Fake : Engine {
    std::mutex mu;
    std::set<KilnOwner> dead_owners;
    std::atomic<bool> on_main{true};
    bool have_seam = true;
    bool fault_push = false, fault_draw = false;
    std::set<KilnHandle> fault_layers;  // their callback "faults"
    std::vector<std::string> calls;     // "push 81", "pop", "draw <id>", "call <handle>"
    struct Drawn {
        const void* widget;
        float rect[4];
        uint32_t id;
        uint64_t uv0, uv1, colour;
    };
    std::vector<Drawn> drawn;
    std::vector<std::string> logs, offs;
    std::function<void(const KilnMapLayerFrame*)> inside;  // runs inside every callback (after the record)

    std::function<void()> after_owner_check;
    bool owner_alive(KilnOwner o) override {
        bool alive;
        std::function<void()> after;
        {
            std::lock_guard l(mu);
            alive = o && !dead_owners.count(o);
            after = std::exchange(after_owner_check, nullptr);
        }
        if (after) after();
        return alive;
    }
    bool main_thread() override { return on_main.load(); }
    const KilnNativeImageApi* seam() override { return have_seam ? &seam_api : nullptr; }
    bool push(uint8_t sub) override {
        char t[16];
        std::snprintf(t, sizeof t, "push %x", sub);
        calls.emplace_back(t);
        return !fault_push;
    }
    bool pop() override {
        calls.emplace_back("pop");
        return true;
    }
    bool draw(const void* w, const float rect[4], uint32_t id, uint64_t uv0, uint64_t uv1, uint64_t colour) override {
        calls.emplace_back("draw " + std::to_string(id));
        Drawn d{w, {rect[0], rect[1], rect[2], rect[3]}, id, uv0, uv1, colour};
        drawn.push_back(d);
        return !fault_draw;
    }
    std::vector<std::pair<void*, bool>> released;  // (user, on the main thread)
    bool release(KilnMapLayerReleaseFn fn, void* user) override {
        {
            std::lock_guard l(mu);
            released.emplace_back(user, on_main.load());
        }
        fn(user);
        return true;
    }
    bool call(KilnMapLayerDrawFn fn, const KilnMapLayerFrame* f, void* user) override {
        calls.emplace_back("call " + std::to_string(f->layer));
        if (fault_layers.count(f->layer)) return false;
        fn(f, user);
        if (inside) inside(f);
        return true;
    }
    void log(int, const char* text) override { logs.emplace_back(text); }
    void off(const char* why) override { offs.emplace_back(why); }
} eng;

Layers* g_layers = nullptr;

// A layer callback: draws the tiles in `want` (key -> bounds) and records each answer.
struct Want {
    std::vector<std::pair<uint64_t, KilnMapWorldBounds>> tiles;
    std::vector<uint32_t> answers;
    std::vector<KilnResult> rcs;
    const KilnMapLayerFrame* seen = nullptr;
    KilnMapLayerFrame copy{};
    int calls = 0;
};
void KILN_CALL draw_cb(const KilnMapLayerFrame* f, void* user) {
    auto* w = static_cast<Want*>(user);
    ++w->calls;
    w->seen = f;
    w->copy = *f;
    for (auto& [key, b] : w->tiles) {
        uint32_t t = 0;
        w->rcs.push_back(g_layers->draw_tile(f, key, &b, &t));
        w->answers.push_back(t);
    }
}

KilnMapLayerDesc desc(const char* name, uint32_t fog = KILN_MAP_LAYER_BELOW_FOG, int32_t sort = 0, float t = 0,
                      uint32_t flags = 0) {
    KilnMapLayerDesc d{};
    d.size = sizeof d;
    d.fog = fog;
    d.display_name = KilnStr{name, std::strlen(name)};
    d.sort_order = sort;
    d.transparency = t;
    d.flags = flags;
    return d;
}

// The test view: the whole world (10240 m square) at 0.25 units a metre = 2560 units, panned to (-400, -1200); the map
// shows in {100, 60, 1720, 960}; 4/3 pixels a unit.
ViewNumbers numbers() {
    ViewNumbers v;
    v.map_x = -400, v.map_y = -1200, v.map_w = 2560, v.map_h = 2560;
    v.clip_x = 100, v.clip_y = 60, v.clip_w = 1720, v.clip_h = 960;
    v.world_w = 10240, v.world_d = 10240;
    v.pixels_per_unit = 4.0 / 3.0;
    return v;
}
KilnMapView g_view{};
DrawPass pass() {
    DrawPass p;
    p.widget = &g_view;
    p.numbers = numbers();
    p.view = &g_view;
    p.screen = KILN_MAP_SCREEN_STANDALONE;
    p.frame = 41;
    p.below_fog = 0x81;
    p.fog = 0x82;
    return p;
}
// MapView's own math (Kiln.Map's WorldToScreen, in UI units): x east from the map's left edge, z north from its bottom
double ux_of(const ViewNumbers& v, double x) { return v.map_x + x / v.world_w * v.map_w; }
double uy_of(const ViewNumbers& v, double z) { return v.map_y + (1 - z / v.world_d) * v.map_h; }
bool near(double a, double b, double eps = 1e-3) { return std::fabs(a - b) <= eps; }
float lo(uint64_t p) {
    float f;
    const uint32_t b = static_cast<uint32_t>(p);
    std::memcpy(&f, &b, 4);
    return f;
}
float hi(uint64_t p) {
    float f;
    const uint32_t b = static_cast<uint32_t>(p >> 32);
    std::memcpy(&f, &b, 4);
    return f;
}

void reset() {
    g_layers->reset();
    g_layers->set_state(State::on, "");
    {
        std::lock_guard l(seam.mu);
        seam.pools.clear();
        seam.destroyed.clear();
        seam.tiles.clear();
        seam.idle.clear();
        seam.resolves = seam.supplies = 0;
        seam.epoch_reads = seam.clears = 0;
        seam.epoch = 0;
        seam.supply_status = KILN_MAP_SUPPLY_ACCEPTED;
        seam.supply_why = KILN_MAP_SUPPLY_WHY_NONE;
        seam.available = 1;
        seam.during_supply = nullptr;
    }
    eng.released.clear();
    eng.dead_owners.clear();
    eng.on_main = true;
    eng.have_seam = true;
    eng.fault_push = eng.fault_draw = false;
    eng.fault_layers.clear();
    eng.calls.clear();
    eng.drawn.clear();
    eng.logs.clear();
    eng.offs.clear();
    eng.inside = nullptr;
}

void set_ready(KilnHandle layer, uint64_t key, uint32_t state = KILN_NIMG_READY) {
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    (void)layer;
    std::lock_guard l(seam.mu);
    for (auto& [k, st] : seam.tiles)
        if (k.second == key) st = state;
}

// ---- geometry ----
void geometry() {
    const ViewNumbers v = numbers();
    CHECK(view_ok(v), "the test view is valid");
    // a tile well inside the visible map: its rectangle is MapView's projection, its whole picture shows
    const KilnMapWorldBounds in{3000, 2600, 3256, 2856};
    TileQuad q;
    CHECK(tile_quad(v, in, &q), "a tile inside the visible map shows");
    CHECK(near(q.rect[0], ux_of(v, 3000)) && near(q.rect[1], uy_of(v, 2856)) &&
              near(q.rect[2], ux_of(v, 3256) - ux_of(v, 3000)) && near(q.rect[3], uy_of(v, 2600) - uy_of(v, 2856)),
          "projection = MapView's math: x east, the north edge (max_z) at the top");
    CHECK(q.u0 == 0 && q.v0 == 0 && q.u1 == 1 && q.v1 == 1, "uncropped: the whole picture");
    // the visible map in world metres: clip {100, 60, 1720, 960} back through the map rect
    const KilnMapWorldBounds w = visible_world(v);
    CHECK(near(w.min_x, (100 + 400) / 2560.0 * 10240) && near(w.max_x, (1820 + 400) / 2560.0 * 10240) &&
              near(w.max_z, 10240 - (60 + 1200) / 2560.0 * 10240) && near(w.min_z, 10240 - (1020 + 1200) / 2560.0 * 10240),
          "the visible world is the clip rectangle back in metres");
    CHECK(near(pixels_per_metre(v), 2560.0 / 10240 * 4 / 3), "pixels per metre = map units per metre x pixels per unit");
    ViewNumbers nopx = v;
    nopx.pixels_per_unit = 0;
    CHECK(pixels_per_metre(nopx) == 0, "pixels per metre 0 when pixels per unit is not known");

    // the west edge of the visible map cuts a tile: u0 > 0 at the clip's x
    const double wx = w.min_x;
    TileQuad e;
    CHECK(tile_quad(v, {wx - 100, 2600, wx + 156, 2856}, &e) && near(e.rect[0], 100) && near(e.u0, 100.0 / 256) &&
              e.u1 == 1 && e.v0 == 0 && e.v1 == 1,
          "west edge: cut at the clip, u0 = the hidden fraction");
    CHECK(tile_quad(v, {w.max_x - 156, 2600, w.max_x + 100, 2856}, &e) && near(e.rect[0] + e.rect[2], 1820) &&
              near(e.u1, 156.0 / 256) && e.u0 == 0,
          "east edge: cut at the clip, u1 = the shown fraction");
    CHECK(tile_quad(v, {3000, w.max_z - 156, 3256, w.max_z + 100}, &e) && near(e.rect[1], 60) && near(e.v0, 100.0 / 256) &&
              e.v1 == 1,
          "north edge: row 0 is the north edge, v0 = the hidden rows");
    CHECK(tile_quad(v, {3000, w.min_z - 100, 3256, w.min_z + 156}, &e) && near(e.rect[1] + e.rect[3], 1020) &&
              near(e.v1, 156.0 / 256) && e.v0 == 0,
          "south edge: v1 = the shown rows");
    CHECK(tile_quad(v, {wx - 100, w.max_z - 156, wx + 156, w.max_z + 100}, &e) && near(e.rect[0], 100) &&
              near(e.rect[1], 60) && near(e.u0, 100.0 / 256) && near(e.v0, 100.0 / 256) && e.u1 == 1 && e.v1 == 1,
          "north-west corner: both cut");
    CHECK(tile_quad(v, {w.max_x - 156, w.min_z - 100, w.max_x + 100, w.min_z + 156}, &e) &&
              near(e.rect[0] + e.rect[2], 1820) && near(e.rect[1] + e.rect[3], 1020) && near(e.u1, 156.0 / 256) &&
              near(e.v1, 156.0 / 256),
          "south-east corner: both cut");
    // a tile larger than the view: the rect is the visible map, the UVs the part that shows
    CHECK(tile_quad(v, {0, 0, 10240, 10240}, &e) && near(e.rect[0], 100) && near(e.rect[1], 60) && near(e.rect[2], 1720) &&
              near(e.rect[3], 960) && near(e.u0, w.min_x / 10240) && near(e.u1, w.max_x / 10240) &&
              near(e.v0, (10240 - w.max_z) / 10240) && near(e.v1, (10240 - w.min_z) / 10240),
          "a tile larger than the view: cut on all four sides");
    // fully outside, and touching only at an edge
    CHECK(!tile_quad(v, {0, 0, 256, 256}, &e), "a tile fully outside the visible map: nothing");
    CHECK(!tile_quad(v, {wx - 256, 2600, wx, 2856}, &e), "a tile ending at the visible map's edge: nothing");
    // the world's own rectangle cuts too: a clip wider than the world
    ViewNumbers wide = v;
    wide.map_x = 500, wide.map_y = 100, wide.map_w = 512, wide.map_h = 512, wide.clip_x = 0, wide.clip_y = 0;
    wide.clip_w = 1920, wide.clip_h = 1080;
    CHECK(tile_quad(wide, {-1000, 9240, 1000, 11240}, &e) && near(e.rect[0], 500) && near(e.rect[1], 100) &&
              near(e.u0, 0.5) && near(e.v0, 0.5),
          "the world's rectangle cuts a tile past the world's edge");
    // bounds and view checks
    CHECK(bounds_ok(&in), "finite, max > min: valid");
    KilnMapWorldBounds bad{1, 1, 1, 2};
    CHECK(!bounds_ok(&bad), "empty bounds refused");
    bad = {0, 0, NAN, 1};
    CHECK(!bounds_ok(&bad) && !bounds_ok(nullptr), "non-finite or null bounds refused");
    bad = {0, 0, INFINITY, 1};
    CHECK(!bounds_ok(&bad), "infinite bounds refused");
    ViewNumbers broken = v;
    broken.world_w = 0;
    CHECK(!view_ok(broken) && !tile_quad(broken, in, &e), "a view without a world size draws nothing");
    // the colour: white, alpha from transparency, brightness 1
    CHECK(alpha_of(0) == 255 && alpha_of(1) == 0 && alpha_of(0.5f) == 128 && alpha_of(0.25f) == 191, "alpha = round(255 x (1 - t))");
    const uint64_t c = colour_of(0.25f);
    CHECK((c & 0xffffffffu) == ((191u << 24) | 0xffffffu) && hi(c) == 1.0f, "colour: white with alpha, brightness 1.0");
    const uint64_t uv = uv_of(0.25f, 0.75f);
    CHECK(lo(uv) == 0.25f && hi(uv) == 0.75f, "uv packing: u low, v high");
}

// ---- the table ----
void create_and_validate() {
    reset();
    Want w;
    KilnHandle h = 0;
    auto d = desc("Roads");
    CHECK(g_layers->create(7, &d, &draw_cb, nullptr, &w, &h) == KILN_OK && h != 0, "create: a layer");
    KilnHandle h2 = 0;
    CHECK(g_layers->create(7, &d, &draw_cb, nullptr, &w, &h2) == KILN_OK && h2 != h, "a second layer: its own handle");
    CHECK(g_layers->create(0, &d, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "owner 0 refused");
    CHECK(g_layers->create(7, nullptr, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "desc null refused");
    CHECK(g_layers->create(7, &d, nullptr, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "draw null refused");
    CHECK(g_layers->create(7, &d, &draw_cb, nullptr, &w, nullptr) == KILN_ERR_INVALID_ARGUMENT, "out null refused");
    auto small = d;
    small.size = 36;
    CHECK(g_layers->create(7, &small, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "a desc below 40 bytes refused");
    auto empty = desc("");
    CHECK(g_layers->create(7, &empty, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "an empty name refused");
    empty.display_name = KilnStr{nullptr, 4};
    CHECK(g_layers->create(7, &empty, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "a null name refused");
    auto fog = desc("x", 2);
    CHECK(g_layers->create(7, &fog, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "an unknown fog value refused");
    for (float t : {-0.01f, 1.01f, NAN, INFINITY}) {
        auto tr = desc("x", 0, 0, t);
        CHECK(g_layers->create(7, &tr, &draw_cb, nullptr, &w, &h2) == KILN_ERR_INVALID_ARGUMENT, "transparency %g refused", t);
    }
    eng.dead_owners.insert(9);
    CHECK(g_layers->create(9, &d, &draw_cb, nullptr, &w, &h2) == KILN_ERR_REVOKED, "a retiring owner: revoked");
    // the name: copied, at most 127 bytes, cut at a character's start
    std::string longname(126, 'a');
    longname += "\xc3\xa9\xc3\xa9";  // two 2-byte characters past byte 126
    auto ln = desc(longname.c_str());
    KilnHandle h3 = 0;
    CHECK(g_layers->create(7, &ln, &draw_cb, nullptr, &w, &h3) == KILN_OK, "a long name is taken");
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    CHECK(g_layers->info(h3, &i) == KILN_OK && std::strlen(i.display_name) == 126 &&
              std::string(i.display_name) == std::string(126, 'a'),
          "a long name is kept to 127 bytes, cut before a character it would split");
    // a larger caller desc (a later version): the known 40 bytes are read
    struct {
        KilnMapLayerDesc d;
        uint64_t later;
    } big{desc("Later"), 0xffffffffffffffffull};
    big.d.size = sizeof big;
    CHECK(g_layers->create(7, &big.d, &draw_cb, nullptr, &w, &h2) == KILN_OK, "a larger desc is taken");

    // update / destroy answers
    auto up = desc("Roads 2", KILN_MAP_LAYER_ABOVE_FOG, 5, 0.5f, KILN_MAP_LAYER_HIDDEN);
    CHECK(g_layers->update(h, &up) == KILN_OK, "update");
    CHECK(g_layers->info(h, &i) == KILN_OK && i.fog == KILN_MAP_LAYER_ABOVE_FOG && i.sort_order == 5 &&
              i.transparency == 0.5f && i.flags == KILN_MAP_LAYER_HIDDEN && std::string(i.display_name) == "Roads 2",
          "info shows what update set");
    CHECK(g_layers->update(h, &empty) == KILN_ERR_INVALID_ARGUMENT, "update validates as create does");
    CHECK(g_layers->update(12345, &up) == KILN_ERR_NOT_FOUND, "update: an unknown layer");
    CHECK(g_layers->destroy(h) == KILN_OK, "destroy");
    CHECK(g_layers->destroy(h) == KILN_ERR_NOT_FOUND, "destroy twice: not found");
    CHECK(g_layers->update(h, &up) == KILN_ERR_NOT_FOUND && g_layers->info(h, &i) == KILN_ERR_NOT_FOUND,
          "a destroyed layer is unknown");
    // info's size guard and layer 0
    KilnMapLayerInfo s{};
    s.size = 343;
    CHECK(g_layers->info(0, &s) == KILN_ERR_INVALID_ARGUMENT && g_layers->info(0, nullptr) == KILN_ERR_INVALID_ARGUMENT,
          "info: a struct below 344 bytes refused");
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 1 && std::string(i.display_name) == "Map layers" &&
              i.reason[0] == 0,
          "layer 0: the service, available, named Map layers");
    struct {
        KilnMapLayerInfo i;
        uint8_t tail[16];
    } bi;
    std::memset(&bi, 0xab, sizeof bi);
    bi.i.size = sizeof bi;
    bool kept = g_layers->info(0, &bi.i) == KILN_OK;
    for (uint8_t b : bi.tail) kept = kept && b == 0xab;
    CHECK(kept && bi.i.size == sizeof(KilnMapLayerInfo), "info writes no byte past its 344 bytes");
}

void states() {
    reset();
    Want w;
    KilnHandle h = 0;
    auto d = desc("Roads");
    g_layers->set_state(State::waiting, "kiln.map waits for kiln.ui's UI tick");
    CHECK(g_layers->create(7, &d, &draw_cb, nullptr, &w, &h) == KILN_OK, "waiting: create works");
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 0 && std::string(i.reason).find("waits") != std::string::npos,
          "waiting: info says not yet, and why");
    g_layers->draw(pass());
    CHECK(w.calls == 0 && eng.calls.empty(), "waiting: no draw");
    g_layers->set_state(State::off, "map.layers did not resolve on this build");
    KilnHandle h2 = 0;
    CHECK(g_layers->create(7, &d, &draw_cb, nullptr, &w, &h2) == KILN_ERR_UNAVAILABLE, "off: create unavailable");
    uint32_t st = 0, why = 0;
    const uint8_t px[4] = {};
    CHECK(g_layers->supply(h, g_layers->generation(h), 1, 1, 1, px, sizeof px, 0, &st, &why) == KILN_ERR_UNAVAILABLE &&
              g_layers->update(h, &d) == KILN_ERR_UNAVAILABLE && g_layers->release_tile(h, 1) == KILN_ERR_UNAVAILABLE &&
              g_layers->clear(h) == KILN_ERR_UNAVAILABLE,
          "off: every other slot unavailable");
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 0 && std::string(i.reason).find("did not resolve") != std::string::npos,
          "off: info reports it");
    g_layers->set_state(State::on, "");
    {
        // off, a layer can still be ended (and its release runs)
        Want wo;
        KilnHandle ho = 0;
        auto dd = desc("Ends");
        g_layers->create(7, &dd, &draw_cb, nullptr, &wo, &ho);
        g_layers->set_state(State::off, "test");
        CHECK(g_layers->destroy(ho) == KILN_OK, "off: destroy still ends a layer");
        g_layers->set_state(State::on, "");
    }
    // no seam (kiln-ui without native images): info says why, supply defers
    eng.have_seam = false;
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 0 && std::string(i.reason).find("native image") != std::string::npos,
          "no native images: not available, and why");
    CHECK(g_layers->supply(h, g_layers->generation(h), 1, 1, 1, px, sizeof px, 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_NOT_READY,
          "no native images: supply deferred, not ready");
    eng.have_seam = true;
    seam.available = 0;
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 0 && std::string(i.reason).find("off (test)") != std::string::npos,
          "native images off: the seam's reason");
    seam.available = 1;
}

void supply_answers() {
    reset();
    Want w;
    KilnHandle h = 0;
    auto d = desc("Roads");
    g_layers->create(7, &d, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(256 * 256 * 4, 0x7f);
    uint32_t st = 9, why = 9;
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 256, nullptr, 0, 0, &st, &why) == KILN_ERR_INVALID_ARGUMENT, "pixels null refused");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, nullptr, &why) == KILN_ERR_INVALID_ARGUMENT &&
              g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, &st, nullptr) == KILN_ERR_INVALID_ARGUMENT,
          "status or why null refused");
    CHECK(g_layers->supply(999, g_layers->generation(999), 5, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_ERR_NOT_FOUND, "an unknown layer");
    CHECK(g_layers->supply(h, g_layers->generation(h), 0, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_BAD_KEY,
          "key 0: refused, bad key");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 0, 256, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_BAD_SIZE,
          "width 0: refused, bad size");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 0, px.data(), px.size(), 0, &st, &why) == KILN_OK && why == KILN_MAP_SUPPLY_WHY_BAD_SIZE,
          "height 0: refused, bad size");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 0x40000000u, 1, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_BAD_SIZE,
          "a row past 4 GiB: refused, bad size");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 1020, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_BAD_STRIDE,
          "a stride below width x 4: refused, bad stride");
    CHECK(seam.supplies == 0, "refusals never reach the seam");
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_ACCEPTED &&
              why == KILN_MAP_SUPPLY_WHY_NONE && seam.supplies == 1,
          "a good tile: the seam accepts it");
    CHECK(seam.pools.size() == 1 && seam.pools.begin()->second == 7, "the layer's pool, made at first need, owned by its owner");
    seam.supply_status = KILN_MAP_SUPPLY_DEFERRED;
    seam.supply_why = KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY;
    CHECK(g_layers->supply(h, g_layers->generation(h), 6, 256, 256, px.data(), px.size(), 1024, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY,
          "the seam's answer passes through (deferred, out of memory)");
    seam.supply_status = KILN_MAP_SUPPLY_REFUSED;
    seam.supply_why = KILN_MAP_SUPPLY_WHY_TOO_LARGE;
    CHECK(g_layers->supply(h, g_layers->generation(h), 6, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_TOO_LARGE,
          "too large is the seam's (the game's limit)");
    seam.supply_status = KILN_MAP_SUPPLY_ACCEPTED;
    seam.supply_why = 0;
    eng.dead_owners.insert(7);
    CHECK(g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_ERR_REVOKED, "a retiring owner: revoked");
    eng.dead_owners.clear();
    CHECK(g_layers->release_tile(h, 5) == KILN_OK && g_layers->release_tile(h, 77) == KILN_OK &&
              g_layers->release_tile(999, 5) == KILN_ERR_NOT_FOUND,
          "release: ok, also an unknown key; an unknown layer not found");
    CHECK(seam.tiles.empty(), "the seam forgot the key");
    g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, &st, &why);
    g_layers->supply(h, g_layers->generation(h), 6, 256, 256, px.data(), px.size(), 0, &st, &why);
    CHECK(g_layers->clear(h) == KILN_OK && seam.tiles.empty() && g_layers->clear(999) == KILN_ERR_NOT_FOUND,
          "clear: every key of the layer");
    // info with stats
    g_layers->supply(h, g_layers->generation(h), 5, 256, 256, px.data(), px.size(), 0, &st, &why);
    g_layers->supply(h, g_layers->generation(h), 6, 256, 256, px.data(), px.size(), 0, &st, &why);
    set_ready(h, 6);
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    CHECK(g_layers->info(h, &i) == KILN_OK && i.available == 1 && i.tiles == 2 && i.pending == 1 &&
              i.gpu_bytes == 256 * 256 * 4 && i.uploaded == 5 && i.evicted == 2 && std::string(i.display_name) == "Roads",
          "info: the layer's tiles from its pool");
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.tiles == 2 && i.pending == 1, "layer 0: totals over every layer");
}

void order_and_sublayers() {
    reset();
    Want a, b, c, dd, hidden;
    KilnHandle ha, hb, hc, hd, hh;
    auto da = desc("A", KILN_MAP_LAYER_BELOW_FOG, 10);
    auto db = desc("B", KILN_MAP_LAYER_ABOVE_FOG, 0);
    auto dc = desc("C", KILN_MAP_LAYER_BELOW_FOG, -5);
    auto dd2 = desc("D", KILN_MAP_LAYER_BELOW_FOG, 10);  // same sort order as A, younger
    auto dh = desc("H", KILN_MAP_LAYER_BELOW_FOG, 0, 0, KILN_MAP_LAYER_HIDDEN);
    g_layers->create(1, &da, &draw_cb, nullptr, &a, &ha);
    g_layers->create(1, &db, &draw_cb, nullptr, &b, &hb);
    g_layers->create(2, &dc, &draw_cb, nullptr, &c, &hc);
    g_layers->create(2, &dd2, &draw_cb, nullptr, &dd, &hd);
    g_layers->create(2, &dh, &draw_cb, nullptr, &hidden, &hh);
    g_layers->draw(pass());
    const std::vector<std::string> want = {"push 81",
                                           "call " + std::to_string(hc),
                                           "call " + std::to_string(ha),
                                           "call " + std::to_string(hd),
                                           "pop",
                                           "push 82",
                                           "call " + std::to_string(hb),
                                           "pop"};
    CHECK(eng.calls == want, "BelowFog in below_fog (0x81) by sort order then age, AboveFog in fog (0x82) after it");
    CHECK(hidden.calls == 0, "a hidden layer: no callback");
    CHECK(seam.idle.empty() || seam.idle.begin()->second == 1, "a hidden layer's pool is idle (a hint)");
    // the frame the callback saw
    CHECK(a.copy.size == sizeof(KilnMapLayerFrame) && a.copy.layer == ha && a.copy.view == &g_view && a.copy.frame == 41 &&
              a.copy.screen == KILN_MAP_SCREEN_STANDALONE && near(a.copy.pixels_per_metre, 2560.0 / 10240 * 4 / 3) &&
              near(a.copy.visible.min_x, visible_world(numbers()).min_x),
          "the frame: size, layer, view, frame, screen, visible world, pixels per metre");
    // update takes effect next frame: swap the sort order, show the hidden one
    auto up = desc("A", KILN_MAP_LAYER_BELOW_FOG, -10);
    g_layers->update(ha, &up);
    auto show = desc("H", KILN_MAP_LAYER_ABOVE_FOG, -1);
    g_layers->update(hh, &show);
    eng.calls.clear();
    g_layers->draw(pass());
    const std::vector<std::string> want2 = {"push 81",
                                            "call " + std::to_string(ha),
                                            "call " + std::to_string(hc),
                                            "call " + std::to_string(hd),
                                            "pop",
                                            "push 82",
                                            "call " + std::to_string(hh),
                                            "call " + std::to_string(hb),
                                            "pop"};
    CHECK(eng.calls == want2, "an update's order, fog and visibility from the next pass");
    // two drawing calls in one frame: callbacks in both
    const int before = a.calls;
    g_layers->draw(pass());
    g_layers->draw(pass());
    CHECK(a.calls == before + 2, "several drawing calls per frame: a callback in each");
    // no layer of a placement: no push for it
    reset();
    Want only;
    KilnHandle ho;
    auto dO = desc("O", KILN_MAP_LAYER_ABOVE_FOG);
    g_layers->create(1, &dO, &draw_cb, nullptr, &only, &ho);
    g_layers->draw(pass());
    CHECK((eng.calls == std::vector<std::string>{"push 82", "call " + std::to_string(ho), "pop"}),
          "an empty placement opens no sub-layer");
    // no visible layer at all: nothing
    auto hid = desc("O", KILN_MAP_LAYER_ABOVE_FOG, 0, 0, KILN_MAP_LAYER_HIDDEN);
    g_layers->update(ho, &hid);
    eng.calls.clear();
    g_layers->draw(pass());
    CHECK(eng.calls.empty() && !g_layers->any_visible(), "only hidden layers: nothing at all");
}

void draw_tiles() {
    reset();
    Want w;
    KilnHandle h;
    auto d = desc("Roads", KILN_MAP_LAYER_BELOW_FOG, 0, 0.25f);
    g_layers->create(7, &d, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(256 * 256 * 4, 1);
    uint32_t st, why;
    g_layers->supply(h, g_layers->generation(h), 11, 256, 256, px.data(), px.size(), 0, &st, &why);
    g_layers->supply(h, g_layers->generation(h), 12, 256, 256, px.data(), px.size(), 0, &st, &why);
    g_layers->supply(h, g_layers->generation(h), 13, 256, 256, px.data(), px.size(), 0, &st, &why);
    set_ready(h, 11);
    set_ready(h, 13);
    const KilnMapWorldBounds wv = visible_world(numbers());
    w.tiles = {{11, {3000, 2600, 3256, 2856}},                       // ready, inside: drawn
               {12, {3256, 2600, 3512, 2856}},                       // pending
               {14, {3512, 2600, 3768, 2856}},                       // never supplied: missing
               {13, {0, 0, 256, 256}},                               // ready but outside: DRAWN, nothing shows
               {11, {wv.min_x - 128, 2600, wv.min_x + 128, 2856}}};  // the same key again, cut at the west edge
    g_layers->draw(pass());
    CHECK(w.rcs.size() == 5 && std::all_of(w.rcs.begin(), w.rcs.end(), [](KilnResult r) { return r == KILN_OK; }),
          "draw_tile inside the callback: OK");
    CHECK((w.answers == std::vector<uint32_t>{KILN_MAP_TILE_DRAWN, KILN_MAP_TILE_PENDING, KILN_MAP_TILE_MISSING,
                                               KILN_MAP_TILE_DRAWN, KILN_MAP_TILE_DRAWN}),
          "drawn, pending, missing, drawn (outside: nothing shows), drawn");
    CHECK(seam.resolves == 5, "every tile is resolved, also one outside the visible map (its use is stamped)");
    CHECK(eng.drawn.size() == 2, "only the two visible ready tiles reach the game's draw");
    if (eng.drawn.size() == 2) {
        const auto& a = eng.drawn[0];
        const ViewNumbers v = numbers();
        CHECK(a.widget == &g_view && a.id == 0x7000 + 11 && near(a.rect[0], ux_of(v, 3000)) &&
                  near(a.rect[1], uy_of(v, 2856)) && lo(a.uv0) == 0 && hi(a.uv0) == 0 && lo(a.uv1) == 1 && hi(a.uv1) == 1,
              "the game's draw: the scope, the seam's UI id, the projected rect, the whole picture");
        CHECK((a.colour & 0xffffffffu) == ((191u << 24) | 0xffffffu) && hi(a.colour) == 1.0f,
              "the layer's transparency in the colour's alpha");
        const auto& b = eng.drawn[1];
        CHECK(near(b.rect[0], 100) && near(lo(b.uv0), 0.5) && near(lo(b.uv1), 1) && near(hi(b.uv0), 0),
              "the cut tile: from the clip's edge, its east half");
    }
    CHECK(seam.last_widget == &g_view, "resolve gets the scope (the widget)");
    // a fully transparent layer resolves but draws nothing
    auto clear = desc("Roads", KILN_MAP_LAYER_BELOW_FOG, 0, 1.0f);
    g_layers->update(h, &clear);
    eng.drawn.clear();
    w.rcs.clear();
    w.answers.clear();
    w.tiles.resize(1);
    g_layers->draw(pass());
    CHECK(w.answers.size() == 1 && w.answers[0] == KILN_MAP_TILE_DRAWN && eng.drawn.empty(),
          "transparency 1: drawn (ready), nothing sent to the game");
}

// DrawPass::stats (kiln.map's draw-pass trace): what one pass did, counted only when the host asks.
void pass_stats() {
    reset();
    DrawStats st;
    DrawPass p = pass();
    p.stats = &st;
    g_layers->set_state(State::waiting, "");
    g_layers->draw(p);
    CHECK(st.stop == DrawStats::state_not_on && st.eligible == 0, "stats: a pass of a service that is not on says so");
    g_layers->set_state(State::on, "");
    st = DrawStats{};
    p.numbers.clip_w = 0;  // the "invalid bounds" a mod sees: no visible rectangle
    g_layers->draw(p);
    CHECK(st.stop == DrawStats::bad_numbers, "stats: numbers with no clip size say so");
    p = pass();
    p.stats = &st;
    st = DrawStats{};
    g_layers->draw(p);
    CHECK(st.stop == DrawStats::no_layers, "stats: no layer to draw says so");
    Want w;
    KilnHandle h;
    auto d = desc("Roads");
    g_layers->create(7, &d, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(256 * 256 * 4, 1);
    uint32_t sup, why;
    g_layers->supply(h, g_layers->generation(h), 11, 256, 256, px.data(), px.size(), 0, &sup, &why);
    g_layers->supply(h, g_layers->generation(h), 12, 256, 256, px.data(), px.size(), 0, &sup, &why);
    set_ready(h, 11);
    w.tiles = {{11, {3000, 2600, 3256, 2856}}, {12, {3256, 2600, 3512, 2856}}, {14, {3512, 2600, 3768, 2856}}};
    st = DrawStats{};
    g_layers->draw(p);
    CHECK(st.stop == DrawStats::none && st.eligible == 1 && st.called == 1 && st.faulted == 0 && st.drawn == 1 &&
              st.pending == 1 && st.missing == 1,
          "stats: one layer, one callback, tiles drawn 1, pending 1, missing 1 (%u %u %u %u %u)", st.eligible, st.called,
          st.drawn, st.pending, st.missing);
    CHECK(st.visible.max_x > st.visible.min_x && near(st.pixels_per_metre, numbers().map_w / numbers().world_w * 4.0 / 3.0),
          "stats: the visible world and pixels per metre the callback got");
    // without stats nothing is counted and nothing breaks
    w.calls = 0;
    p.stats = nullptr;
    g_layers->draw(p);
    CHECK(w.calls == 1, "stats off: the pass runs as before");
    eng.fault_layers.insert(h);
    p.stats = &st;
    st = DrawStats{};
    g_layers->draw(p);
    CHECK(st.called == 1 && st.faulted == 1, "stats: a callback that faults is counted");
}

void frame_rules() {
    reset();
    Want w;
    KilnHandle h;
    auto d = desc("Roads");
    g_layers->create(7, &d, &draw_cb, nullptr, &w, &h);
    g_layers->draw(pass());
    KilnMapWorldBounds b{1, 1, 2, 2};
    uint32_t t = 0;
    CHECK(g_layers->draw_tile(&w.copy, 5, &b, &t) == KILN_ERR_INVALID_ARGUMENT, "draw_tile outside the callback: refused");
    CHECK(g_layers->draw_tile(w.seen, 5, &b, &t) == KILN_ERR_INVALID_ARGUMENT, "the callback's own frame, after it: refused");
    // inside: argument checks, and another thread
    eng.inside = [&](const KilnMapLayerFrame* f) {
        uint32_t tt = 0;
        KilnMapWorldBounds ok{1, 1, 2, 2}, empty{1, 1, 1, 2}, nan{0, 0, NAN, 1};
        CHECK(g_layers->draw_tile(f, 0, &ok, &tt) == KILN_ERR_INVALID_ARGUMENT, "key 0 refused");
        CHECK(g_layers->draw_tile(f, 5, &empty, &tt) == KILN_ERR_INVALID_ARGUMENT, "empty bounds refused");
        CHECK(g_layers->draw_tile(f, 5, &nan, &tt) == KILN_ERR_INVALID_ARGUMENT, "non-finite bounds refused");
        CHECK(g_layers->draw_tile(nullptr, 5, &ok, &tt) == KILN_ERR_INVALID_ARGUMENT &&
                  g_layers->draw_tile(f, 5, nullptr, &tt) == KILN_ERR_INVALID_ARGUMENT &&
                  g_layers->draw_tile(f, 5, &ok, nullptr) == KILN_ERR_INVALID_ARGUMENT,
              "null frame, bounds or tile refused");
        KilnMapLayerFrame copy = *f;
        CHECK(g_layers->draw_tile(&copy, 5, &ok, &tt) == KILN_ERR_INVALID_ARGUMENT, "a copy of the frame is not the frame");
        KilnResult other = KILN_OK;
        std::thread([&] {
            eng.on_main = false;
            uint32_t t2 = 0;
            other = g_layers->draw_tile(f, 5, &ok, &t2);
            eng.on_main = true;
        }).join();
        CHECK(other == KILN_ERR_WRONG_THREAD, "another thread: wrong thread");
        CHECK(g_layers->draw_tile(f, 5, &ok, &tt) == KILN_OK && tt == KILN_MAP_TILE_MISSING, "a good call: missing");
    };
    g_layers->draw(pass());
}

KilnHandle g_self = 0;
void KILN_CALL destroy_self_cb(const KilnMapLayerFrame* f, void* user) {
    auto* w = static_cast<Want*>(user);
    ++w->calls;
    CHECK(g_layers->destroy(g_self) == KILN_OK, "destroy from inside its own callback: OK");
    KilnMapWorldBounds b{3000, 2600, 3256, 2856};
    uint32_t t = 0;
    w->rcs.push_back(g_layers->draw_tile(f, 11, &b, &t));
    w->answers.push_back(t);
}
void KILN_CALL retire_other_cb(const KilnMapLayerFrame*, void* user) {
    auto* w = static_cast<Want*>(user);
    ++w->calls;
    eng.dead_owners.insert(2);
    g_layers->owner_retired(2);  // mid-frame, on the main thread
}

void destroy_and_retire() {
    reset();
    Want self, other, later;
    auto d = desc("Self", KILN_MAP_LAYER_BELOW_FOG, 0);
    g_layers->create(1, &d, &destroy_self_cb, nullptr, &self, &g_self);
    std::vector<uint8_t> px(256 * 256 * 4, 1);
    uint32_t st, why;
    g_layers->supply(g_self, g_layers->generation(g_self), 11, 256, 256, px.data(), px.size(), 0, &st, &why);
    set_ready(g_self, 11);
    auto d2 = desc("Later", KILN_MAP_LAYER_BELOW_FOG, 1);
    KilnHandle hl;
    g_layers->create(1, &d2, &draw_cb, nullptr, &later, &hl);
    g_layers->draw(pass());
    CHECK(self.calls == 1 && self.rcs.size() == 1 && self.rcs[0] == KILN_OK && self.answers[0] == KILN_MAP_TILE_MISSING,
          "the destroyed layer's current call finishes; its draw_tile answers missing, nothing drawn");
    CHECK(eng.drawn.empty() && later.calls == 1, "the next layer still draws");
    g_layers->draw(pass());
    CHECK(self.calls == 1, "no callback starts after destroy returned");
    CHECK(seam.destroyed.size() == 1, "its pool was destroyed");

    // owner retirement mid-frame: a later layer of the retired owner is not called
    reset();
    Want first, victim, survivor;
    KilnHandle h1, h2, h3;
    auto a = desc("First", KILN_MAP_LAYER_BELOW_FOG, 0);
    auto b = desc("Victim", KILN_MAP_LAYER_BELOW_FOG, 1);
    auto c = desc("Survivor", KILN_MAP_LAYER_ABOVE_FOG, 0);
    g_layers->create(1, &a, &retire_other_cb, nullptr, &first, &h1);
    g_layers->create(2, &b, &draw_cb, nullptr, &victim, &h2);
    g_layers->create(1, &c, &draw_cb, nullptr, &survivor, &h3);
    g_layers->supply(h2, g_layers->generation(h2), 5, 256, 256, px.data(), px.size(), 0, &st, &why);
    const size_t calls_before = eng.calls.size();
    (void)calls_before;
    g_layers->draw(pass());
    CHECK(first.calls == 1 && victim.calls == 0 && survivor.calls == 1, "owner retired mid-frame: its later layer is skipped");
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    CHECK(g_layers->info(h2, &i) == KILN_ERR_NOT_FOUND && g_layers->destroy(h2) == KILN_ERR_NOT_FOUND &&
              g_layers->supply(h2, g_layers->generation(h2), 5, 256, 256, px.data(), px.size(), 0, &st, &why) == KILN_ERR_NOT_FOUND,
          "a retired owner's old handle answers not found");
    CHECK(seam.destroyed.size() == 1, "its pool was destroyed");
    // retirement from another thread does no game call
    reset();
    Want x;
    KilnHandle hx;
    auto dx = desc("X");
    g_layers->create(3, &dx, &draw_cb, nullptr, &x, &hx);
    g_layers->supply(hx, g_layers->generation(hx), 5, 256, 256, px.data(), px.size(), 0, &st, &why);
    std::thread([&] {
        eng.dead_owners.insert(3);
        g_layers->owner_retired(3);
    }).join();
    CHECK(eng.calls.empty() && seam.destroyed.size() == 1 && g_layers->count() == 0,
          "owner retired off the main thread: marked and dropped, its pool destroyed, no game call");
    g_layers->draw(pass());
    CHECK(x.calls == 0, "and never drawn again");
    // a layer whose owner died but was not retired yet: never called
    reset();
    Want z;
    KilnHandle hz;
    g_layers->create(4, &dx, &draw_cb, nullptr, &z, &hz);
    eng.dead_owners.insert(4);
    g_layers->draw(pass());
    CHECK(z.calls == 0, "a callback runs only with its owner alive");
}

void faults() {
    reset();
    Want bad, good;
    KilnHandle hb, hg;
    auto a = desc("Bad", KILN_MAP_LAYER_BELOW_FOG, 0);
    auto b = desc("Good", KILN_MAP_LAYER_BELOW_FOG, 1);
    g_layers->create(1, &a, &draw_cb, nullptr, &bad, &hb);
    g_layers->create(1, &b, &draw_cb, nullptr, &good, &hg);
    eng.fault_layers.insert(hb);
    g_layers->draw(pass());
    CHECK(good.calls == 1, "a faulting callback: the next layer still draws");
    CHECK(!eng.logs.empty() && eng.logs.back().find("Bad") != std::string::npos, "kiln.log names the layer that faulted");
    eng.calls.clear();
    g_layers->draw(pass());
    CHECK(std::count(eng.calls.begin(), eng.calls.end(), "call " + std::to_string(hb)) == 0 && good.calls == 2,
          "a layer that faulted is off for the session");
    KilnMapLayerInfo i{};
    i.size = sizeof i;
    CHECK(g_layers->info(hb, &i) == KILN_OK && i.available == 0 && std::string(i.reason).find("fault") != std::string::npos,
          "its info says why");
    CHECK(eng.offs.empty(), "a callback's fault does not turn the service off");
    // a game call that faults: off for the session
    reset();
    Want w;
    KilnHandle h;
    g_layers->create(1, &a, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(256 * 256 * 4, 1);
    uint32_t st, why;
    g_layers->supply(h, g_layers->generation(h), 11, 256, 256, px.data(), px.size(), 0, &st, &why);
    set_ready(h, 11);
    w.tiles = {{11, {3000, 2600, 3256, 2856}}, {11, {3256, 2600, 3512, 2856}}};
    eng.fault_draw = true;
    g_layers->draw(pass());
    CHECK(eng.offs.size() == 1 && w.rcs.size() == 2 && w.rcs[0] == KILN_ERR_UNAVAILABLE && w.rcs[1] == KILN_ERR_UNAVAILABLE,
          "the game's draw faulted: off once, draw_tile unavailable from then on");
    CHECK(!eng.calls.empty() && eng.calls.back() == "pop", "the sub-layer is still closed");
    eng.fault_draw = false;
    eng.calls.clear();
    g_layers->draw(pass());
    CHECK(eng.calls.empty(), "off: no draw pass any more");
    KilnHandle h2;
    CHECK(g_layers->create(1, &a, &draw_cb, nullptr, &w, &h2) == KILN_ERR_UNAVAILABLE, "off: create unavailable");
    i = {};
    i.size = sizeof i;
    CHECK(g_layers->info(0, &i) == KILN_OK && i.available == 0 && i.reason[0] != 0, "off: info says why");
    reset();
    Want fresh;
    g_layers->create(1, &a, &draw_cb, nullptr, &fresh, &h);
    eng.fault_push = true;
    g_layers->draw(pass());
    CHECK(eng.offs.size() == 1 && fresh.calls == 0 && std::count(eng.calls.begin(), eng.calls.end(), "pop") == 0,
          "the sub-layer push faulted: off, no callback, no pop");
}

// ---- decisions of bisdat's review (coordinator, 12-06) ----
int g_released_count = 0;
void* g_released_user = nullptr;
void KILN_CALL release_cb(void* user) {
    ++g_released_count;
    g_released_user = user;
}
KilnHandle g_end_me = 0;
void KILN_CALL destroy_then_check_cb(const KilnMapLayerFrame*, void* user) {
    auto* w = static_cast<Want*>(user);
    ++w->calls;
    CHECK(g_layers->destroy(g_end_me) == KILN_OK, "destroy from inside the callback: OK at once");
    CHECK(g_released_count == 0 && seam.destroyed.empty(), "...but its release and pool wait until the callback returned");
    CHECK(g_layers->destroy(g_end_me) == KILN_ERR_NOT_FOUND, "the handle is gone at once");
}

void teardown() {
    // destroyed outside any callback: release at once, on the destroying thread, exactly once
    reset();
    g_released_count = 0;
    Want w;
    KilnHandle h;
    auto d = desc("Rel");
    g_layers->create(1, &d, &draw_cb, &release_cb, &w, &h);
    std::thread([&] { eng.on_main = false; CHECK(g_layers->destroy(h) == KILN_OK, "destroy from a worker"); eng.on_main = true; }).join();
    CHECK(g_released_count == 1 && g_released_user == &w && eng.released.size() == 1 && !eng.released[0].second,
          "no callback running: release once, on the destroying thread");
    g_layers->draw(pass());
    CHECK(g_released_count == 1 && w.calls == 0, "never drawn again, never released again");
    // destroyed from inside its own callback: deferred until it returned
    reset();
    g_released_count = 0;
    Want self;
    g_layers->create(1, &d, &destroy_then_check_cb, &release_cb, &self, &g_end_me);
    std::vector<uint8_t> px(16 * 16 * 4, 1);
    uint32_t st, why;
    g_layers->supply(g_end_me, g_layers->generation(g_end_me), 3, 16, 16, px.data(), px.size(), 0, &st, &why);
    g_layers->draw(pass());
    CHECK(self.calls == 1 && g_released_count == 1 && g_released_user == &self && seam.destroyed.size() == 1,
          "after the callback returned: its pool destroyed and its release run, once");
    g_layers->draw(pass());
    CHECK(self.calls == 1 && g_released_count == 1, "no second call, no second release");
    // destroyed from another thread while its callback runs: the main thread finishes it after the call
    reset();
    g_released_count = 0;
    Want other;
    KilnHandle ho;
    g_layers->create(1, &d, &draw_cb, &release_cb, &other, &ho);
    eng.inside = [&](const KilnMapLayerFrame*) {
        std::thread([&] {
            eng.on_main = false;
            CHECK(g_layers->destroy(ho) == KILN_OK, "destroy from a worker while the callback runs: never waits");
            eng.on_main = true;
        }).join();
        CHECK(g_released_count == 0, "the running callback is not released under it");
    };
    g_layers->draw(pass());
    eng.inside = nullptr;
    CHECK(g_released_count == 1 && eng.released.size() == 1 && eng.released[0].second,
          "released once, on the main thread, right after the callback returned");
    // owner retirement: the same end
    reset();
    g_released_count = 0;
    Want r1, r2;
    KilnHandle a, b;
    g_layers->create(5, &d, &draw_cb, &release_cb, &r1, &a);
    g_layers->create(5, &d, &draw_cb, nullptr, &r2, &b);
    g_layers->owner_retired(5);
    CHECK(g_released_count == 1 && g_layers->count() == 0, "owner retired: each layer ended, a release where one was given");
    // a release that faults is logged, nothing else breaks
    reset();
    Want rf;
    KilnHandle hf;
    g_layers->create(1, &d, &draw_cb, &release_cb, &rf, &hf);
    struct Faulting : Engine {} *unused = nullptr;
    (void)unused;
}

void generations() {
    reset();
    Want w;
    KilnHandle h, h2;
    auto d = desc("Gen");
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h);
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h2);
    g_layers->draw(pass());
    CHECK(w.copy.size == 80 && w.copy.generation == 1 && g_layers->generation(h) == 1, "the frame carries generation 1");
    std::vector<uint8_t> px(16 * 16 * 4, 1);
    uint32_t st = 0, why = 0;
    CHECK(g_layers->supply(h, 1, 7, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_ACCEPTED,
          "the frame's generation: accepted");
    CHECK(g_layers->clear(h) == KILN_OK && g_layers->generation(h) == 2 && g_layers->generation(h2) == 1,
          "layer_clear starts that layer's next generation only");
    const int before = seam.supplies;
    CHECK(g_layers->supply(h, 1, 7, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_REFUSED && why == KILN_MAP_SUPPLY_WHY_STALE && seam.supplies == before,
          "an older generation: refused, stale, before the seam (nothing copied)");
    CHECK(g_layers->supply(h, 3, 7, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK && why == KILN_MAP_SUPPLY_WHY_STALE,
          "a future generation: stale too");
    CHECK(g_layers->release_tile(h, 7) == KILN_OK && g_layers->generation(h) == 2, "release_tile keeps the generation");
    g_layers->next_generation("a world change");
    CHECK(g_layers->generation(h) == 3 && g_layers->generation(h2) == 2, "a world change: every layer's next generation");
    w.copy = {};
    g_layers->draw(pass());
    CHECK(w.copy.generation == 2 || w.copy.generation == 3, "the next frame carries the new generation");
    // a clear while the seam copies: the older generation's tile is taken back out
    seam.during_supply = [&] { g_layers->clear(h); };
    CHECK(g_layers->supply(h, 3, 9, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_STALE,
          "a clear during the copy: refused, stale");
    bool held = false;
    for (const auto& [k, v] : seam.tiles) held = held || k.second == 9;
    CHECK(!held, "...and nothing of it stays held");
}

void supply_bytes() {
    reset();
    Want w;
    KilnHandle h;
    auto d = desc("Bytes");
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(256 * 256 * 4, 1);
    uint32_t st = 0, why = 0;
    const uint64_t g = g_layers->generation(h);
    CHECK(g_layers->supply(h, g, 5, 256, 256, px.data(), px.size() - 1, 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_REFUSED && why == KILN_MAP_SUPPLY_WHY_SHORT_BUFFER && seam.supplies == 0,
          "one byte short (packed rows): refused before any read");
    // stride 1100: (255 * 1100) + 1024 bytes needed
    std::vector<uint8_t> wide(255 * 1100 + 1024, 1);
    CHECK(g_layers->supply(h, g, 6, 256, 256, wide.data(), wide.size(), 1100, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "a stride: (height - 1) x stride + width x 4 bytes are enough (the last row unpadded)");
    CHECK(g_layers->supply(h, g, 7, 256, 256, wide.data(), wide.size() - 1, 1100, &st, &why) == KILN_OK &&
              why == KILN_MAP_SUPPLY_WHY_SHORT_BUFFER,
          "a stride: one byte fewer is short");
    CHECK(g_layers->supply(h, g, 8, 0xffffffffu / 4, 0xffffffffu, px.data(), UINT64_MAX, 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "the largest sizes do not overflow (64-bit, checked): passed to the seam, which judges too large");
    CHECK(g_layers->supply(h, g, 9, 1, 0xffffffffu, px.data(), UINT64_MAX, 0xffffffffu, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_ACCEPTED,
          "stride and height at their maximum: no overflow");
    CHECK(g_layers->supply(h, g, 10, 1, 0xffffffffu, px.data(), 0xffffffffull * 0xfffffffeull, 0xffffffffu, &st, &why) ==
                  KILN_OK &&
              why == KILN_MAP_SUPPLY_WHY_SHORT_BUFFER,
          "...and their need is counted exactly");
}

// The native images' epoch (kiln_native_image.h "Epoch", coordinator decision 1): read once a frame before any callback
// (and with every tile's resolve); a move starts every layer's next generation and clears every pool.
size_t tiles_of(KilnHandle layer_pool) {
    std::lock_guard l(seam.mu);
    size_t n = 0;
    for (const auto& [k, st] : seam.tiles) n += k.first == layer_pool;
    return n;
}
KilnHandle only_pool() {
    std::lock_guard l(seam.mu);
    return seam.pools.size() == 1 ? seam.pools.begin()->first : 0;
}

void epochs() {
    reset();
    Want w, w2;
    KilnHandle h, h2;
    auto d = desc("Epoch");
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h);
    g_layers->create(1, &d, &draw_cb, nullptr, &w2, &h2);
    std::vector<uint8_t> px(16 * 16 * 4, 1);
    uint32_t st = 0, why = 0;
    seam.epoch = 7;
    g_layers->draw(pass());
    CHECK(seam.epoch_reads == 0, "no pool yet: nothing to read the epoch from (no layer holds an image)");
    CHECK(g_layers->supply(h, 1, 7, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK && st == KILN_MAP_SUPPLY_ACCEPTED,
          "a tile supplied (the layer's pool made)");
    const KilnHandle pool = only_pool();
    g_layers->draw(pass());
    CHECK(seam.epoch_reads == 1 && seam.last_widget == &g_view, "one epoch read a frame, with the frame's widget");
    CHECK(g_layers->generation(h) == 1 && g_layers->generation(h2) == 1 && w.copy.generation == 1,
          "the first read is the baseline: generation 1 stays");
    g_layers->draw(pass());
    CHECK(seam.epoch_reads == 2 && g_layers->generation(h) == 1 && tiles_of(pool) == 1,
          "the same epoch: no new generation, nothing cleared");
    // a renderer change (or a world change, the UI registry's end, the images off): the seam moved its epoch; a tile
    // supplied for the old generation landed after the seam dropped its images
    seam.epoch = 8;
    const int clears = seam.clears;
    w.copy = {};
    w2.copy = {};
    g_layers->draw(pass());
    CHECK(g_layers->generation(h) == 2 && g_layers->generation(h2) == 2,
          "a moved epoch: every layer's next generation");
    CHECK(w.copy.generation == 2 && w2.copy.generation == 2, "...before this frame's callbacks (they carry the new one)");
    CHECK(seam.clears == clears + 1 && tiles_of(pool) == 0, "...and every layer's pool cleared (an old tile never shows)");
    CHECK(g_layers->supply(h, 1, 7, 16, 16, px.data(), px.size(), 0, &st, &why) == KILN_OK &&
              st == KILN_MAP_SUPPLY_REFUSED && why == KILN_MAP_SUPPLY_WHY_STALE,
          "a supply painted for the generation before it: refused, stale");
    // the epoch moving inside a frame: seen at the next tile's resolve
    w.tiles = {{7, KilnMapWorldBounds{3000, 2600, 3256, 2856}}};
    seam.during_supply = nullptr;
    g_layers->draw(pass());
    CHECK(g_layers->generation(h) == 2, "the epoch unchanged: a tile's resolve starts nothing");
    struct Mover {
        static void KILN_CALL cb(const KilnMapLayerFrame* f, void* user) {
            seam.epoch = 9;  // as if the seam moved it while this callback ran
            draw_cb(f, user);
        }
    };
    KilnHandle hm;
    Want wm;
    wm.tiles = {{3, KilnMapWorldBounds{3000, 2600, 3256, 2856}}};
    auto dm = desc("Mover", KILN_MAP_LAYER_ABOVE_FOG);
    g_layers->create(1, &dm, &Mover::cb, nullptr, &wm, &hm);
    g_layers->supply(hm, g_layers->generation(hm), 3, 16, 16, px.data(), px.size(), 0, &st, &why);
    g_layers->draw(pass());
    CHECK(g_layers->generation(h) == 3 && g_layers->generation(hm) == 2,
          "a move a tile's resolve sees: every layer's next generation at once");
    g_layers->draw(pass());
    CHECK(g_layers->generation(h) == 3, "...once (the next frame reads the same epoch)");
    // a world change Kiln sees itself (the map's session) clears the pools too
    g_layers->supply(h, 3, 11, 16, 16, px.data(), px.size(), 0, &st, &why);
    const int c2 = seam.clears;
    g_layers->next_generation("a world change");
    CHECK(g_layers->generation(h) == 4 && seam.clears >= c2 + 2 && tiles_of(pool) == 0,
          "a world change: every layer's next generation and every pool cleared");
    // the seam gone: no epoch read, nothing breaks
    eng.have_seam = false;
    const int reads = seam.epoch_reads;
    g_layers->draw(pass());
    CHECK(seam.epoch_reads == reads && g_layers->generation(h) == 4, "no seam: no epoch read, the generation stays");
}

// The seam's supply answers are kiln.map's public numbers (kiln_native_image.h): passed through, and an unknown one is
// not ready rather than a number no caller knows (coordinator decision 4: over the pending budget the seam answers
// DEFERRED with BUSY).
void seam_answers() {
    reset();
    Want w;
    KilnHandle h;
    auto d = desc("Answers");
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h);
    std::vector<uint8_t> px(16 * 16 * 4, 1);
    uint32_t st = 0, why = 0;
    uint64_t key = 20;
    auto answer = [&](uint32_t s_st, uint32_t s_why) {
        seam.supply_status = s_st;
        seam.supply_why = s_why;
        st = why = 0xdead;
        return g_layers->supply(h, g_layers->generation(h), ++key, 16, 16, px.data(), px.size(), 0, &st, &why);
    };
    CHECK(answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY) == KILN_OK &&
              st == KILN_MAP_SUPPLY_DEFERRED && why == KILN_MAP_SUPPLY_WHY_OUT_OF_MEMORY,
          "deferred, out of memory (the game's memory, Kiln's, or the pending budget of a seam that says no more)");
    CHECK(answer(KILN_MAP_SUPPLY_DEFERRED, KILN_MAP_SUPPLY_WHY_BUSY) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_BUSY,
          "deferred, busy (a seam that tells the pending budget apart)");
    CHECK(answer(KILN_MAP_SUPPLY_REFUSED, KILN_MAP_SUPPLY_WHY_TOO_LARGE) == KILN_OK && st == KILN_MAP_SUPPLY_REFUSED &&
              why == KILN_MAP_SUPPLY_WHY_TOO_LARGE,
          "refused, too large: passed through");
    CHECK(answer(9, KILN_MAP_SUPPLY_WHY_NONE) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_NOT_READY,
          "a status kiln.map does not know: deferred, not ready");
    CHECK(answer(KILN_MAP_SUPPLY_DEFERRED, 77) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_NOT_READY,
          "a reason kiln.map does not know: deferred, not ready");
    CHECK(answer(KILN_MAP_SUPPLY_REFUSED, 77) == KILN_OK && st == KILN_MAP_SUPPLY_DEFERRED &&
              why == KILN_MAP_SUPPLY_WHY_NOT_READY,
          "...also on a refusal (never a refusal the caller cannot read)");
}

// Every slot from several threads while the main thread draws (TSan's run finds the races).
void threads() {
    reset();
    std::atomic<bool> stop{false};
    std::atomic<int> created{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i)
        ts.emplace_back([&, i] {
            std::vector<uint8_t> px(16 * 16 * 4, 1);
            Want w;
            while (!stop) {
                KilnHandle h = 0;
                auto d = desc("T", i & 1, i);
                if (g_layers->create(10 + i, &d, &draw_cb, nullptr, &w, &h) != KILN_OK) continue;
                ++created;
                uint32_t st, why;
                g_layers->supply(h, g_layers->generation(h), 3, 16, 16, px.data(), px.size(), 0, &st, &why);
                g_layers->update(h, &d);
                KilnMapLayerInfo inf{};
                inf.size = sizeof inf;
                g_layers->info(h, &inf);
                g_layers->release_tile(h, 3);
                if (i == 3) g_layers->owner_retired(13);
                else g_layers->destroy(h);
            }
        });
    // 300 passes, and on until a worker created a layer: on a loaded host (nice 19, sanitizers) the threads can start
    // after 300 passes are done; bounded, so a create that never succeeds still ends in the check below
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (int f = 0; f < 300 || (created.load() == 0 && std::chrono::steady_clock::now() < until); ++f)
        g_layers->draw(pass());
    stop = true;
    for (auto& t : ts) t.join();
    CHECK(created > 0, "create, supply, update, info, release, destroy and retire from 4 threads while drawing");
}

// A fault report must read the layer's name under the same lock as updates.
void review_fault_name() {
    reset();
    Want w;
    KilnHandle h = 0;
    auto d = desc("Fault name");
    g_layers->create(1, &d, &draw_cb, nullptr, &w, &h);
    eng.fault_layers.insert(h);
    std::atomic<bool> start{false};
    std::thread updater([&] {
        const std::string name(120, 'R');
        auto changed = desc(name.c_str());
        while (!start.load()) std::this_thread::yield();
        for (int i = 0; i < 2000; ++i) g_layers->update(h, &changed);
    });
    start = true;
    g_layers->draw(pass());
    updater.join();
    CHECK(eng.logs.size() == 1, "a fault concurrent with name updates is logged once without a data race");
}

// The owner can finish retiring after the initial liveness read, before insertion.
void review_owner_creation() {
    reset();
    Want w;
    auto d = desc("Retiring");
    KilnHandle h = 0;
    eng.after_owner_check = [&] {
        eng.dead_owners.insert(77);
        g_layers->owner_retired(77);
    };
    CHECK(g_layers->create(77, &d, &draw_cb, nullptr, &w, &h) == KILN_ERR_REVOKED && g_layers->count() == 0,
          "retirement between the liveness check and insertion: no orphan layer");
}

}  // namespace

int main(int argc, char**) {
    Layers layers(eng);
    g_layers = &layers;
    review_owner_creation();
    review_fault_name();
    if (argc > 1) {
        std::printf("map layers review: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    geometry();
    create_and_validate();
    states();
    supply_answers();
    order_and_sublayers();
    draw_tiles();
    pass_stats();
    frame_rules();
    destroy_and_retire();
    faults();
    teardown();
    generations();
    supply_bytes();
    epochs();
    seam_answers();
    threads();
    std::printf("map layers: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
