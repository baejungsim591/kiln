// SPDX-License-Identifier: MIT
// EMF v34 ground_at on Kiln (kiln#142 G1): the search without the game (src/ground_model.*: flat ground, a step up,
// water, nothing found, loading, the step's ray budget, readings that keep moving) and the production adapter
// (src/api_ground.cpp) on fake kiln.queries and kiln.build tables. No game, no Wine.
// kiln#142 G2: EMF's reset-box checks (outside the playable area, out of reach under the box's top) and EMF's shroud at
// the landing (fog_check: the classifier, the worst of the points, the 5 s wait for points still loading), in the model
// and through kiln.queries' playable_bounds and shroud_sample in the adapter.
#include "emf_internal.h"
#include "ground_model.h"
#include "services/kiln_queries.h"
#include "../../../services/queries/water_core.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

namespace kemf {
const KilnApi* g_api;
KilnOwner g_owner = 77;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
static std::string last_why;
static int unsupported_calls = 0;
void unsupported(const Mod*, const char*, const char* text) { ++unsupported_calls; last_why = text ? text : ""; }
void refuse(const Mod*, const char*, const char* text, bool) { last_why = text ? text : ""; }
void note_call(const char*) {}
void fill_terrain(EmfApi*) {}
bool guarded(Mod*, const char*, ThunkFn fn, void* data) { fn(data); return true; }
static uint64_t clock_ms = 1000;
uint64_t now_ms() { return clock_ms; }
}  // namespace kemf
using namespace kemf;
namespace g = kemf::ground;

// ---- a fake column: solid spans [lo, hi) in metres; "loaded" decides whether rays read it ----------------------------
struct World {
    std::vector<std::pair<double, double>> solid;
    bool loaded = true;
    int loads = 0;          // load() calls
    int load_after = -1;    // load() makes the column loaded at this call (-1: never by itself)
    int rays = 0;
    int budget = 1 << 30;   // rays answered before BudgetExceeded (per step: the test resets it)
    std::string refuse;     // every ray refused with this reason
    g::Water water{};       // the water read over the ground
    bool water_ok = true;
    double water_surface = NAN;  // finite: use kiln.queries' real water-level sampler in the adapter test
    double water_at = 0, water_rise = 0;
    // the shroud (kiln#142 G2): what each point answers; empty: no shroud dep (not readable)
    std::function<g::Shroud(double, double, double)> shroud;
    std::vector<std::array<double, 3>> shroud_asked;

    bool inside(double y) const {
        for (const auto& [lo, hi] : solid)
            if (y >= lo && y < hi) return true;
        return false;
    }
    g::Ray ray(double, double, double from, double to) {
        ++rays;
        g::Ray r;
        CHECK(from > to && from - to <= g::kRayMax + 1e-9);
        if (!refuse.empty()) return r.reason = refuse, r;
        if (budget-- <= 0) return r.reason = "BudgetExceeded", r;
        if (!loaded) return r.reason = "NotLoaded", r;
        r.ok = true;
        if (inside(from)) {  // the game's ray stops in its first occupied cell
            r.hit = true;
            r.y = from;
            r.distance = 0;
            return r;
        }
        double best = -1e30;
        for (const auto& [lo, hi] : solid)
            if (hi <= from && hi >= to && hi > best) best = hi;
        if (best > -1e30) {
            r.hit = true;
            r.y = best;
            r.distance = from - best;
        }
        return r;
    }
    g::Deps deps() {
        g::Deps d;
        d.ray = [this](double x, double z, double from, double to) { return ray(x, z, from, to); };
        d.grid = [](double* cell, double* oy) { *cell = 0.5; *oy = -512; return true; };
        d.load = [this](double, double) {
            ++loads;
            if (load_after >= 0 && loads >= load_after) loaded = true;
            return loaded;
        };
        d.water = [this](double, double y, double, double rise, g::Water* out) {
            water_at = y;
            water_rise = rise;
            *out = water;
            return water_ok;
        };
        if (shroud)
            d.shroud = [this](double x, double y, double z) {
                shroud_asked.push_back({x, y, z});
                return shroud(x, y, z);
            };
        return d;
    }
};

// A sample of the game's 18 weights: `w0` no fog, `level` (1..16: fog level level-1) with `wl`, removed fog `w17`.
static g::Shroud sample(float w0, int level, float wl, float w17, uint32_t progress) {
    g::Shroud s;
    s.state = g::Shroud::State::Read;
    s.progress = progress;
    s.w[0] = w0;
    if (level > 0) s.w[level] = wl;
    s.w[17] = w17;
    return s;
}

// Steps a search until it answers (at most `steps` steps, 100 ms apart); the answer, and how many steps it took.
static std::pair<bool, int> run(g::Search& s, World& w, g::Answer* a, int steps = 400) {
    const g::Deps d = w.deps();
    for (int i = 1; i <= steps; ++i) {
        clock_ms += 100;
        if (s.step(d, clock_ms, a)) return {true, i};
    }
    return {false, steps};
}

static void test_spot() {
    std::string why;
    CHECK(g::spot_ok(0, 0, &why) && g::spot_ok(10240, 10240, &why) && g::spot_ok(5000.5, 12, &why));
    CHECK(!g::spot_ok(-0.1, 5, &why) && why == "that spot is outside the world");
    CHECK(!g::spot_ok(5, 10240.1, nullptr) && !g::spot_ok(NAN, 5, nullptr) && !g::spot_ok(5, INFINITY, nullptr));
}

