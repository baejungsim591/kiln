// SPDX-License-Identifier: MIT
// kiln.queries playable_bounds and shroud_sample (kiln#142 G2) on the host: the production ground.cpp over fake game
// leaves (kiln.hooks for the reset-box setter, kiln.types, the server world's singletons, the game's FogSample), and
// ground_core.h's checks. The layouts the fakes describe are server 27094742's (sigdb/types: keen::
// SceneResetPlayersOutOfBounds 64 bytes, worldMin +8, worldMax +32; keen::WorldPosition x/y/z +0/+8/+16;
// keen::ecs::ServerProgressSystem.progressLevel +20) and its sigdb captures (queries-ground.json). No game.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

static int g_checks = 0;
#define CHECK(x)                                                              \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(x)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            std::exit(1);                                                     \
        }                                                                     \
    } while (0)

#include "../ground.cpp"
#include "../../../plugins/emf/tests/fake_game_types.h"

// ---- the service's shared globals and the game's leaves, faked --------------------------------------------------------
namespace kq {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
const KilnWorldApi* g_world = nullptr;
const KilnCapsApi* g_caps = nullptr;
GridLayout g_layout{};
std::atomic<bool> g_grid_ok{false};
void logf(int32_t, const char*, ...) {}
static bool fake_server = true, fake_ready = true;
Clock now() { return {1, 5, fake_server}; }
bool world_ready(const Clock& c) { return c.world && fake_ready; }
static bool charge_ok = true;
static int charges = 0;
bool frame_charge(KilnOwner, uint32_t n) {
    charges += static_cast<int>(n);
    return charge_ok;
}
// Game memory is host memory here; the address the test names faults.
static uintptr_t fault_at = 0;
bool seh_copy(uintptr_t a, void* out, size_t n) {
    if (a < 0x10000 || a == fault_at) return false;
    std::memcpy(out, reinterpret_cast<const void*>(a), n);
    return true;
}
// FogSample over a fake fog: loaded with weights i / 100, or the game's own not-loaded answer.
static int fog_calls = 0;
static bool fog_fault = false, fog_loaded = true;
static const void* fog_query_seen = nullptr;
static int64_t fog_position[3] = {};
bool seh_fog(uintptr_t fn, void* answer, const void* query, const int64_t* position, unsigned long* code) {
    ++fog_calls;
    CHECK(fn == 0x610000);
    CHECK((reinterpret_cast<uintptr_t>(answer) & 15) == 0 && (reinterpret_cast<uintptr_t>(position) & 15) == 0);
    if (fog_fault) {
        *code = 0xc0000005;
        return false;
    }
    fog_query_seen = query;
    std::memcpy(fog_position, position, sizeof fog_position);
    auto* a = static_cast<unsigned char*>(answer);
    std::memset(a, 0, 0x50);  // what the game writes: the byte at +0, a u32 at +4, 18 weights from +8
    if (!fog_loaded) {
        a[0] = 1;
        return true;
    }
    float w[18];
    for (int i = 0; i < 18; ++i) w[i] = static_cast<float>(i) / 100.0f;
    std::memcpy(a + 8, w, sizeof w);
    return true;
}
}  // namespace kq
using namespace kq;

// ---- the fake API -------------------------------------------------------------------------------------------------------
static KilnApi api{};
static fake_game_types::Catalog catalog;
static KilnTypesApi types{};
static bool types_present = true;
static KilnHooksApi hooks{};
static KilnCapsApi caps{};
static KilnWorldApi world_api{};
static bool tick = true, inside_program = false, null_server_world = false;
static std::set<std::string> features;
static std::map<std::string, uintptr_t> symbols;
static std::map<std::string, int64_t> constants;
static std::map<std::string, uintptr_t> singletons;
static std::map<std::string, uint32_t> reported;  // capability row -> state
static void* hook_fn = nullptr;
static uintptr_t hook_target = 0;
static bool hook_refused = false;
static int setter_calls = 0;
static void* setter_manager = nullptr;
static const void* setter_source = nullptr;

