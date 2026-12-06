// SPDX-License-Identifier: MIT
// Host tests of kiln.map v3's glue (src/services/ui_map_native.cpp; lane gel-native-map), included by ui_map_test.cpp
// after ui_map_control_test.inc (its fakes: the UI frame, the view block's zoom, the done callback). The client world's
// FogOfWar is a fake object with the measured layout; the game's FogDiscover is a fake that records its calls, as is the
// guarded call kiln.map makes for a reveal; the link is called the way kiln.hooks would.

namespace nat {
using ctl::ended;

// the measured layout (map-native.json on all three clients): tiles {x, z} +8, depth +4, the texel block +0x18
struct FakeFog {
    float width = 512.0f, depth = 512.0f;
    uint32_t tiles[2] = {2, 2};
    uint64_t pad = 0;
    uint8_t* texels = nullptr;
};
FakeFog g_fog;
std::vector<uint8_t> g_block(4 * 1024);
float g_scale = 0.125f;  // map/FogTexelScale: texels per metre
int g_world = 0;         // the client world's address is all the fakes need
bool g_have_world = true;

struct Discover {
    void* fow;
    float x, z, range;
};
std::vector<Discover> game_calls, reveal_calls;
void game_discover(void* fow, const float* xz, float range) { game_calls.push_back({fow, xz[0], xz[1], range}); }

void install() {
    Env& e = env();
    e.client_world = [] { return g_have_world ? reinterpret_cast<uintptr_t>(&g_world) : uintptr_t{0}; };
    e.singleton = [](uintptr_t w, const char* name) {
        return w == reinterpret_cast<uintptr_t>(&g_world) && std::string(name) == "FogOfWar"
                   ? reinterpret_cast<uintptr_t>(&g_fog)
                   : uintptr_t{0};
    };
    e.call_fog = [](uintptr_t fn, uintptr_t fow, const float* xz, float range) {
        reveal_calls.push_back({reinterpret_cast<void*>(fow), xz[0], xz[1], range});
        return fn == reinterpret_cast<uintptr_t>(&game_discover);
    };
}

void measured() {
    fake::rows.insert({"map.fog", "map.fog.reveal"});
    fake::symbols["rules/client.FogDiscover"] = 0x9000;
    fake::symbols["map/FogTexelScale"] = reinterpret_cast<uintptr_t>(&g_scale);
    fake::constants["map/fog.tiles"] = 8;
    fake::constants["map/fog.depth"] = 4;
    fake::constants["map/fog.texels"] = 0x18;
    fake::constants["map/fog.edge_shift"] = 5;
    fake::constants["map/fog.tile_shift"] = 10;
    for (size_t i = 0; i < g_block.size(); ++i) g_block[i] = static_cast<uint8_t>(i * 13);
    g_fog = FakeFog{};
    g_fog.texels = g_block.data();
    g_have_world = true;
    game_calls.clear();
    reveal_calls.clear();
}

using DiscoverHook = void (*)(void*, const float*, float);
DiscoverHook link() {
    for (auto& r : fake::raws)
        if (r.target == 0x9000) {
            *r.original = reinterpret_cast<void*>(&game_discover);
            return reinterpret_cast<DiscoverHook>(r.fn);
        }
    return nullptr;
}

KilnMapFog fog_now() {
    KilnMapFog f{};
    f.size = sizeof f;
    map_table()->fog(&f);
    return f;
}

KilnResult reveal(uint64_t* id, double x, double z, double r, KilnOwner owner = 9, uint64_t session = 0) {
    KilnMapReveal q{};
    q.size = sizeof q;
    q.session = session;
    q.x = x, q.z = z, q.radius = r;
    return map_table()->fog_reveal(owner, &q, &ctl::on_done, nullptr, id);
}

void fog_read_and_reveal() {
    ctl::reset();
    measured();
    const KilnMapApi* t = map_table();
    CHECK(t->header.version >= 3 && t->header.size >= offsetof(KilnMapApi, zoom_steps) + sizeof(void*) && t->fog &&
              t->fog_read && t->fog_reveal && t->fog_range && t->zoom_steps,
          "the table has v3 (v4 since kiln#184) with the explored map and the zoom steps at its tail");
    ctl::ready();
    DiscoverHook hk = link();
    bool innermost = false;
    for (auto& r : fake::raws) innermost = innermost || (r.target == 0x9000 && r.priority < 0);
    CHECK(hk && innermost, "the discover link goes in at the tick, innermost (next to the game's code)");
    fake::tick();
    KilnMapFog f = fog_now();
    CHECK(f.flags == (KILN_MAP_FOG_READ | KILN_MAP_FOG_REVEAL | KILN_MAP_FOG_PRESENT | KILN_MAP_FOG_ZOOM_STEPS) &&
              f.texel_metres == 8.0f && f.world_depth == 512.0f && f.width == 64 && f.height == 64 && f.tile_texels == 32 &&
              f.range_scale == 1.0f && f.zoom_steps_room == 5 && f.reason[0] == 0,
          "fog(): the grid of the client world's explored map (%s)", f.reason);

    const auto extent = t->fog_extent;
    CHECK(extent, "fog_extent: optional native slot is published");
    if (extent) {
        KilnMapFogExtent e{}; e.size = sizeof e;
        g_fog.width = 500; // grid still padded to 512 metres
        fake::tick();
        CHECK(extent(&e) == KILN_OK && e.world_width == 500 && e.world_depth == 512 && e.session == f.session,
              "fog_extent: exact unrounded width, not padded texels");
        CHECK(extent(nullptr) == KILN_ERR_INVALID_ARGUMENT, "fog_extent: null output refused");
        const auto saved = e;
        ++fake::client.session;
        CHECK(extent(&e) == KILN_ERR_NOT_FOUND && e.world_width == saved.world_width && e.session == saved.session,
              "fog_extent: another session leaves output untouched");
        --fake::client.session;
        g_fog.width = std::nanf(""); fake::tick();
        CHECK(extent(&e) == KILN_ERR_NOT_FOUND && e.world_width == saved.world_width,
              "fog_extent: unreadable or invalid unrounded width is not guessed from tiles");
        g_fog.width = 512; fake::tick();
    }

    // a rectangle across the four tiles: the bytes of Worst Map's formula
    uint8_t out[8 * 6] = {};
    CHECK(t->fog_read(28, 30, 8, 6, out, 8) == KILN_OK, "fog_read across four tiles");
    bool same = true;
    for (uint32_t j = 0; j < 6; ++j)
        for (uint32_t i = 0; i < 8; ++i) {
            const uint32_t c = 28 + i, r = 30 + j;
            const size_t at = (static_cast<size_t>((r >> 5) * 2 + (c >> 5)) << 10) + ((r & 31) << 5) + (c & 31);
            same = same && out[j * 8 + i] == g_block[at];
        }
    CHECK(same, "fog_read: each texel from its tile");
    CHECK(t->fog_read(0, 0, 0, 1, out, 8) == KILN_ERR_INVALID_ARGUMENT && t->fog_read(0, 0, 9, 1, out, 8) == KILN_ERR_INVALID_ARGUMENT,
          "fog_read: an empty rectangle or a stride below its width is refused");
    ctl::this_thread = 5;
    CHECK(t->fog_read(0, 0, 1, 1, out, 1) == KILN_ERR_WRONG_THREAD, "fog_read off the main thread is refused");
    ctl::this_thread = ctl::ui_thread;
    g_have_world = false;
    CHECK(t->fog_read(0, 0, 1, 1, out, 1) == KILN_ERR_NOT_FOUND, "fog_read without a client world: NOT_FOUND");
    g_have_world = true;

    // a reveal: one disc with the game's discover after the game's own call of that step
    uint64_t id = 0;
    CHECK(reveal(&id, 100, 200, 0) == KILN_ERR_INVALID_ARGUMENT && reveal(&id, 100, 200, 513) == KILN_ERR_INVALID_ARGUMENT &&
              reveal(&id, std::nan(""), 200, 50) == KILN_ERR_INVALID_ARGUMENT && id == 0,
          "reveal: a radius outside (0, 512] or a centre not finite is refused");
    ctl::this_thread = 5;
    CHECK(reveal(&id, 100, 200, 50) == KILN_ERR_WRONG_THREAD, "reveal off the main thread is refused");
    ctl::this_thread = ctl::ui_thread;
    CHECK(reveal(&id, 100, 200, 50) == KILN_OK && id, "reveal (100, 200) r 50: asked");
    const float player[2] = {300.0f, 300.0f};
    hk(&g_fog, player, 120.0f);
    CHECK(game_calls.size() == 1 && game_calls[0].range == 120.0f && reveal_calls.size() == 1 &&
              reveal_calls[0].fow == &g_fog && reveal_calls[0].x == 100.0f && reveal_calls[0].z == 200.0f &&
              reveal_calls[0].range == 100.0f,
          "the game's call first, then the reveal's on the same object: the range is the diameter");
    CHECK(ended.empty(), "no done before the tick");
    fake::tick();
    CHECK(ended.size() == 1 && ended[0].r.op == KILN_MAP_OP_REVEAL && ended[0].r.id == id &&
              ended[0].r.status == KILN_MAP_DONE,
          "DONE at the next tick (%s)", ended.empty() ? "" : ended[0].r.reason);
    bool logged = false;
    for (auto& l : fake::logs) logged = logged || (l.find("native:test") != std::string::npos && l.find("revealed") != std::string::npos);
    CHECK(logged, "the reveal is logged with its owner");

    // the discovery range: the newest owner's scale on the game's range
    CHECK(t->fog_range(9, 0.01f) == KILN_ERR_INVALID_ARGUMENT && t->fog_range(0, 2.0f) == KILN_ERR_INVALID_ARGUMENT,
          "fog_range: a scale out of range or no owner is refused");
    CHECK(t->fog_range(9, 2.0f) == KILN_OK && t->fog_range(10, 3.0f) == KILN_OK, "two owners scale the range");
    game_calls.clear();
    hk(&g_fog, player, 120.0f);
    CHECK(game_calls.size() == 1 && game_calls[0].range == 360.0f, "the newest owner's scale (3) is in force");
    map_owner_retired(10);
    game_calls.clear();
    hk(&g_fog, player, 120.0f);
    CHECK(game_calls.size() == 1 && game_calls[0].range == 240.0f, "the retired owner's scale goes: 2 is in force");
    t->fog_range(9, 1.0f);
    game_calls.clear();
    hk(&g_fog, player, 120.0f);
    CHECK(game_calls[0].range == 120.0f && fog_now().range_scale == 1.0f, "1 gives the game's own range back");

    // a reveal the game never runs the discover for: NOT_SEEN after 10 s; a retired owner's: no call, no paint
    ended.clear();
    reveal_calls.clear();
    CHECK(reveal(&id, 10, 10, 10) == KILN_OK, "a reveal no discover takes");
    fake::ticks += KILN_MAP_REVEAL_WAIT_MS + 1;
    fake::tick();
    CHECK(ended.size() == 1 && ended[0].r.status == KILN_MAP_REFUSED && ended[0].r.why == KILN_MAP_WHY_NOT_SEEN &&
              reveal_calls.empty(),
          "NOT_SEEN once the game did not discover for 10 s");
    ended.clear();
    CHECK(reveal(&id, 10, 10, 10, 11) == KILN_OK, "owner 11's reveal");
    map_owner_retired(11);
    hk(&g_fog, player, 120.0f);
    fake::tick();
    CHECK(reveal_calls.empty() && ended.empty(), "a retired owner's reveal is dropped without a call");
    CHECK(reveal(&id, 10, 10, 10, 9, 99) == KILN_OK, "a reveal for another session");
    hk(&g_fog, player, 120.0f);
    fake::tick();
    CHECK(reveal_calls.empty() && ended.size() == 1 && ended[0].r.why == KILN_MAP_WHY_STALE_SESSION,
          "a reveal of another session paints nothing and ends STALE_SESSION");

    // off: an unqualified build keeps the link out and refuses
    ctl::reset();
    measured();
    ctl::unqualified.insert("map.fog.reveal");
    ctl::unqualified.insert("map.fog");
    ctl::ready();
    f = fog_now();
    CHECK(!link() && f.flags == KILN_MAP_FOG_ZOOM_STEPS && std::string(f.reason).find("map.fog") != std::string::npos,
          "unqualified: no link, read and reveal off with the reason (%s)", f.reason);
    CHECK(reveal(&id, 1, 1, 1) == KILN_ERR_UNAVAILABLE && t->fog_range(9, 2.0f) == KILN_ERR_UNAVAILABLE &&
              t->fog_read(0, 0, 1, 1, out, 1) == KILN_ERR_UNAVAILABLE,
          "and every v3 fog call answers UNAVAILABLE");
}

void reveal_boundaries() {
    ctl::reset();
    measured();
    ctl::ready();
    DiscoverHook hk = link();
    fake::tick();
    const float player[2] = {300.0f, 300.0f};
    uint64_t id = 0;
    const uint64_t old_session = fake::client.session;
    CHECK(reveal(&id, 10, 10, 10, 9, old_session) == KILN_OK, "a reveal for the current session queues");
    // The new world's first simulation step precedes its first UI tick. The last UI snapshot is still the old world.
    ++fake::client.session;
    hk(&g_fog, player, 120.0f);
    fake::tick();
    CHECK(reveal_calls.empty() && ended.size() == 1 && ended[0].r.why == KILN_MAP_WHY_STALE_SESSION,
          "the new world's first discover cannot paint a reveal for the previous session");

    ctl::reset();
    measured();
    ctl::ready();
    hk = link();
    fake::tick();
    const KilnMapApi* t = map_table();
    CHECK(t->fog_range(9, 2.0f) == KILN_OK, "a range scale before a reveal faults");
    CHECK(reveal(&id, 10, 10, 10) == KILN_OK && reveal(&id, 20, 20, 10) == KILN_OK, "two reveals queue before a fault");
    env().call_fog = [](uintptr_t, uintptr_t fow, const float* xz, float range) {
        reveal_calls.push_back({reinterpret_cast<void*>(fow), xz[0], xz[1], range});
        return false;
    };
    hk(&g_fog, player, 120.0f);
    // A second simulation step can run before the UI tick delivers the fault and refuses the other request.
    hk(&g_fog, player, 120.0f);
    CHECK(reveal_calls.size() == 1 && game_calls.back().range == 120.0f,
          "a faulted discover feature paints no more reveals and gives the game's own range back immediately");
    CHECK(t->fog_range(9, 3.0f) == KILN_ERR_UNAVAILABLE, "a faulted discover feature refuses another range setting");
    fake::tick();
    CHECK(ended.size() == 2 && ended[0].r.status == KILN_MAP_REFUSED && ended[1].r.status == KILN_MAP_REFUSED,
          "both reveals end refused after the discover feature faults");
    install();
}

void owner_retirement_is_atomic() {
    ctl::reset(); measured(); ctl::ready();
    const auto alive = env().owner_alive;
    // Model the precise interleaving: alive was read true, then another thread retired the owner before publication.
    env().owner_alive = [](KilnOwner owner) { map_owner_retired(owner); return true; };
    const auto* t = map_table();
    const float steps[] = {1.0f, 2.0f};
    uint64_t id = 0;
    CHECK(t->fog_range(91, 2.0f) == KILN_ERR_REVOKED,
          "retirement: a stale alive check cannot reinstall the discovery range");
    CHECK(t->zoom_steps(92, steps, 2) == KILN_ERR_REVOKED,
          "retirement: a stale alive check cannot reinstall zoom steps");
    CHECK(reveal(&id, 10, 10, 10, 93) == KILN_ERR_REVOKED && id == 0,
          "retirement: a stale alive check cannot queue a reveal after its owner retired");
    env().owner_alive = alive;
}

void zoom_steps() {
    FakeGame g;
    ctl::zoom_view(g);  // the game's {4, 2, 1, 0.5} (the closest first), index 1 (2)
    ctl::reset();
    measured();
    ctl::ready();
    const KilnMapApi* t = map_table();
    const float bad[] = {1.0f, 0.5f};
    CHECK(t->zoom_steps(9, bad, 2) == KILN_ERR_INVALID_ARGUMENT && t->zoom_steps(9, bad, 1) == KILN_ERR_INVALID_ARGUMENT,
          "zoom_steps: scales not rising or a single scale are refused");
    const float list[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f};  // the widest first
    CHECK(t->zoom_steps(9, list, 7) == KILN_OK, "seven steps for a view with room for five");
    ctl::g_ui = ctl::Ui{ctl::kMap, true, ctl::kTabMap};
    ctl::frame(g);
    float steps[5] = {};
    std::memcpy(steps, g.view + ctl::zl.steps, sizeof steps);
    CHECK(g.view[ctl::zl.step_count] == 5 && steps[ctl::zoom_index] == 2.0f && steps[0] > steps[4],
          "the window in the game's order (the closest first) at the view's scale (2): index %llu",
          static_cast<unsigned long long>(ctl::zoom_index));
    // the player steps to the window's widest: it slides, the zoom stays
    ctl::zoom_index = 4;
    const float before = steps[4];
    ctl::frame(g);
    std::memcpy(steps, g.view + ctl::zl.steps, sizeof steps);
    CHECK(ctl::zoom_index == 3 && steps[3] == before && steps[4] < before, "a slide at the end keeps the zoom (%g)", before);
    CHECK(ctl::state_now().zoom_steps == 5, "the state sees the five steps of the window");
    // the list goes: the game's own four come back at the scale nearest the view's
    t->zoom_steps(9, nullptr, 0);
    ctl::frame(g);
    std::memcpy(steps, g.view + ctl::zl.steps, sizeof steps);
    CHECK(g.view[ctl::zl.step_count] == 4 && steps[0] == 4.0f && steps[3] == 0.5f && steps[ctl::zoom_index] == 1.0f,
          "the game's steps back (index %llu)", static_cast<unsigned long long>(ctl::zoom_index));
    // a retired owner's list goes the same way
    t->zoom_steps(12, list, 7);
    ctl::frame(g);
    map_owner_retired(12);
    ctl::frame(g);
    CHECK(g.view[ctl::zl.step_count] == 4, "a retired owner's steps go");
}

using CacheFn = void (*)(void*);
using CacheApiFn = KilnResult(KILN_CALL*)(uint32_t);
CacheFn cache_link = nullptr;
std::vector<uint8_t> cache_screens[2] = {std::vector<uint8_t>(128), std::vector<uint8_t>(128)};
int cache_refreshed = 0;
void cache_game(void* p) {
    auto* screen = static_cast<uint8_t*>(p);
    if (screen[32] == 7) ++cache_refreshed;
    screen[32] = 0;
}
void cache_frame(void*, void*) {
    for (auto& screen : cache_screens) cache_link(screen.data());
}
void cache_invalidation() {
    const auto* t = map_table();
    const size_t at = offsetof(KilnMapApi, zoom_steps) + sizeof(void*);
    CHECK(t->header.size >= at + sizeof(void*), "the map exposes a shared marker-cache invalidation bridge");
    if (t->header.size < at + sizeof(void*)) return;
    const auto ask = *reinterpret_cast<const CacheApiFn*>(reinterpret_cast<const uint8_t*>(t) + at);
    ctl::reset(); measured();
    fake::rows.insert("map.markers.refresh");
    fake::symbols["ui/MapRebuildMarkers"] = 0xa000;
    fake::constants["map/cache.dirty"] = 32;
    fake::constants["map/cache.dirty_value"] = 7; // deliberately not the game's byte
    CHECK(ask(1) == KILN_ERR_UNAVAILABLE, "cache refresh waits until its UI-thread hook is installed");
    ctl::ready();
    for (auto& r : fake::raws) {
        if (r.target == 0xa000) {
            *r.original = reinterpret_cast<void*>(&cache_game);
            cache_link = reinterpret_cast<CacheFn>(r.fn);
        }
        if (r.target == 0x1000) *r.original = reinterpret_cast<void*>(&cache_frame);
    }
    CHECK(cache_link && ask(0) == KILN_OK, "the qualified cache refresh hook is ready");
    if (!cache_link) return;
    FakeGame g;
    cache_refreshed = 0;
    frame_hook()(g.sys10(), nullptr);
    CHECK(cache_refreshed == 0, "a status query does not invalidate a layer");
    CHECK(ask(1) == KILN_OK && ask(1) == KILN_OK, "marker changes request a refresh without reaching game memory");
    frame_hook()(g.sys10(), nullptr);
    CHECK(cache_refreshed == 2, "one frame refreshes each drawn map's dirty byte by sigdb names");
    frame_hook()(g.sys10(), nullptr);
    CHECK(cache_refreshed == 2, "an unchanged presentation does not rebuild the map every frame");
    const auto write = env().write;
    env().write = [](uintptr_t, const void*, size_t) { return false; };
    ask(1);
    frame_hook()(g.sys10(), nullptr);
    CHECK(ask(0) == KILN_ERR_UNAVAILABLE &&
              std::find(fake::rows_off.begin(), fake::rows_off.end(), "map.markers.refresh") != fake::rows_off.end(),
          "a cache write fault refuses more invalidations and lowers its capability row");
    env().write = write;
    ctl::reset(); measured();
    CHECK(ask(1) == KILN_ERR_UNAVAILABLE, "a missing cache feature refuses instead of guessing a layout");
}

void run() {
    install();
    fog_read_and_reveal();
    reveal_boundaries();
    owner_retirement_is_atomic();
    zoom_steps();
    cache_invalidation();
}
}  // namespace nat