// Flat ground at 100 m: the first reading is a candidate, the second (next step) agrees: OK, y = 100, the shroud
// unknown, no water.
static void test_flat() {
    World w;
    w.solid = {{-300, 100}};
    g::Search s(500, 600, clock_ms);
    g::Answer a;
    const auto [done, steps] = run(s, w, &a);
    CHECK(done && steps == 2);
    CHECK(a.status == EMF_GROUND_OK && a.y == 100 && a.x == 500 && a.z == 600 && a.why.empty());
    CHECK(a.fog == EMF_FOG_UNKNOWN && a.deadly == 0 && !a.water && a.water_y == 0 && a.hop_y == 0);
    // water was asked 0.5 m over the ground, up to 64 m over it
    CHECK(w.water_at == 100.5 && std::fabs(w.water_rise - 63.5) < 1e-9);
    // rays from 1500 down in 256 m segments with a metre's overlap: 1500-1244, 1245-989, ..., 221-(-35) hits 100
    CHECK(w.rays == 2 * 6);
}

// A step up: the column has a raised step over the lower floor (the first crossing from above is the step's top), and
// ground that rises between two readings is a new candidate that must agree again.
static void test_step_up() {
    {
        World w;
        w.solid = {{-300, 100}, {120, 125.5}};
        g::Search s(10, 10, clock_ms);
        g::Answer a;
        const auto [done, steps] = run(s, w, &a);
        CHECK(done && steps == 2 && a.status == EMF_GROUND_OK && a.y == 125.5);
    }
    {
        World w;
        w.solid = {{-300, 100}};
        g::Search s(10, 10, clock_ms);
        g::Answer a;
        const g::Deps d = w.deps();
        CHECK(!s.step(d, clock_ms += 100, &a));  // 100: a candidate
        w.solid = {{-300, 102}};                 // a block placed: the ground steps up by 2 m
        CHECK(!s.step(d, clock_ms += 100, &a));  // 102 does not agree with 100: the new candidate
        CHECK(s.step(d, clock_ms += 100, &a));   // 102 again: the ground
        CHECK(a.status == EMF_GROUND_OK && a.y == 102);
        // within 0.5 m agrees
        g::Search s2(10, 10, clock_ms);
        CHECK(!s2.step(d, clock_ms += 100, &a));
        w.solid = {{-300, 102.5}};
        CHECK(s2.step(d, clock_ms += 100, &a) && a.status == EMF_GROUND_OK && a.y == 102.5);
    }
    {
        // the column starts inside solid (a mountain over 1500 m): its cells are visited down to the air under it,
        // then the first floor under that air is the ground
        World w;
        w.solid = {{-300, 50}, {1490, 2000}};
        g::Search s(10, 10, clock_ms);
        g::Answer a;
        const auto [done, steps] = run(s, w, &a);
        CHECK(done && steps == 2 && a.status == EMF_GROUND_OK && a.y == 50);
    }
}

// Water: a lake 3 m deep over the ground is landed on at its surface (y stays the ground); a pond under 1 m deep, water
// deeper than 64 m and water that cannot be read are the ground.
static void test_water() {
    {
        World w;
        w.solid = {{-300, 100}};
        w.water = {true, true, true, 2.5};  // the surface 2.5 m over the probe (100.5): 103
        g::Search s(1, 1, clock_ms);
        g::Answer a;
        CHECK(run(s, w, &a).first && a.status == EMF_GROUND_OK && a.y == 100 && a.water && a.water_y == 103);
        CHECK(a.fog == EMF_FOG_UNKNOWN);
    }
    const g::Water dry[] = {
        {true, true, true, 0.4},     // 0.9 m deep: a shallow pond is ground
        {true, true, false, 63.5},   // goes on over 64 m: not believed
        {true, false, false, 0},     // dry
        {false, false, false, 0},    // not known (OtherThread, WorldNotReady)
    };
    for (const g::Water& wt : dry) {
        World w;
        w.solid = {{-300, 100}};
        w.water = wt;
        g::Search s(1, 1, clock_ms);
        g::Answer a;
        CHECK(run(s, w, &a).first && a.status == EMF_GROUND_OK && a.y == 100 && !a.water && a.water_y == 0);
    }
    {
        World w;  // exactly 1 m deep is water (EMF: at least kWaterLandDepth)
        w.solid = {{-300, 100}};
        w.water = {true, true, true, 0.5};
        w.water_ok = true;
        g::Search s(1, 1, clock_ms);
        g::Answer a;
        CHECK(run(s, w, &a).first && a.water && a.water_y == 101);
        World u;  // the water query refused at once
        u.solid = {{-300, 100}};
        u.water = {true, true, true, 5};
        u.water_ok = false;
        g::Search s2(1, 1, clock_ms);
        CHECK(run(s2, u, &a).first && a.status == EMF_GROUND_OK && !a.water);
    }
}

// Nothing found: a column clear down to -200 m (or solid all the way) has no ground, answered at once.
static void test_nothing() {
    World w;  // all air
    g::Search s(5, 5, clock_ms);
    g::Answer a;
    const auto [done, steps] = run(s, w, &a);
    CHECK(done && steps == 1 && a.status == EMF_GROUND_FAILED && a.why == "there is no ground under that spot");
    CHECK(a.y == 0 && a.fog == EMF_FOG_UNKNOWN);
    World solid;  // solid from over the start to under -200: no air-to-solid crossing
    solid.solid = {{-1000, 3000}};
    g::Search s2(5, 5, clock_ms);
    CHECK(run(s2, solid, &a).first && a.status == EMF_GROUND_FAILED && a.why == "there is no ground under that spot");
}