static void* KILN_CALL fake_setter(void* manager, const void* source, void*, void*) {
    ++setter_calls;
    setter_manager = manager;
    setter_source = source;
    return manager;
}

// the game's own source of a set: keen::SceneResetPlayersOutOfBounds (server 27094742's layout)
struct alignas(8) Source {
    unsigned char b[64] = {};
};
static Source make_source(double minx, double miny, double minz, double maxx, double maxy, double maxz, float mh, float mv) {
    Source s;
    std::memcpy(s.b + 0, &mh, 4);
    std::memcpy(s.b + 4, &mv, 4);
    const int64_t v[6] = {water_fixed(minx), water_fixed(miny), water_fixed(minz), water_fixed(maxx), water_fixed(maxy), water_fixed(maxz)};
    std::memcpy(s.b + 8, v, 24);
    std::memcpy(s.b + 32, v + 3, 24);
    return s;
}

// the server world's singletons: FogQuery {.., fog world +8, mapping +16}, FogVoxelMapping, ServerProgressSystem
alignas(16) static unsigned char fog_query[64], fog_mapping[32], fog_world[32], progress_system[56];

static void reset(bool bounds = true, bool shroud = true) {
    features.clear();
    if (bounds) features.insert("queries.playable_bounds");
    if (shroud) features.insert("queries.shroud");
    symbols = {{"queries/ResetBoundsSet", 0x600000}, {"queries/FogSample", 0x610000}};
    constants = {{"queries/bounds.world_min", 8}, {"queries/bounds.world_max", 32}, {"queries/fog.world", 8},
                 {"queries/fog.mapping", 16},     {"queries/fog.weights", 8},      {"queries/fog.out_tail", 72}};
    std::memset(fog_query, 0, sizeof fog_query);
    const uintptr_t w = reinterpret_cast<uintptr_t>(fog_world), m = reinterpret_cast<uintptr_t>(fog_mapping);
    std::memcpy(fog_query + 8, &w, 8);
    std::memcpy(fog_query + 16, &m, 8);
    const uint32_t level = 3;
    std::memcpy(progress_system + 20, &level, 4);
    singletons = {{"FogQuery", reinterpret_cast<uintptr_t>(fog_query)},
                  {"FogVoxelMapping", m},
                  {"ecs::ServerProgressSystem", reinterpret_cast<uintptr_t>(progress_system)}};
    reported.clear();
    hook_fn = nullptr;
    hook_target = 0;
    hook_refused = false;
    setter_calls = 0;
    fake_server = fake_ready = tick = true;
    inside_program = null_server_world = false;
    charge_ok = true;
    charges = fog_calls = 0;
    fog_fault = false;
    fog_loaded = true;
    fault_at = 0;
    types_present = true;
    catalog = {};
    catalog.add_struct("keen::SceneResetPlayersOutOfBounds", 64,
                       {{"marginHorizontal", 0}, {"marginVertical", 4}, {"worldMin", 8}, {"worldMax", 32}, {"playableAreas", 56}},
                       {4, 4, 24, 24, 8});
    catalog.add_struct("keen::WorldPosition", 24, {{"x", 0}, {"y", 8}, {"z", 16}}, {8, 8, 8});
    catalog.add_struct("keen::ecs::ServerProgressSystem", 56, {{"preferredSpawnAltar", 0}, {"progressEntity", 16}, {"progressLevel", 20}},
                       {16, 4, 4});
    ground_world_closed();
}

static void start() {
    types = fake_game_types::api(&catalog);
    ground_resolve();
    ground_ready();
}

