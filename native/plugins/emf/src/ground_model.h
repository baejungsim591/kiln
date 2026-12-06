// SPDX-License-Identifier: MIT
// EMF v34 ground_at on Kiln, the part without the game (host tests: tests/ground_test.cpp).
//
// A port of EMF 0.6.22's src/core/ground_search.{h,cpp} and ground_service.{h,cpp} (MIT, the EMF contributors;
// licenses/EMF-LICENSE.txt) onto what Kiln already reads, with no game read of kiln-emf's own:
//  - the ground: kiln.queries' voxel rays down the column, read as Kiln.Map's FindGround reads it (Kiln.Map
//    MapGround.cs: from 1500 m down to -200 m in rays of at most 256 m; an origin inside solid is not a surface, the
//    lower cells are visited with kiln.build's grid until air, then the first air-to-solid crossing). EMF's rule on top:
//    two readings on different steps that agree within 0.5 m are the ground; readings that keep moving give up after
//    20 s ("the ground there keeps changing").
//  - loading: where the column is not loaded, kiln.build is asked for its tiles each step (ready(): the game streams
//    them in, also on a dedicated server with nobody near). EMF hops a player there after 12 s; Kiln loads the place
//    itself, so a column still not read after 12 s is answered FAILED, never NOT_LOADED with a guessed hop height.
//  - water: kiln.queries' water over the ground (EMF's rule: read 0.5 m over the ground; a surface at least 1 m and at
//    most 64 m over the ground is water to land on). Where the water cannot be read the answer is the ground, as EMF.
//  - the shroud: not read (EMF_FOG_UNKNOWN, deadly 0): Kiln has no qualified shroud sample yet.
//  - not checked: the reset box (EMF: ground under its top less 4 m, the spot inside its sides). The spot must be in
//    the 10 240 m world, as EMF's own first check.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "emf/emf_api.h"

namespace kemf::ground {

constexpr double kWorldSize = 10240.0;             // EMF kGroundWorldSize
constexpr uint64_t kLoadMs = 12000;                // EMF kGroundLoadMs: a column not loaded by then is given up
constexpr uint64_t kGiveUpMs = 20000;              // EMF: readings that never agree
constexpr double kAgreeM = 0.5;                    // EMF: two readings within this are the ground
constexpr double kFromHeight = 1500.0;             // Kiln.Map FindGround's start
constexpr double kMinHeight = -200.0;              // Kiln.Map MapGroundSearch.MinHeight
constexpr double kRayMax = 256.0;                  // KILN_QUERY_RAY_MAX_LENGTH
constexpr double kWaterProbeUp = 0.5, kWaterLandDepth = 1.0, kWaterMaxDepth = 64.0;  // EMF ground_service.h

// One straight-down ray's answer (kiln.queries' three answers: ok with a hit, ok and clear, not ok with a reason).
struct Ray {
    bool ok = false;
    std::string reason;  // when not ok: "NotLoaded", "BudgetExceeded", "FrameBudget", "WorldNotReady", "OutOfGrid", ...
    bool hit = false;
    double y = 0;         // the hit's height
    double distance = 0;  // metres from the ray's start
};

// The water at a point and up from it (kiln.queries water with max_rise).
struct Water {
    bool known = false;    // false: nothing is known (the answer lands on the ground)
    bool wet = false;      // the point is under the water's surface
    bool surface = false;  // the surface is within max_rise (depth is its height over the point)
    double depth = 0;
};

struct Deps {
    // a ray straight down at (x, z) from from_y to to_y (to_y < from_y, at most kRayMax apart)
    std::function<Ray(double x, double z, double from_y, double to_y)> ray;
    // kiln.build's grid: cell edge and the y of cell 0's low corner; false when it is not known
    std::function<bool(double* cell, double* origin_y)> grid;
    // asks the game for the column's tiles (kiln.build ready); true when they are all loaded
    std::function<bool(double x, double z)> load;
    // the water at (x, y, z) and up to max_rise over it; false when it cannot be asked
    std::function<bool(double x, double y, double z, double max_rise, Water* out)> water;
};

// x, z inside the world (0..10 240 m on both); `why` says why not. EMF's ground_spot_ok.
bool spot_ok(double x, double z, std::string* why);

// One top-down read of the column (Kiln.Map's MapGroundSearch.Scan), resumable where a ray was refused for the step's
// budget.
class Column {
public:
    enum class State { Found, None, Refused };
    State scan(const Deps& d, double x, double z);
    void restart() { top_ = static_cast<float>(kFromHeight); }
    double y() const { return y_; }
    const std::string& reason() const { return reason_; }

private:
    double top_ = static_cast<float>(kFromHeight);
    double y_ = 0;
    std::string reason_;
};

struct Answer {
    uint32_t status = EMF_GROUND_FAILED;  // EMF_GROUND_*
    double x = 0, y = 0, z = 0;
    double hop_y = 0;  // never set on Kiln (no NOT_LOADED answer)
    std::string why;
    uint32_t fog = EMF_FOG_UNKNOWN;
    float deadly = 0;
    bool water = false;
    double water_y = 0;
};

// One ground_at request: step() after each server step until it answers.
class Search {
public:
    Search(double x, double z, uint64_t now_ms) : x_(x), z_(z), start_(now_ms) {}
    double x() const { return x_; }
    double z() const { return z_; }
    // true when answered (out filled)
    bool step(const Deps& d, uint64_t now_ms, Answer* out);

private:
    bool fail(Answer* out, std::string why) const;
    double x_, z_;
    uint64_t start_;
    Column col_;
    bool have_candidate_ = false;
    double candidate_ = 0;
};

}  // namespace kemf::ground