// Not loaded: kiln.build is asked for the column each step; once it is there the search reads it. A column that never
// loads is given up after 12 s (FAILED, never NOT_LOADED: Kiln has no hop height to offer).
static void test_loading() {
    {
        World w;
        w.solid = {{-300, 100}};
        w.loaded = false;
        w.load_after = 5;
        g::Search s(5, 5, clock_ms);
        g::Answer a;
        const auto [done, steps] = run(s, w, &a);
        CHECK(done && a.status == EMF_GROUND_OK && a.y == 100 && w.loads == 5 && steps == 7);  // loaded at the 5th ask, read at 6 and 7
    }
    {
        World w;
        w.solid = {{-300, 100}};
        w.loaded = false;
        const uint64_t start = clock_ms;
        g::Search s(5, 5, clock_ms);
        g::Answer a;
        const auto [done, steps] = run(s, w, &a);
        CHECK(done && a.status == EMF_GROUND_FAILED && a.hop_y == 0);
        CHECK(a.why == "that place did not load in time (nobody is near it)");
        CHECK(clock_ms - start >= g::kLoadMs && clock_ms - start < g::kLoadMs + 200 && w.loads == steps);
    }
}

// The step's shared ray budget: a refused ray resumes where it stopped on the next step (no restart from the top).
static void test_budget() {
    World w;
    w.solid = {{-300, 100}};
    w.budget = 3;
    g::Search s(5, 5, clock_ms);
    g::Answer a;
    const g::Deps d = w.deps();
    CHECK(!s.step(d, clock_ms += 100, &a) && w.rays == 4);  // three answered, the fourth refused
    w.budget = 3;
    CHECK(!s.step(d, clock_ms += 100, &a) && w.rays == 7);  // the fourth segment again, then the 5th and 6th (100: a candidate)
    w.budget = 100;
    CHECK(s.step(d, clock_ms += 100, &a) && a.status == EMF_GROUND_OK && a.y == 100);
    // a budget that never comes back gives up after 20 s
    World none;
    none.solid = {{-300, 100}};
    none.refuse = "FrameBudget";
    g::Search s2(5, 5, clock_ms);
    const auto [done, steps] = run(s2, none, &a);
    CHECK(done && a.status == EMF_GROUND_FAILED && a.why == "the ground could not be read in time (FrameBudget)");
    CHECK(steps >= 200 && steps <= 201);
    // Wall-clock elapsed time, not a count of game steps: no underflow on a backwards sample, and one later step
    // expires the request after a long pause.
    const uint64_t start = clock_ms;
    g::Search paused(5, 5, start);
    CHECK(!paused.step(none.deps(), start - 100, &a));
    CHECK(!paused.step(none.deps(), start + g::kGiveUpMs - 1, &a));
    CHECK(paused.step(none.deps(), start + g::kGiveUpMs, &a) && a.status == EMF_GROUND_FAILED);
}

// A lasting refusal (outside the voxel grid, an unreadable hit) is answered at once with the reason; readings that never
// agree are given up after 20 s.
static void test_refused_and_moving() {
    World w;
    w.refuse = "OutOfGrid";
    g::Search s(5, 5, clock_ms);
    g::Answer a;
    CHECK(run(s, w, &a) == std::make_pair(true, 1) && a.status == EMF_GROUND_FAILED &&
          a.why == "the ground could not be read here (OutOfGrid)");
    World m;
    m.solid = {{-300, 100}};
    g::Search s2(5, 5, clock_ms);
    const g::Deps d = m.deps();
    bool done = false;
    int steps = 0;
    while (!done && steps < 400) {
        ++steps;
        m.solid = {{-300, 100.0 + (steps % 2) * 3}};  // 100, 103, 100, ...: never two in a row within 0.5 m
        done = s2.step(d, clock_ms += 100, &a);
    }
    CHECK(done && a.status == EMF_GROUND_FAILED && a.why == "the ground there keeps changing" && steps >= 200 && steps <= 201);
}

// ---- kiln#142 G2: the reset box and the shroud in the model -------------------------------------------------------------

// EMF read_box's sanity on box 0, and the spot inside its sides.
static void test_limits() {
    g::Limits l = g::limits_from(0, 0, 10240, 10240, 960);
    CHECK(l.known && l.top == 960 && l.has_sides && l.min_x == 0 && l.max_z == 10240);
    std::string why;
    CHECK(g::inside_sides(l, 0, 10240, &why) && g::inside_sides(l, 5000, 5000, &why));
    CHECK(!g::inside_sides(l, 10240.5, 5, &why) && why == "that spot is outside the playable area");
    l = g::limits_from(0, 0, 50, 10240, 960);  // too narrow: the top only
    CHECK(l.known && !l.has_sides && g::inside_sides(l, 9000, 9000, nullptr));
    l = g::limits_from(0, 0, 10240, 10240, 200000);  // a top EMF does not believe: nothing known
    CHECK(!l.known && g::inside_sides(l, -5, -5, nullptr));
    l = g::limits_from(NAN, 0, 10240, 10240, 960);
    CHECK(l.known && !l.has_sides);
    CHECK(g::inside_sides(g::Limits{}, 1, 1, nullptr));
}