static void setup_api() {
    api.size = sizeof api;
    api.abi_version = KILN_ABI_VERSION;
    api.log = [](KilnOwner, int32_t, KilnStr) {};
    api.feature = [](KilnStr n) { return features.count(std::string(n.ptr, n.len)) != 0; };
    api.symbol = [](KilnStr n, uintptr_t* out) -> KilnResult {
        const auto it = symbols.find(std::string(n.ptr, n.len));
        if (it == symbols.end()) return KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    };
    api.constant = [](KilnStr n, int64_t* out) -> KilnResult {
        const auto it = constants.find(std::string(n.ptr, n.len));
        if (it == constants.end()) return KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    };
    api.on_tick_thread = [] { return tick; };
    api.session = [](KilnSessionInfo* out) -> KilnResult {
        out->worlds[KILN_WORLD_SERVER] = fake_server ? 0x700000 : 0;
        out->sessions[KILN_WORLD_SERVER] = 1;
        return KILN_OK;
    };
    api.server_world = []() -> uintptr_t { return fake_server && !null_server_world ? 0x700000 : 0; };
    api.singleton = [](uintptr_t world, KilnStr n) -> uintptr_t {
        CHECK(world == 0x700000);
        const auto it = singletons.find(std::string(n.ptr, n.len));
        return it == singletons.end() ? 0 : it->second;
    };
    api.service = [](KilnStr n, uint32_t) -> const void* {
        const std::string s(n.ptr, n.len);
        if (s == KILN_TYPES_SERVICE) return types_present ? &types : nullptr;
        if (s == KILN_HOOKS_SERVICE) return &hooks;
        return nullptr;
    };
    hooks.header = {sizeof hooks, 2};
    hooks.raw_detour = [](KilnOwner, uintptr_t target, const KilnHookOrder*, void* fn, void** original, KilnHandle* out) -> KilnResult {
        if (hook_refused) return KILN_ERR_UNAVAILABLE;
        hook_target = target;
        hook_fn = fn;
        *original = reinterpret_cast<void*>(&fake_setter);
        *out = 41;
        return KILN_OK;
    };
    hooks.revoke = [](KilnHandle) -> KilnResult { return KILN_OK; };
    hooks.caller = [](KilnHandle) -> uintptr_t { return 0; };
    caps.header = {sizeof caps, KILN_CAPS_VERSION};
    caps.report = [](KilnOwner, KilnStr name, uint32_t state, uint32_t reason, KilnStr) -> KilnResult {
        CHECK(reason == KILN_CAP_REASON_FAULTED);
        reported[std::string(name.ptr, name.len)] = state;
        return KILN_OK;
    };
    world_api.header = {sizeof world_api, KILN_WORLD_VERSION};
    world_api.in_program = [] { return inside_program ? 1u : 0u; };
    g_api = &api;
    g_caps = &caps;
    g_world = &world_api;
}

using Setter = void* (*)(void*, const void*, void*, void*);
static void game_sets(const Source& s) { reinterpret_cast<Setter>(hook_fn)(reinterpret_cast<void*>(0x5000), &s, nullptr, nullptr); }

static KilnQueryPlayableBounds bounds(KilnResult want) {
    KilnQueryPlayableBounds b{};
    b.size = sizeof b;
    CHECK(t_playable_bounds(&b) == want);
    return b;
}
static std::string reason(KilnStr s) { return std::string(s.ptr ? s.ptr : "", s.len); }
static bool reported_off(const char* name) {
    const auto it = reported.find(name);
    return it != reported.end() && it->second == KILN_CAP_UNAVAILABLE;
}

static KilnQueryShroudResult shroud(KilnResult want, double x = 1000.5, double y = 52.25, double z = -7.75, KilnOwner owner = 3) {
    KilnQueryShroudRequest r{};
    r.size = sizeof r;
    r.at = KilnVec3{x, y, z};
    KilnQueryShroudResult out{};
    out.size = sizeof out;
    CHECK(t_shroud_sample(owner, &r, &out) == want);
    return out;
}

