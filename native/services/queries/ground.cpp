// SPDX-License-Identifier: MIT
// gate: binder worldState (kiln.queries playable_bounds and shroud_sample, kiln#142 G2: the game's reset-box setter observed, and the game's shroud sampler called between steps on the tick thread)
// kiln.queries playable_bounds and shroud_sample (services/kiln_queries.h "the playable area and the shroud",
// kiln#142 G2): two read-only answers for kiln-emf's ground_at. The sites are EMF's (matenm and the EMF contributors,
// MIT; EMF 0.6.23 src/core/ground_glue.cpp; sigdb/symbols/server.d/queries-ground.json).
//
// playable_bounds: the game's setter of the scene's reset boxes, ResetBoundsSet(manager, source), is hooked as an
// observer (arguments, result and flow are the game's); after the game's own set, box 0 is copied from the source,
// keen::SceneResetPlayersOutOfBounds, at the fields kiln.types names on this build, once they agree with the setter's
// own reads (sigdb queries/bounds.world_min, queries/bounds.world_max). The copy is kept until the server world stops.
// EMF reads the same box from the manager's list after the set; Kiln reads it from the reflected source instead, so no
// field of the manager is needed.
//
// shroud_sample: the game's FogSample(answer, FogQuery*, const i64 position[3]) on the server world's FogQuery
// singleton, asked on the tick thread between steps (as the voxel ray), after the query's fog world and voxel mapping
// were checked at the offsets FogSample reads them (sigdb queries/fog.world, queries/fog.mapping). The answer's
// not-loaded byte (+0, pinned by @queries/FogSample.unloaded) and its 18 weights (queries/fog.weights) are given as the
// game wrote them, with the world's progress level (kiln.types keen::ecs::ServerProgressSystem.progressLevel). A fault
// or a query that is not what the captures say turns the feature off for the process.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>

#include "ground_core.h"
#include "internal.h"
#include "kiln_game_enum.hpp"
#include "kiln_hook.hpp"
#include "seh.h"