// EMF fog_check: 0.75 of one kind decides; a level above the progress is deadly; the worst of the points; edges.
static void test_fog_check() {
    auto v = g::fog_classify(sample(1, 0, 0, 0, 2));
    CHECK(v.type == EMF_FOG_NONE && v.deadly == 0);
    v = g::fog_classify(sample(0, 0, 0, 0.9f, 2));
    CHECK(v.type == EMF_FOG_TEMPORARY);
    v = g::fog_classify(sample(0.1f, 2, 0.9f, 0, 2));  // fog level 1 at progress 2: shroud, not deadly
    CHECK(v.type == EMF_FOG_DANGEROUS && v.deadly == 0);
    v = g::fog_classify(sample(0.1f, 4, 0.9f, 0, 2));  // fog level 3 at progress 2: deadly
    CHECK(v.type == EMF_FOG_DEATH && std::fabs(v.deadly - 0.9f) < 1e-6);
    v = g::fog_classify(sample(0.5f, 4, 0.5f, 0, 2));  // an edge
    CHECK(v.type == g::kFogMixed && std::fabs(v.deadly - 0.5f) < 1e-6);
    g::Shroud later;
    later.state = g::Shroud::State::Later;
    CHECK(g::fog_classify(later).type == EMF_FOG_UNKNOWN);
    // the worst; only edges read as clear; deadly weight of 0.25 anywhere is deadly
    CHECK(g::fog_worst({{EMF_FOG_NONE, 0}, {EMF_FOG_DANGEROUS, 0}, {EMF_FOG_TEMPORARY, 0}}).type == EMF_FOG_DANGEROUS);
    CHECK(g::fog_worst({{g::kFogMixed, 0.1f}, {g::kFogMixed, 0}}).type == EMF_FOG_NONE);
    const auto w = g::fog_worst({{EMF_FOG_NONE, 0}, {g::kFogMixed, 0.3f}});
    CHECK(w.type == EMF_FOG_DEATH && std::fabs(w.deadly - 0.3f) < 1e-6);
    CHECK(g::fog_worst({}).type == EMF_FOG_UNKNOWN);
    const auto p = g::fog_points(10, 100, 20);
    CHECK(p.size() == 6 && p[0] == (std::array<double, 3>{10, 101, 20}) && p[1][1] == 102 && p[2][0] == 13 && p[5][2] == 17);
}

// The box's top: ground at or over its top less 4 m is out of reach (after 20 s), under it is the ground.
static void test_box_top() {
    World w;
    w.solid = {{-300, 100}};
    g::Search ok(500, 600, g::limits_from(0, 0, 10240, 10240, 104.5), clock_ms);
    g::Answer a;
    CHECK(run(ok, w, &a) == std::make_pair(true, 2) && a.status == EMF_GROUND_OK && a.y == 100);
    g::Search high(500, 600, g::limits_from(0, 0, 10240, 10240, 104), clock_ms);
    const auto [done, steps] = run(high, w, &a);
    CHECK(done && a.status == EMF_GROUND_FAILED && a.why == "the ground there is out of reach" && steps >= 200 && steps <= 201);
    // not known: no check (EMF refuses ground_at there; Kiln answers without the box)
    g::Search unknown(500, 600, g::Limits{}, clock_ms);
    CHECK(run(unknown, w, &a) == std::make_pair(true, 2) && a.status == EMF_GROUND_OK);
}

// The shroud at the landing: read at its six points in the step the ground agrees; a point still loading is read
// again each step, at most 5 s; deadly fog decides even unfinished; not readable: unknown at once.
static void test_shroud() {
    World w;
    w.solid = {{-300, 100}};
    w.shroud = [](double, double, double) { return sample(1, 0, 0, 0, 1); };
    g::Search clear(500, 600, clock_ms);
    g::Answer a;
    CHECK(run(clear, w, &a) == std::make_pair(true, 2) && a.status == EMF_GROUND_OK && a.fog == EMF_FOG_NONE && a.deadly == 0);
    CHECK(w.shroud_asked.size() == 6 && w.shroud_asked[0] == (std::array<double, 3>{500, 101, 600}));
    // one point loads a step later: answered then, the others not read again
    w.shroud_asked.clear();
    int calls = 0;
    w.shroud = [&calls](double x, double, double) {
        ++calls;
        if (x == 503 && calls < 7) {
            g::Shroud s;
            s.state = g::Shroud::State::Later;
            return s;
        }
        return x == 503 ? sample(0.1f, 2, 0.9f, 0, 2) : sample(1, 0, 0, 0, 2);
    };
    g::Search late(500, 600, clock_ms);
    CHECK(run(late, w, &a) == std::make_pair(true, 3) && a.fog == EMF_FOG_DANGEROUS && calls == 7);
    // a point that never loads: after 5 s the fog is unknown (nothing deadly read); a backward clock step does not wrap
    w.shroud = [](double x, double, double) {
        if (x == 497) return g::Shroud{g::Shroud::State::Later, 0, {}};
        return sample(1, 0, 0, 0, 2);
    };
    g::Search back(500, 600, 1000);
    const g::Deps dback = w.deps();
    CHECK(!back.step(dback, 1000, &a));
    CHECK(!back.step(dback, 1100, &a));  // enters fog_phase_ with fog_start_ = 1100
    CHECK(!back.step(dback, 1050, &a));  // now_ms < fog_start_: must not underflow and expire
    g::Search never(500, 600, clock_ms);
    const auto [done, steps] = run(never, w, &a);
    CHECK(done && a.status == EMF_GROUND_OK && a.fog == EMF_FOG_UNKNOWN && steps >= 2 + 50 && steps <= 2 + 51);
    // ... unless what was read is deadly: at the 5 s mark the answer is deadly, not unknown
    w.shroud = [](double x, double, double) {
        if (x == 497) return g::Shroud{g::Shroud::State::Later, 0, {}};
        return x == 503 ? sample(0, 5, 1, 0, 1) : sample(1, 0, 0, 0, 1);
    };
    g::Search deadly(500, 600, clock_ms);
    CHECK(run(deadly, w, &a).first && a.fog == EMF_FOG_DEATH && a.deadly == 1);
    // not readable here: unknown at once, the ground's answer kept
    w.shroud = [](double, double, double) { return g::Shroud{}; };
    g::Search off(500, 600, clock_ms);
    CHECK(run(off, w, &a) == std::make_pair(true, 2) && a.status == EMF_GROUND_OK && a.y == 100 && a.fog == EMF_FOG_UNKNOWN && a.deadly == 0);
    // on a lake: read at the surface and at the bed (twelve points)
    w.shroud_asked.clear();
    w.shroud = [](double, double, double) { return sample(1, 0, 0, 0, 1); };
    w.water = {true, true, true, 4.5};
    g::Search lake(500, 600, clock_ms);
    CHECK(run(lake, w, &a) == std::make_pair(true, 2) && a.water && a.water_y == 105 && a.fog == EMF_FOG_NONE);
    CHECK(w.shroud_asked.size() == 12 && w.shroud_asked[0][1] == 106 && w.shroud_asked[6][1] == 101);
}

