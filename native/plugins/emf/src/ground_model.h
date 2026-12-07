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
//  - the shroud (kiln#142 G2): EMF's fog_check, read through kiln.queries' shroud_sample (the game's own sampler): six
//    points around the landing (and six at a lake's bed), each until its fog has loaded, at most 5 s after the ground
//    was found; then the worst of them. Where the shroud cannot be read (no shroud_sample, or none in this world) the
//    answer is EMF_FOG_UNKNOWN with deadly 0 at once, as EMF where its sampler is off.
//  - the reset box (kiln#142 G2): kiln.queries' playable_bounds, the box the game last set (EMF read_box's sanity on
//    it): a spot outside its sides is refused at once, and ground at or over its top less 4 m is out of reach. Where
//    the box is not known (no playable_bounds, or not set yet in this process) the two checks are skipped; EMF refuses
//    ground_at there ("the world's height limit is not known yet"). The spot must be in the 10 240 m world, as EMF's own
//    first check.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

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
constexpr double kBelowBoxM = 4.0;                 // EMF ground_search.cpp: ground at or over the box's top less this is out of reach
constexpr double kMinSideM = 100, kMaxSideM = 100000;  // EMF read_box: a box narrower or wider has no sides Kiln believes
constexpr double kMinTopM = -10000, kMaxTopM = 100000;  // EMF read_box: a top outside this is not believed
constexpr uint64_t kFogLoadMs = 5000;              // EMF kFogLoadMs: the shroud at a landing that does not load in this time stays unknown
constexpr float kFogMajority = 0.75f;              // EMF fog_check.cpp: 0.75 of one kind decides
constexpr float kFogDeadlyRefuse = 0.25f;  // kiln-game-value: not a game value: EMF fog_check.h's own rule, the deadly weight that counts as deadly
constexpr uint32_t kFogMixed = 254;                // EMF_FOG_MIXED: internal, no 0.75 majority (an edge)
constexpr uint32_t kFogWeights = 18;               // the game's FogSample: [0] no fog, [1..16] fog levels 0 to 15, [17] removed fog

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

// The playable area: kiln.queries' playable_bounds through EMF read_box's sanity (ground_search.h GroundLimits).
struct Limits {
    bool known = false;  // the box's top is known (else neither check is made)
    double top = 0;      // box 0's top
    bool has_sides = false;
    double min_x = 0, min_z = 0, max_x = 0, max_z = 0;
};
// EMF read_box on box 0 as kiln.queries gave it: a top outside kMinTopM..kMaxTopM is not known, sides kMinSideM to
// kMaxSideM apart on both axes are believed.
Limits limits_from(double min_x, double min_z, double max_x, double max_z, double top);
// EMF GroundService::request: false (why) when the box's sides are known and the spot is outside them.
bool inside_sides(const Limits& l, double x, double z, std::string* why);

// One shroud sample at a point (kiln.queries shroud_sample).
struct Shroud {
    enum class State { Off, Later, Read };
    State state = State::Off;  // Off: not readable here (the answer's fog is unknown at once); Later: not loaded yet, or
                               // not this step (ask again); Read: the game's sample
    uint32_t progress = 0;     // the world's progress level
    float w[kFogWeights] = {};
};
// EMF fog_check.h: a sample's verdict, the worst of several, and where to read around a landing.
struct FogVerdict {
    uint32_t type = EMF_FOG_UNKNOWN;  // EMF_FOG_* or kFogMixed
    float deadly = 0;                 // the weight of fog levels above the progress
};
FogVerdict fog_classify(const Shroud& s);
FogVerdict fog_worst(const std::vector<FogVerdict>& v);
std::vector<std::array<double, 3>> fog_points(double x, double ground_y, double z);

struct Deps {
    // a ray straight down at (x, z) from from_y to to_y (to_y < from_y, at most kRayMax apart)
    std::function<Ray(double x, double z, double from_y, double to_y)> ray;
    // kiln.build's grid: cell edge and the y of cell 0's low corner; false when it is not known
    std::function<bool(double* cell, double* origin_y)> grid;
    // asks the game for the column's tiles (kiln.build ready); true when they are all loaded
    std::function<bool(double x, double z)> load;
    // the water at (x, y, z) and up to max_rise over it; false when it cannot be asked
    std::function<bool(double x, double y, double z, double max_rise, Water* out)> water;
    // the shroud at a point (kiln.queries shroud_sample); empty: not readable (the fog is unknown)
    std::function<Shroud(double x, double y, double z)> shroud;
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
    // with the playable area known at the request (EMF takes the limits once, when it is asked)
    Search(double x, double z, const Limits& limits, uint64_t now_ms) : x_(x), z_(z), start_(now_ms), lim_(limits) {}
    double x() const { return x_; }
    double z() const { return z_; }
    // true when answered (out filled)
    bool step(const Deps& d, uint64_t now_ms, Answer* out);

private:
    bool fail(Answer* out, std::string why) const;
    bool fog_step(const Deps& d, uint64_t now_ms, Answer* out);  // EMF GroundService::fog_step: true when answered
    double x_, z_;
    uint64_t start_;
    Limits lim_;
    Column col_;
    bool have_candidate_ = false;
    double candidate_ = 0;
    // after the ground: the shroud at its points, read until loaded (kFogLoadMs at most)
    bool fog_phase_ = false;
    Answer found_;  // the ground's answer the shroud completes
    uint64_t fog_start_ = 0;
    std::vector<std::array<double, 3>> points_;
    std::vector<FogVerdict> verdicts_;  // per point (EMF_FOG_UNKNOWN: not read yet)
};

}  // namespace kemf::ground