namespace kq {
namespace {

#define KQG_STR(s) KilnStr{s, sizeof(s) - 1}
constexpr char kBoundsFeature[] = "queries.playable_bounds";
constexpr char kShroudFeature[] = "queries.shroud";
constexpr char kSource[] = "keen::SceneResetPlayersOutOfBounds";
constexpr char kPosition[] = "keen::WorldPosition";
constexpr char kProgress[] = "keen::ecs::ServerProgressSystem";
// Kiln's own copy of the setter's source, on the stack; the reflected size is checked against it.
constexpr size_t kSourceScratch = 256;

void report(const char* feature, uint32_t state, uint32_t reason, const char* why) {
    if (!g_caps || !g_caps->report) return;
    g_caps->report(g_owner, KilnStr{feature, std::strlen(feature)}, state, reason, KilnStr{why, std::strlen(why)});
}

bool constant(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }

// ---- playable_bounds ------------------------------------------------------------------------------------------------

using SetterFn = void* (*)(void* manager, const void* source, void* a, void* b);

uintptr_t g_setter = 0;
int64_t g_captured_min = -1, g_captured_max = -1;
BoundsLayout g_bounds;
kiln::RawHook g_setter_hook;
const char* g_bounds_off_why = nullptr;  // why it is off from the start (boot, on_ready)
std::atomic<bool> g_bounds_on{false};    // latched off: never back on in this process

std::mutex g_box_mutex;
Box g_box;               // g_box_mutex
bool g_box_set = false;  // g_box_mutex
uint32_t g_box_sets = 0; // g_box_mutex

void bounds_off(const char* why) {
    if (!g_bounds_on.exchange(false)) return;
    logf(KILN_LOG_ERROR, "queries: %s: %s is off for this process", why, kBoundsFeature);
    report(kBoundsFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
}

// The game's set, done: box 0 copied from its source.
void note_source(const void* source) {
    alignas(16) unsigned char copy[kSourceScratch];
    if (!seh_copy(reinterpret_cast<uintptr_t>(source), copy, static_cast<size_t>(g_bounds.source_bytes))) {
        bounds_off("reading the reset-box setter's source faulted");
        return;
    }
    const Box box = box_from_source(copy, g_bounds);
    std::lock_guard lock(g_box_mutex);
    g_box = box;
    g_box_set = true;
    if (g_box_sets != UINT32_MAX) ++g_box_sets;
}

// The scene's reset-box setter: the game's own, then noted.
void* hk_setter(void* manager, const void* source, void* a, void* b) {
    void* r = g_setter_hook.original<SetterFn>()(manager, source, a, b);
    if (source && g_bounds_on.load(std::memory_order_acquire)) note_source(source);
    return r;
}

// kiln.types' layout of the setter's source on this build. False: *why says what is missing.
bool reflect_bounds(const KilnTypesApi* t, const char** why) {
    BoundsLayout l;
    uint32_t min_bytes = 0, max_bytes = 0, mh_bytes = 0, mv_bytes = 0, x_bytes = 0, y_bytes = 0, z_bytes = 0;
    l.source_bytes = kiln::game_enum::type_size(t, kSource);
    if (!t || !l.source_bytes || !kiln::game_enum::field(t, kSource, "worldMin", &l.world_min, &min_bytes) ||
        !kiln::game_enum::field(t, kSource, "worldMax", &l.world_max, &max_bytes) ||
        !kiln::game_enum::field(t, kSource, "marginHorizontal", &l.margin_h, &mh_bytes) ||
        !kiln::game_enum::field(t, kSource, "marginVertical", &l.margin_v, &mv_bytes) ||
        !kiln::game_enum::field(t, kPosition, "x", &l.x, &x_bytes) || !kiln::game_enum::field(t, kPosition, "y", &l.y, &y_bytes) ||
        !kiln::game_enum::field(t, kPosition, "z", &l.z, &z_bytes))
        return *why = "kiln.types does not describe keen::SceneResetPlayersOutOfBounds and keen::WorldPosition on this build", false;
    if (min_bytes != max_bytes || mh_bytes != mv_bytes || x_bytes != y_bytes || x_bytes != z_bytes)
        return *why = "keen::SceneResetPlayersOutOfBounds' fields are not the shapes Kiln copies", false;
    l.position_bytes = min_bytes;
    l.margin_bytes = mh_bytes;
    l.coord_bytes = x_bytes;
    if (!bounds_layout_ok(l, g_captured_min, g_captured_max))
        return *why = "the reset-box setter reads its source at other offsets than kiln.types' keen::SceneResetPlayersOutOfBounds", false;
    if (l.source_bytes > kSourceScratch) return *why = "keen::SceneResetPlayersOutOfBounds is larger than Kiln's copy of it", false;
    g_bounds = l;
    return true;
}

// ---- shroud_sample --------------------------------------------------------------------------------------------------

uintptr_t g_fog_sample = 0;
FogLayout g_fog;
uint64_t g_progress_at = 0;
const char* g_shroud_off_why = nullptr;
std::atomic<bool> g_shroud_on{false};  // latched off: never back on in this process

void shroud_off(const char* why) {
    if (!g_shroud_on.exchange(false)) return;
    logf(KILN_LOG_ERROR, "queries: %s: %s is off for this process", why, kShroudFeature);
    report(kShroudFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
}

// The first of `names` the server world has as a singleton (the game registers some under more than one spelling).
uintptr_t singleton(uintptr_t world, std::initializer_list<const char*> names) {
    for (const char* n : names)
        if (const uintptr_t p = g_api->singleton(world, KilnStr{n, std::strlen(n)})) return p;
    return 0;
}

KilnResult refuse(KilnQueryShroudResult* out, KilnStr reason) {
    out->ok = 0;
    out->reason = reason;
    return KILN_OK;
}

}  // namespace

void ground_resolve() {
    g_bounds_off_why = nullptr;
    g_bounds_on.store(false, std::memory_order_release);
    if (!g_api->feature || !g_api->feature(KQG_STR(kBoundsFeature))) {
        g_bounds_off_why = "the feature did not resolve on this game build";
    } else if (g_api->symbol(KQG_STR("queries/ResetBoundsSet"), &g_setter) != KILN_OK || !g_setter) {
        g_bounds_off_why = "the reset-box setter's symbol is missing";
    } else if (!constant("queries/bounds.world_min", &g_captured_min) || !constant("queries/bounds.world_max", &g_captured_max)) {
        g_bounds_off_why = "a constant of queries.playable_bounds is missing";
    }
    if (g_bounds_off_why) logf(KILN_LOG_WARN, "queries: %s: playable_bounds is unavailable", g_bounds_off_why);

    g_shroud_off_why = nullptr;
    g_shroud_on.store(false, std::memory_order_release);
    if (!g_api->feature || !g_api->feature(KQG_STR(kShroudFeature))) {
        g_shroud_off_why = "the feature did not resolve on this game build";
    } else if (g_api->symbol(KQG_STR("queries/FogSample"), &g_fog_sample) != KILN_OK || !g_fog_sample) {
        g_shroud_off_why = "the shroud sampler's symbol is missing";
    } else if (!constant("queries/fog.world", &g_fog.world) || !constant("queries/fog.mapping", &g_fog.mapping) ||
               !constant("queries/fog.weights", &g_fog.weights) || !constant("queries/fog.out_tail", &g_fog.tail)) {
        g_shroud_off_why = "a constant of queries.shroud is missing";
    } else if (!fog_layout_ok(g_fog)) {
        g_shroud_off_why = "the captured FogSample layout is not a query and an answer of 18 weights";
    }
    if (g_shroud_off_why) logf(KILN_LOG_WARN, "queries: %s: shroud_sample is unavailable", g_shroud_off_why);
}

// on_ready: kiln.types is there from now on. The setter's hook (an observer) goes in once the reflection agrees with it.
void ground_ready() {
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (g_bounds_off_why) {
        if (g_api->feature && g_api->feature(KQG_STR(kBoundsFeature)))
            report(kBoundsFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, g_bounds_off_why);
    } else {
        const char* why = nullptr;
        if (!reflect_bounds(t, &why)) {
            g_bounds_off_why = why;
            logf(KILN_LOG_WARN, "queries: %s: playable_bounds is unavailable", why);
            report(kBoundsFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
        } else {
            g_bounds_on.store(true, std::memory_order_release);  // before the hook: a set right after it is noted
            if (!g_setter_hook.install(g_api, g_owner, g_setter, reinterpret_cast<void*>(&hk_setter), "queries/ResetBoundsSet")) {
                g_bounds_on.store(false, std::memory_order_release);
                g_bounds_off_why = "the reset-box setter's hook did not go in";
                logf(KILN_LOG_ERROR, "queries: queries/ResetBoundsSet: %s; playable_bounds is unavailable",
                     g_setter_hook.error() ? g_setter_hook.error() : "not hooked");
                report(kBoundsFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, g_bounds_off_why);
            } else {
                logf(KILN_LOG_INFO, "queries: playable_bounds on (box 0 copied from the reset-box setter's source; worldMin +%llu, worldMax +%llu)",
                     static_cast<unsigned long long>(g_bounds.world_min), static_cast<unsigned long long>(g_bounds.world_max));
            }
        }
    }
    if (g_shroud_off_why) {
        if (g_api->feature && g_api->feature(KQG_STR(kShroudFeature)))
            report(kShroudFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, g_shroud_off_why);
    } else {
        uint32_t bytes = 0;
        if (!kiln::game_enum::field(t, kProgress, "progressLevel", &g_progress_at, &bytes) || bytes != sizeof(uint32_t)) {
            g_shroud_off_why = "kiln.types does not describe keen::ecs::ServerProgressSystem.progressLevel as a u32 on this build";
            logf(KILN_LOG_WARN, "queries: %s: shroud_sample is unavailable", g_shroud_off_why);
            report(kShroudFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, g_shroud_off_why);
        } else {
            g_shroud_on.store(true, std::memory_order_release);
            logf(KILN_LOG_INFO, "queries: shroud_sample on (the game's FogSample; query +%lld/+%lld, 18 weights at +%lld)",
                 static_cast<long long>(g_fog.world), static_cast<long long>(g_fog.mapping), static_cast<long long>(g_fog.weights));
        }
    }
}

void ground_world_closed() {
    std::lock_guard lock(g_box_mutex);
    g_box_set = false;  // the next world's scene sets its own
}

KilnResult KILN_CALL t_playable_bounds(KilnQueryPlayableBounds* out) {
    if (!out || out->size < sizeof(KilnQueryPlayableBounds)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof(KilnQueryPlayableBounds));
    out->size = size;
    out->reason = KilnStr{"", 0};
    if (!g_bounds_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    KilnSessionInfo s{};
    s.size = sizeof s;
    if (g_api->session(&s) != KILN_OK || !s.worlds[KILN_WORLD_SERVER]) return out->reason = KQG_STR("WorldNotReady"), KILN_OK;
    std::lock_guard lock(g_box_mutex);
    out->sets = g_box_sets;
    if (!g_box_set) return out->reason = KQG_STR("NotSet"), KILN_OK;
    out->ok = 1;
    out->min = KilnVec3{g_box.min[0], g_box.min[1], g_box.min[2]};
    out->max = KilnVec3{g_box.max[0], g_box.max[1], g_box.max[2]};
    out->margin_horizontal = g_box.margin_h;
    out->margin_vertical = g_box.margin_v;
    return KILN_OK;
}

KilnResult KILN_CALL t_shroud_sample(KilnOwner owner, const KilnQueryShroudRequest* req, KilnQueryShroudResult* out) {
    if (!out || out->size < sizeof(KilnQueryShroudResult)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof(KilnQueryShroudResult));
    out->size = size;
    out->reason = KilnStr{"", 0};
    if (!valid_shroud_request(req)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    // on the world's thread too: inside a program's update or a wrap stage the world is mid-step (internal.h)
    if (in_program()) return out->reason = KQG_STR(kInsideProgram), KILN_ERR_WRONG_THREAD;
    if (!g_shroud_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    const Clock c = now();
    if (!world_ready(c)) return refuse(out, KQG_STR("WorldNotReady"));
    const uintptr_t world = g_api->server_world();
    if (!world) return refuse(out, KQG_STR("WorldNotReady"));
    const uintptr_t query = singleton(world, {"FogQuery", "keen::FogQuery"});
    const uintptr_t mapping = singleton(world, {"FogVoxelMapping", "keen::FogVoxelMapping"});
    const uintptr_t progress = singleton(world, {"ServerProgressSystem", "keen::ecs::ServerProgressSystem", "ecs::ServerProgressSystem"});
    if (!query || !mapping || !progress) return refuse(out, KQG_STR("NoFog"));
    uintptr_t fog_world = 0, query_mapping = 0;
    uint32_t level = 0;
    if (!seh_copy(query + static_cast<uintptr_t>(g_fog.world), &fog_world, sizeof fog_world) ||
        !seh_copy(query + static_cast<uintptr_t>(g_fog.mapping), &query_mapping, sizeof query_mapping) ||
        !seh_copy(progress + static_cast<uintptr_t>(g_progress_at), &level, sizeof level)) {
        shroud_off("reading the server world's FogQuery or progress faulted");
        return KILN_ERR_UNAVAILABLE;
    }
    if (!fog_world) return refuse(out, KQG_STR("NoFog"));  // no fog world yet
    if (query_mapping != mapping) {
        shroud_off("the FogQuery's voxel mapping is not the world's FogVoxelMapping (the captured layout does not describe it)");
        return KILN_ERR_UNAVAILABLE;
    }
    if (!frame_charge(owner, 1)) return refuse(out, KQG_STR("FrameBudget"));
    alignas(16) unsigned char answer[kFogAnswerBytes] = {};
    alignas(16) const int64_t position[3] = {water_fixed(req->at.x), water_fixed(req->at.y), water_fixed(req->at.z)};
    unsigned long code = 0;
    if (!seh_fog(g_fog_sample, answer, reinterpret_cast<const void*>(query), position, &code)) {
        char why[96];
        std::snprintf(why, sizeof why, "the game's shroud sampler faulted (0x%08lx)", code);
        shroud_off(why);
        return KILN_ERR_UNAVAILABLE;
    }
    out->ok = 1;
    out->progress = level;
    out->loaded = answer[0] == 0 ? 1u : 0u;  // the not-loaded byte at +0 (pinned by @queries/FogSample.unloaded)
    if (out->loaded) std::memcpy(out->weights, answer + g_fog.weights, sizeof out->weights);
    return KILN_OK;
}

}  // namespace kq