// ---- the production adapter on fake services ----------------------------------------------------------------------
static uintptr_t server = 0x1000;
static thread_local bool tick_thread = true;
static int wrong_thread_worlds = 0;
static KilnResult session_rc = KILN_OK;
static uint32_t session_id = 1;
static bool publish_queries = true;
static World fw;
static int owned_rays = 0;
static KilnOwner ray_owner = 0;
static KilnQueriesApi queries;
static KilnBuildApi build;
static int ready_calls = 0;
static KilnResult KILN_CALL ray_by(KilnOwner owner, const KilnQueryRayRequest* req, KilnQueryRayResult* out) {
    CHECK(tick_thread);
    ++owned_rays;
    ray_owner = owner;
    CHECK(req->size == sizeof *req && out->size == sizeof *out && req->realm == 0 && req->from.x == req->to.x &&
          req->from.z == req->to.z);
    const g::Ray r = fw.ray(req->from.x, req->from.z, req->from.y, req->to.y);
    out->ok = r.ok;
    static std::string reason;
    reason = r.reason;
    out->reason = {reason.data(), reason.size()};
    out->hit = r.hit;
    out->position = {req->from.x, r.y, req->from.z};
    out->distance = r.distance;
    return KILN_OK;
}
static KilnResult KILN_CALL ray_plain(const KilnQueryRayRequest* req, KilnQueryRayResult* out) { return ray_by(0, req, out); }
static KilnResult KILN_CALL water(KilnOwner, const KilnQueryWaterRequest* req, KilnQueryWaterResult* out) {
    CHECK(tick_thread);
    CHECK(req->size == sizeof *req && out->size == sizeof *out && req->max_rise >= 0);
    fw.water_at = req->at.y;
    if (std::isfinite(fw.water_surface)) {
        const auto level = kq::water_level(req->max_rise, [&](double rise) {
            return kq::water_fixed(req->at.y + rise) < kq::water_fixed(fw.water_surface) ? 1 : 0;
        });
        out->ok = 1;
        out->wet = level.wet;
        out->surface = level.surface;
        out->depth = level.depth;
        return KILN_OK;
    }
    out->ok = fw.water.known;
    out->wet = fw.water.wet;
    out->surface = fw.water.surface;
    out->depth = fw.water.depth;
    return KILN_OK;
}
// kiln#142 G2: playable_bounds (box 0 as the game set it) and shroud_sample (the game's sample)
static KilnQueryPlayableBounds fake_box{};
static KilnResult bounds_rc = KILN_OK;
static int box_calls = 0;
static KilnResult KILN_CALL playable_bounds(KilnQueryPlayableBounds* out) {
    ++box_calls;
    CHECK(out->size == sizeof *out);
    const uint32_t size = out->size;
    *out = fake_box;
    out->size = size;
    return bounds_rc;
}
static int shroud_calls = 0;
static KilnOwner shroud_owner = 0;
static KilnResult shroud_rc = KILN_OK;
static std::string shroud_reason;
static bool shroud_loaded = true;
static float shroud_w0 = 1;
static KilnResult KILN_CALL shroud_sample(KilnOwner owner, const KilnQueryShroudRequest* req, KilnQueryShroudResult* out) {
    CHECK(tick_thread);
    CHECK(req->size == sizeof *req && out->size == sizeof *out && req->reserved == 0);
    ++shroud_calls;
    shroud_owner = owner;
    out->ok = shroud_reason.empty() && shroud_rc == KILN_OK;
    out->reason = {shroud_reason.data(), shroud_reason.size()};
    out->loaded = shroud_loaded;
    out->progress = 2;
    for (float& w : out->weights) w = 0;
    out->weights[0] = shroud_w0;
    out->weights[5] = 1 - shroud_w0;  // fog level 4: deadly at progress 2
    return shroud_rc;
}
static KilnResult KILN_CALL grid(KilnBuildGrid* out) {
    CHECK(tick_thread);
    CHECK(out->size == sizeof *out);
    out->cell_size = 0.5;
    out->origin = {-1000, -512, -1000};
    return KILN_OK;
}
static KilnResult KILN_CALL ready(const int32_t o[3], const uint32_t d[3]) {
    CHECK(tick_thread);
    ++ready_calls;
    for (int i = 0; i < 3; ++i) CHECK(d[i] >= 1 && d[i] <= 4096);
    CHECK(o[1] <= std::floor((g::kMinHeight + 512) / 0.5) && o[1] + int64_t(d[1]) >= std::floor((g::kFromHeight + 512) / 0.5));
    return fw.loaded ? KILN_OK : KILN_ERR_UNAVAILABLE;
}
static uintptr_t KILN_CALL world(uint32_t kind) {
    if (!tick_thread) { ++wrong_thread_worlds; return 0; }
    return kind == KILN_WORLD_SERVER ? server : 0;
}
static KilnResult KILN_CALL session(KilnSessionInfo* out) {
    CHECK(out->size == sizeof *out);
    out->worlds[KILN_WORLD_SERVER] = server;
    out->sessions[KILN_WORLD_SERVER] = session_id;
    return session_rc;
}
static bool KILN_CALL on_tick() { return tick_thread; }
static const void* KILN_CALL service(KilnStr name, uint32_t) {
    return publish_queries && std::string(name.ptr, name.len) == KILN_QUERIES_SERVICE ? &queries : nullptr;
}
static EmfWorld* W() { return reinterpret_cast<EmfWorld*>(server); }