// ---- ground_core.h ------------------------------------------------------------------------------------------------------
static void core() {
    CHECK(sizeof(KilnQueryPlayableBounds) == 88 && sizeof(KilnQueryShroudRequest) == 32 && sizeof(KilnQueryShroudResult) == 104);
    CHECK(offsetof(KilnQueriesApi, playable_bounds) == 160 && offsetof(KilnQueriesApi, shroud_sample) == 168 && sizeof(KilnQueriesApi) == 176);
    // FogSample's captures: two pointer fields of the query, 18 weights before the answer's last qword, inside the scratch
    CHECK(fog_layout_ok(FogLayout{8, 16, 8, 72}));
    CHECK(!fog_layout_ok(FogLayout{8, 8, 8, 72}));     // one field twice
    CHECK(!fog_layout_ok(FogLayout{8, 16, 8, 64}));    // 17 weights
    CHECK(!fog_layout_ok(FogLayout{8, 16, 0, 64}));    // weights over the not-loaded byte
    CHECK(!fog_layout_ok(FogLayout{12, 16, 8, 72}));   // not a pointer field
    CHECK(!fog_layout_ok(FogLayout{8, 16, 64, 128}));  // past Kiln's scratch
    CHECK(!fog_layout_ok(FogLayout{-1, 16, 8, 72}));
    // the setter's source: kiln.types and the setter's own reads agree, and every field Kiln copies is inside it
    BoundsLayout l{64, 8, 32, 0, 4, 24, 0, 8, 16, 8, 4};
    CHECK(bounds_layout_ok(l, 8, 32));
    CHECK(!bounds_layout_ok(l, 16, 32));  // the setter reads worldMin elsewhere
    CHECK(!bounds_layout_ok(l, 8, -1));
    auto bad = l;
    bad.world_max = 48;  // worldMax past the source's end
    CHECK(!bounds_layout_ok(bad, 8, 48));
    bad = l, bad.coord_bytes = 4;
    CHECK(!bounds_layout_ok(bad, 8, 32));
    bad = l, bad.z = 20;
    CHECK(!bounds_layout_ok(bad, 8, 32));
    // box 0 in metres from the game's 32.32 fixed point, negative sides too
    const Source s = make_source(-100.5, -64, 12.25, 10340, 960.75, 10240, 50, 8);
    const Box b = box_from_source(s.b, l);
    CHECK(b.min[0] == -100.5 && b.min[1] == -64 && b.min[2] == 12.25 && b.max[0] == 10340 && b.max[1] == 960.75 && b.max[2] == 10240);
    CHECK(b.margin_h == 50 && b.margin_v == 8);
    // requests
    KilnQueryShroudRequest r{};
    r.size = sizeof r;
    r.at = KilnVec3{1, 2, 3};
    CHECK(valid_shroud_request(&r));
    auto q = r;
    q.reserved = 1;
    CHECK(!valid_shroud_request(&q));
    q = r, q.size = 16;
    CHECK(!valid_shroud_request(&q));
    q = r, q.at.y = NAN;
    CHECK(!valid_shroud_request(&q));
    q = r, q.at.x = 3e9;
    CHECK(!valid_shroud_request(&q));
    CHECK(!valid_shroud_request(nullptr));
}

