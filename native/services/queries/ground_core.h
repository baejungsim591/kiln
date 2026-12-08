// SPDX-License-Identifier: MIT
// kiln.queries playable_bounds and shroud_sample without the game (ground.cpp asks the game; tests/ground_test.cpp runs
// this on the host): the request's checks, the layouts sigdb and kiln.types give, checked before they are used, and box
// 0 converted from a copy of the setter's source. The sites are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.23
// src/core/ground_glue.cpp; sigdb/symbols/server.d/queries-ground.json). Kiln gives the game's numbers: whether a
// box is a sane playable area and what a sample's weights mean are its caller's (kiln-emf's ground_model.h).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "services/kiln_queries.h"
#include "water_core.h"  // water_coord, water_fixed: the game's 32.32 fixed point

namespace kq {

// Kiln's scratch for FogSample's answer, 16-byte aligned. Not a game value: what the game writes into it is checked
// against sigdb's captures first (fog_layout_ok).
constexpr size_t kFogAnswerBytes = 128;

// What sigdb captured of FogSample (queries/fog.*), as the game reads and writes them.
struct FogLayout {
    int64_t world = -1;    // query + world: the fog world, the first thing FogSample reads of its query
    int64_t mapping = -1;  // query + mapping: the fog's voxel mapping
    int64_t weights = -1;  // answer + weights: the first of the 18 weights
    int64_t tail = -1;     // answer + tail: the last qword FogSample clears when the fog is not loaded
};

// The captures describe what Kiln hands the game and reads back: two different pointer fields of the query, and an
// answer that holds exactly the 18 weights after the not-loaded byte and fits Kiln's scratch.
inline bool fog_layout_ok(const FogLayout& l) {
    constexpr int64_t kQword = sizeof(uint64_t);
    constexpr int64_t kWeightBytes = KILN_QUERY_SHROUD_WEIGHTS * sizeof(float);
    auto pointer_field = [](int64_t v) { return v > 0 && v % static_cast<int64_t>(sizeof(void*)) == 0 && v < 256; };  // a disp8 capture
    return pointer_field(l.world) && pointer_field(l.mapping) && l.world != l.mapping && l.weights > 0 &&
           l.tail >= l.weights && l.tail + kQword - l.weights == kWeightBytes &&
           l.tail + kQword <= static_cast<int64_t>(kFogAnswerBytes);
}

// The source the game's reset-box setter receives, as kiln.types describes it on this build, and where the setter's own
// code reads its two positions (sigdb queries/bounds.world_min, queries/bounds.world_max).
struct BoundsLayout {
    uint64_t source_bytes = 0;            // sizeof keen::SceneResetPlayersOutOfBounds
    uint64_t world_min = 0, world_max = 0;  // its worldMin and worldMax (keen::WorldPosition)
    uint64_t margin_h = 0, margin_v = 0;    // its marginHorizontal and marginVertical (keen::float32)
    uint32_t position_bytes = 0;            // sizeof keen::WorldPosition
    uint64_t x = 0, y = 0, z = 0;           // keen::WorldPosition's x, y and z (keen::sint64, 32.32 fixed metres)
    uint32_t coord_bytes = 0, margin_bytes = 0;
};

// Every field Kiln copies lies inside the source, the reflection agrees with the setter's own reads, and the numbers have
// the widths Kiln reads them as.
inline bool bounds_layout_ok(const BoundsLayout& l, int64_t captured_min, int64_t captured_max) {
    auto inside = [](uint64_t at, uint64_t n, uint64_t size) { return n <= size && at <= size - n; };
    return l.source_bytes > 0 && l.coord_bytes == sizeof(int64_t) && l.margin_bytes == sizeof(float) &&
           l.position_bytes >= sizeof(int64_t) && inside(l.x, sizeof(int64_t), l.position_bytes) &&
           inside(l.y, sizeof(int64_t), l.position_bytes) && inside(l.z, sizeof(int64_t), l.position_bytes) &&
           inside(l.world_min, l.position_bytes, l.source_bytes) && inside(l.world_max, l.position_bytes, l.source_bytes) &&
           inside(l.margin_h, sizeof(float), l.source_bytes) && inside(l.margin_v, sizeof(float), l.source_bytes) &&
           captured_min >= 0 && captured_max >= 0 && static_cast<uint64_t>(captured_min) == l.world_min &&
           static_cast<uint64_t>(captured_max) == l.world_max;
}

// Box 0 as the game set it: the source's worldMin and worldMax in metres, and its margins as given.
struct Box {
    double min[3] = {0, 0, 0}, max[3] = {0, 0, 0};
    float margin_h = 0, margin_v = 0;
};

inline double fixed_metres(int64_t v) { return static_cast<double>(v) / 4294967296.0; }  // the game's 32.32 fixed point

// `source` is a copy of the setter's source (l.source_bytes bytes, bounds_layout_ok).
inline Box box_from_source(const unsigned char* source, const BoundsLayout& l) {
    Box b;
    const uint64_t axes[3] = {l.x, l.y, l.z};
    for (int i = 0; i < 3; ++i) {
        int64_t lo = 0, hi = 0;
        std::memcpy(&lo, source + l.world_min + axes[i], sizeof lo);
        std::memcpy(&hi, source + l.world_max + axes[i], sizeof hi);
        b.min[i] = fixed_metres(lo);
        b.max[i] = fixed_metres(hi);
    }
    std::memcpy(&b.margin_h, source + l.margin_h, sizeof b.margin_h);
    std::memcpy(&b.margin_v, source + l.margin_v, sizeof b.margin_v);
    return b;
}

inline bool valid_shroud_request(const KilnQueryShroudRequest* r) {
    return r && r->size >= sizeof(KilnQueryShroudRequest) && r->reserved == 0 && water_coord(r->at.x) &&
           water_coord(r->at.y) && water_coord(r->at.z);
}

}  // namespace kq