struct Got {
    EmfWorld* world;
    EmfGround g;
    std::string why;
    bool world_cb;
};
static std::vector<Got> got;
static void on_ground(EmfWorld* w, const EmfGround* gr, void* user) {
    CHECK(user == &got && gr && gr->size == sizeof(EmfGround) && gr->why);
    got.push_back({w, *gr, gr->why ? gr->why : "", t_ctx.world_cb && t_ctx.mod == &mod});
}

struct Completion {
    int calls = 0;
    uint32_t status = EMF_GROUND_FAILED;
    EmfWorld* world = nullptr;
    bool world_cb = false;
    double x = 0, z = 0;
    std::string why;
    std::function<void()> hook;
};
static void complete(EmfWorld* w, const EmfGround* gr, void* user) {
    auto& c = *static_cast<Completion*>(user);
    ++c.calls;
    c.status = gr->status;
    c.world = w;
    c.world_cb = t_ctx.world_cb;
    c.x = gr->x;
    c.z = gr->z;
    c.why = gr->why;
    if (c.hook) c.hook();
}

static void test_lifecycle(const EmfApi& t) {
    fw = World{};
    fw.solid = {{-300, 100}};
    // STARTED can replace a world without STOPPING (kiln_api.h: lifecycle is optional); its address may be reused.
    Completion old, next;
    CHECK(t.ground_at(W(), 20, 30, &complete, &old));
    ground_after_step(W(), EMF_WORLD_SERVER);  // the first world's candidate
    ++session_id;
    ground_world_started();
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(old.calls == 1 && old.status == EMF_GROUND_FAILED && old.why == "the world changed" && !old.world_cb);
    CHECK(t.ground_at(W(), 20, 30, &complete, &next));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(next.calls == 1 && next.status == EMF_GROUND_OK && next.world_cb && old.calls == 1);

    // A different address also cancels the old request without granting access to the dead world in its context.
    Completion moved;
    const uintptr_t previous = server;
    CHECK(t.ground_at(W(), 20, 30, &complete, &moved));
    server += 0x1000;
    ++session_id;
    ground_world_started();
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(moved.calls == 1 && moved.status == EMF_GROUND_FAILED && moved.world == reinterpret_cast<EmfWorld*>(previous) &&
          moved.why == "the world changed" && !moved.world_cb);

    // Results already moved out of pending must still observe a stop/start during the first callback in a batch.
    Completion first, second;
    first.hook = [] { ground_world_stopping(); ++session_id; ground_world_started(); };
    CHECK(t.ground_at(W(), 40, 50, &complete, &first));
    CHECK(t.ground_at(W(), 40, 50, &complete, &second));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(first.calls == 1 && first.status == EMF_GROUND_OK && first.world_cb);
    CHECK(second.calls == 1 && second.status == EMF_GROUND_FAILED && second.why == "the world changed" && !second.world_cb);

    // Unload drops the rest of a detached completion batch, not only searches that are still in pending.
    Completion unloading, dropped;
    unloading.hook = [] { ground_shutdown(); };
    CHECK(t.ground_at(W(), 40, 50, &complete, &unloading));
    CHECK(t.ground_at(W(), 40, 50, &complete, &dropped));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(unloading.calls == 1 && dropped.calls == 0);
    ground_world_started();
    server = previous;
    ++session_id;
    ground_world_started();
}