// ---- playable_bounds ------------------------------------------------------------------------------------------------------
static void bounds_service() {
    reset();
    start();
    // the setter is hooked at its symbol (an observer); before the game set its box nothing is known
    CHECK(hook_target == 0x600000 && hook_fn);
    auto b = bounds(KILN_OK);
    CHECK(!b.ok && reason(b.reason) == "NotSet" && b.sets == 0);
    // the game's set: its own setter runs once with its arguments, then box 0 is copied from the source
    const Source s = make_source(0, -64, 0, 10240, 960, 10240, 50, 8);
    game_sets(s);
    CHECK(setter_calls == 1 && setter_manager == reinterpret_cast<void*>(0x5000) && setter_source == &s);
    b = bounds(KILN_OK);
    CHECK(b.ok && b.sets == 1 && reason(b.reason).empty());
    CHECK(b.min.x == 0 && b.min.y == -64 && b.min.z == 0 && b.max.x == 10240 && b.max.y == 960 && b.max.z == 10240);
    CHECK(b.margin_horizontal == 50 && b.margin_vertical == 8);
    // a later set replaces it; any thread may ask (a copy)
    tick = false;
    game_sets(make_source(100, 0, 200, 5000, 700, 6000, 0, 0));
    b = bounds(KILN_OK);
    CHECK(b.ok && b.sets == 2 && b.min.x == 100 && b.max.y == 700 && b.max.z == 6000);
    // no server world: nothing is answered; the server world stops: forgotten until the next world's scene sets it
    fake_server = false;
    b = bounds(KILN_OK);
    CHECK(!b.ok && reason(b.reason) == "WorldNotReady");
    fake_server = true;
    ground_world_closed();
    b = bounds(KILN_OK);
    CHECK(!b.ok && reason(b.reason) == "NotSet" && b.sets == 2);
    // a short or missing result
    KilnQueryPlayableBounds shorter{};
    shorter.size = 40;
    CHECK(t_playable_bounds(&shorter) == KILN_ERR_INVALID_ARGUMENT && t_playable_bounds(nullptr) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(reported.empty());

    // a source that faults when read: off for the process, the game's set still done
    game_sets(s);
    fault_at = reinterpret_cast<uintptr_t>(&s);
    const int calls = setter_calls;
    game_sets(s);
    CHECK(setter_calls == calls + 1);
    CHECK(reported_off("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
    fault_at = 0;
    game_sets(s);
    bounds(KILN_ERR_UNAVAILABLE);  // latched

    // the setter reads its source elsewhere than kiln.types says: off before any hook goes in
    reset();
    constants["queries/bounds.world_min"] = 16;
    start();
    CHECK(!hook_fn && reported_off("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
    // kiln.types without the type, or without kiln.types at all
    reset();
    catalog.drop("keen::SceneResetPlayersOutOfBounds");
    start();
    CHECK(!hook_fn && reported_off("queries.playable_bounds"));
    reset();
    types_present = false;
    start();
    CHECK(!hook_fn && reported_off("queries.playable_bounds"));
    // the feature, the symbol or a capture missing: off from the start (sigdb reports a missing feature itself; if
    // sigdb said the feature is on while a symbol or capture check failed, ground_ready reports it faulted)
    reset(false, true);
    start();
    CHECK(!hook_fn && !reported.count("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
    reset();
    symbols.erase("queries/ResetBoundsSet");
    start();
    CHECK(!hook_fn && reported_off("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
    reset();
    constants.erase("queries/bounds.world_max");
    start();
    CHECK(!hook_fn && reported_off("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
    // kiln.hooks refuses the hook: off, said
    reset();
    hook_refused = true;
    start();
    CHECK(reported_off("queries.playable_bounds"));
    bounds(KILN_ERR_UNAVAILABLE);
}

// ---- shroud_sample ------------------------------------------------------------------------------------------------------
static void shroud_service() {
    reset();
    start();
    // the game's answer, loaded: the 18 weights as it wrote them, the world's progress level, one read charged
    auto r = shroud(KILN_OK);
    CHECK(r.ok && r.loaded && r.progress == 3 && reason(r.reason).empty());
    for (int i = 0; i < 18; ++i) CHECK(r.weights[i] == static_cast<float>(i) / 100.0f);
    CHECK(fog_calls == 1 && charges == 1 && fog_query_seen == fog_query);
    CHECK(fog_position[0] == water_fixed(1000.5) && fog_position[1] == water_fixed(52.25) && fog_position[2] == water_fixed(-7.75));
    // not loaded there: the game says so, the weights stay 0
    fog_loaded = false;
    r = shroud(KILN_OK);
    CHECK(r.ok && !r.loaded && r.progress == 3);
    for (float w : r.weights) CHECK(w == 0);
    fog_loaded = true;
    // the singleton names other services use for the progress system
    singletons.erase("ecs::ServerProgressSystem");
    singletons["ServerProgressSystem"] = reinterpret_cast<uintptr_t>(progress_system);
    CHECK(shroud(KILN_OK).ok);

    // refusals that ask nothing of the game
    const int calls = fog_calls;
    tick = false;
    shroud(KILN_ERR_WRONG_THREAD);
    tick = true;
    inside_program = true;
    r = shroud(KILN_ERR_WRONG_THREAD);
    CHECK(reason(r.reason) == "InsideProgram");
    inside_program = false;
    fake_ready = false;
    r = shroud(KILN_OK);
    CHECK(!r.ok && reason(r.reason) == "WorldNotReady");
    fake_ready = true;
    null_server_world = true;
    r = shroud(KILN_OK);
    CHECK(!r.ok && reason(r.reason) == "WorldNotReady");
    null_server_world = false;
    singletons.erase("FogQuery");
    r = shroud(KILN_OK);
    CHECK(!r.ok && reason(r.reason) == "NoFog");
    singletons["FogQuery"] = reinterpret_cast<uintptr_t>(fog_query);
    std::memset(fog_query + 8, 0, 8);  // no fog world yet
    r = shroud(KILN_OK);
    CHECK(!r.ok && reason(r.reason) == "NoFog");
    const uintptr_t w = reinterpret_cast<uintptr_t>(fog_world);
    std::memcpy(fog_query + 8, &w, 8);
    charge_ok = false;
    r = shroud(KILN_OK);
    CHECK(!r.ok && reason(r.reason) == "FrameBudget");
    charge_ok = true;
    shroud(KILN_ERR_INVALID_ARGUMENT, NAN);
    shroud(KILN_ERR_INVALID_ARGUMENT, 1, 3e9);
    KilnQueryShroudRequest q{};
    q.size = sizeof q;
    KilnQueryShroudResult small{};
    small.size = 64;
    CHECK(t_shroud_sample(0, &q, &small) == KILN_ERR_INVALID_ARGUMENT);
    KilnQueryShroudResult out{};
    out.size = sizeof out;
    CHECK(t_shroud_sample(0, nullptr, &out) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(fog_calls == calls && reported.empty());

    // a FogQuery whose mapping is not the world's: the captures do not describe it, off for the process
    singletons["FogVoxelMapping"] = reinterpret_cast<uintptr_t>(fog_world);
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud") && fog_calls == calls);
    singletons["FogVoxelMapping"] = reinterpret_cast<uintptr_t>(fog_mapping);
    shroud(KILN_ERR_UNAVAILABLE);  // latched
    // the game's sampler faults: off for the process
    reset();
    start();
    fog_fault = true;
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud"));
    fog_fault = false;
    shroud(KILN_ERR_UNAVAILABLE);
    // reading the query faults: off too
    reset();
    start();
    fault_at = reinterpret_cast<uintptr_t>(fog_query) + 16;
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud"));
    // off from the start: the feature, a capture, captures that are not 18 weights, no progressLevel in kiln.types
    reset(true, false);
    start();
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(!reported.count("queries.shroud"));
    reset();
    constants.erase("queries/fog.mapping");
    start();
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud"));
    reset();
    constants["queries/fog.out_tail"] = 64;
    start();
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud"));
    reset();
    catalog.drop("keen::ecs::ServerProgressSystem");
    start();
    shroud(KILN_ERR_UNAVAILABLE);
    CHECK(reported_off("queries.shroud"));
    CHECK(fog_calls == 0);
    // the two features stand alone: one off leaves the other on
    reset(false, true);
    start();
    CHECK(shroud(KILN_OK).ok);
    bounds(KILN_ERR_UNAVAILABLE);
}

// kiln::RawHook states live for the process by design (kiln_hook.hpp); this fixture installs synthetic hooks.
extern "C" const char* __lsan_default_suppressions() { return "leak:kiln::RawHook::install\n"; }

int main() {
    setup_api();
    core();
    bounds_service();
    shroud_service();
    std::printf("queries ground (G2): %d checks passed\n", g_checks);
    return 0;
}