static void test_adapter() {
    KilnApi api{};
    api.world = &world;
    api.on_tick_thread = &on_tick;
    api.service = &service;
    api.session = &session;
    g_api = &api;
    queries.header = {sizeof queries, KILN_QUERIES_VERSION};
    queries.ray_voxels = &ray_plain;
    queries.ray_voxels_by = &ray_by;
    queries.water = &water;
    build.header = {sizeof build, 1};
    build.grid = &grid;
    build.ready = &ready;
    S.build = &build;
    mod.owner = 900;

    EmfApi t{};
    fill_v40(&t);
    fill_ground(&t);
    CHECK(t.ground_at != nullptr);
    fw = World{};
    fw.solid = {{-300, 100}};
    // refused at once: not the server world, outside the world, no callback
    CHECK(!t.ground_at(reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}), 1, 1, &on_ground, &got));
    CHECK(!t.ground_at(W(), -5, 1, &on_ground, &got) && last_why == "that spot is outside the world");
    CHECK(!t.ground_at(W(), 1, 1, nullptr, &got));
    CHECK(!t.ground_at(nullptr, 1, 1, &on_ground, &got));
    // Teleports' "Teleport here": the ground in two steps, through the mod's own ray budget
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_CLIENT);  // another world's step: nothing
    CHECK(owned_rays == 0 && got.empty());
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(owned_rays > 0 && ray_owner == 900 && got.empty());
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1);
    if (!got.empty()) {
        const Got& r = got[0];
        CHECK(r.world == W() && r.world_cb && r.g.status == EMF_GROUND_OK && r.g.x == 4000 && r.g.z == 5000 && r.g.y == 100);
        CHECK(r.why.empty() && r.g.fog == EMF_FOG_UNKNOWN && r.g.deadly == 0 && r.g.water == 0 && r.g.hop_y == 0);
    }
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1);  // once
    // Any-thread admission must use session(), not the tick-only world() accessor. No ray/build call on the worker.
    got.clear();
    const int rays_before_worker = owned_rays, loads_before_worker = ready_calls;
    bool accepted_worker = false;
    std::thread worker([&] {
        tick_thread = false;
        accepted_worker = t.ground_at(W(), 50, 60, &on_ground, &got);
    });
    worker.join();
    CHECK(accepted_worker && wrong_thread_worlds == 0);
    CHECK(owned_rays == rays_before_worker && ready_calls == loads_before_worker && got.empty());
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].world_cb && got[0].g.status == EMF_GROUND_OK);
    // A failed snapshot is not evidence of a live server, even if the output holds its old pointer.
    session_rc = KILN_ERR_UNAVAILABLE;
    CHECK(!t.ground_at(W(), 1, 1, &on_ground, &got));
    session_rc = KILN_OK;
    // No waiting limit: 200 searches share 64 rays per step, with distinct user identities and one answer each.
    got.clear();
    std::vector<Completion> many(200);
    for (int i = 0; i < 200; ++i) CHECK(t.ground_at(W(), 10 + i, 10, &complete, &many[i]));
    int completed = 0, steps = 0;
    for (; steps < 200 && completed < 200; ++steps) {
        clock_ms += 50;
        fw.budget = 64;
        ground_after_step(W(), EMF_WORLD_SERVER);
        completed = 0;
        for (const auto& c : many) completed += c.calls;
    }
    CHECK(completed == 200 && steps > 2 && steps < 200);
    for (int i = 0; i < 200; ++i)
        CHECK(many[i].calls == 1 && many[i].status == EMF_GROUND_OK && many[i].world_cb && many[i].x == 10 + i && many[i].z == 10);
    fw.budget = 1 << 30;
    // a column not loaded: kiln.build is asked for its tiles
    got.clear();
    fw.loaded = false;
    ready_calls = 0;
    CHECK(t.ground_at(W(), 70, 70, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(ready_calls >= 1 && got.empty());
    fw.loaded = true;
    for (int i = 0; i < 4 && got.empty(); ++i) ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK && got[0].g.y == 100);
    // water through kiln.queries water
    got.clear();
    fw.water = {true, true, true, 4.5};
    CHECK(t.ground_at(W(), 80, 80, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.water == 1 && got[0].g.water_y == 105 && got[0].g.y == 100 && fw.water_at == 100.5);
    fw.water = {};
    // The native sampler returns the last wet bound, up to 1/64 m below the actual surface. EMF's inclusive 1 m
    // threshold must not misclassify a 1 m lake as dry, nor round a just-shallower pond up to it.
    for (double depth : {1.0, 0.999, 0.99, 64.0, 64.01}) {
        got.clear();
        fw.water_surface = 100 + depth;
        CHECK(t.ground_at(W(), 80, 80, &on_ground, &got));
        ground_after_step(W(), EMF_WORLD_SERVER);
        ground_after_step(W(), EMF_WORLD_SERVER);
        const bool lake = depth >= 1 && depth <= 64;
        CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK && (got[0].g.water != 0) == lake);
        if (lake && !got.empty()) CHECK(std::fabs(got[0].g.water_y - fw.water_surface) <= 1.0 / 64);
    }
    fw.water_surface = NAN;
    // the server world stops: what waits is answered (FAILED, "the world changed")
    got.clear();
    CHECK(t.ground_at(W(), 90, 90, &on_ground, &got));
    ground_world_stopping();
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_FAILED && got[0].why == "the world changed" && !got[0].world_cb);
    CHECK(!t.ground_at(W(), 90, 90, &on_ground, &got));  // until the next world starts
    ground_world_started();
    CHECK(t.ground_at(W(), 90, 90, &on_ground, &got));
    ground_shutdown();  // no callback during unload
    CHECK(got.size() == 1);
    ground_world_started();
    test_lifecycle(t);
    // without kiln.queries: refused at once, said once as unsupported
    publish_queries = false;
    const int before = unsupported_calls;
    CHECK(!t.ground_at(W(), 1, 1, &on_ground, &got) && unsupported_calls == before + 1);
    publish_queries = true;
}

// kiln#142 G2 through the adapter: playable_bounds at the request, shroud_sample at the landing, an older kiln.queries.
static void test_adapter_g2() {
    static KilnApi api{};
    api.world = &world;
    api.on_tick_thread = &on_tick;
    api.service = &service;
    api.session = &session;
    g_api = &api;
    EmfApi t{};
    fill_v40(&t);
    fill_ground(&t);
    fw = World{};
    fw.solid = {{-300, 100}};
    queries.playable_bounds = &playable_bounds;
    queries.shroud_sample = &shroud_sample;
    fake_box = {};
    fake_box.size = sizeof fake_box;
    fake_box.ok = 1;
    fake_box.min = {0, -64, 0};
    fake_box.max = {10240, 960, 10240};
    // inside the box's sides: taken
    got.clear();
    CHECK(t.ground_at(W(), 5, 1, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK);
    // outside them: refused at once, as EMF
    fake_box.min = {100, -64, 100};
    const int calls = box_calls;
    CHECK(!t.ground_at(W(), 50, 5000, &on_ground, &got) && last_why == "that spot is outside the playable area" && box_calls == calls + 1);
    // a non-server world or a stopping world is refused before reading playable_bounds
    const int before_wrong_world = box_calls;
    CHECK(!t.ground_at(reinterpret_cast<EmfWorld*>(0x2000), 50, 5000, &on_ground, &got) &&
          last_why.find("not the server world") != std::string::npos && box_calls == before_wrong_world);
    ground_world_stopping();
    CHECK(!t.ground_at(W(), 50, 5000, &on_ground, &got) && last_why == "the server world is closing" && box_calls == before_wrong_world);
    ground_world_started();
    // inside: the ground, then the shroud at its six points through the mod's owner (clear here)
    got.clear();
    shroud_calls = 0;
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK && got[0].g.fog == EMF_FOG_NONE && got[0].g.deadly == 0);
    CHECK(shroud_calls == 6 && shroud_owner == 900);
    // deadly fog at the landing
    got.clear();
    shroud_w0 = 0;
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.fog == EMF_FOG_DEATH && got[0].g.deadly == 1);
    shroud_w0 = 1;
    // not loaded yet: asked again each step; it loads: answered
    got.clear();
    shroud_loaded = false;
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    for (int i = 0; i < 5; ++i) ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.empty());
    shroud_loaded = true;
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.fog == EMF_FOG_NONE);
    // the mod's frame budget spent: later, not unknown
    got.clear();
    shroud_reason = "FrameBudget";
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.empty());
    shroud_reason.clear();
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.fog == EMF_FOG_NONE);
    // no fog in this world, or the feature off: unknown at once
    for (const char* why : {"NoFog", ""}) {
        got.clear();
        shroud_reason = why;
        shroud_rc = *why ? KILN_OK : KILN_ERR_UNAVAILABLE;
        CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
        ground_after_step(W(), EMF_WORLD_SERVER);
        ground_after_step(W(), EMF_WORLD_SERVER);
        CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK && got[0].g.fog == EMF_FOG_UNKNOWN);
    }
    shroud_reason.clear();
    shroud_rc = KILN_OK;
    // the box over the ground: out of reach after 20 s
    got.clear();
    fake_box.min = {0, -64, 0};
    fake_box.max = {10240, 103, 10240};
    CHECK(t.ground_at(W(), 4000, 5000, &on_ground, &got));
    for (int i = 0; i < 250 && got.empty(); ++i) {
        clock_ms += 100;
        ground_after_step(W(), EMF_WORLD_SERVER);
    }
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_FAILED && got[0].why == "the ground there is out of reach");
    // the box not set yet (or playable_bounds off): neither check, as before G2
    got.clear();
    fake_box.ok = 0;
    CHECK(t.ground_at(W(), 50, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK);
    // an older kiln.queries (160 bytes, before G2): neither slot is read
    got.clear();
    fake_box.ok = 1;
    fake_box.max = {10240, 960, 10240};
    queries.header.size = offsetof(KilnQueriesApi, playable_bounds);
    box_calls = shroud_calls = 0;
    CHECK(t.ground_at(W(), 50, 5000, &on_ground, &got));
    ground_after_step(W(), EMF_WORLD_SERVER);
    ground_after_step(W(), EMF_WORLD_SERVER);
    CHECK(got.size() == 1 && got[0].g.status == EMF_GROUND_OK && got[0].g.fog == EMF_FOG_UNKNOWN && box_calls == 0 && shroud_calls == 0);
    queries.header.size = sizeof queries;
    queries.playable_bounds = nullptr;
    queries.shroud_sample = nullptr;
}

int main() {
    test_spot();
    test_flat();
    test_step_up();
    test_water();
    test_nothing();
    test_loading();
    test_budget();
    test_refused_and_moving();
    test_limits();
    test_fog_check();
    test_box_top();
    test_shroud();
    test_adapter();
    test_adapter_g2();
    std::printf("ground_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
