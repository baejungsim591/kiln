// SPDX-License-Identifier: MIT
// EMF v34 ground_at on Kiln without the game (ground_model.h). Ported from EMF 0.6.22's src/core/ground_search.cpp and
// ground_service.cpp, and (kiln#142 G2) EMF 0.6.23's fog_check.cpp and ground_glue.cpp's read_box (MIT, the EMF
// contributors; licenses/EMF-LICENSE.txt), with the column read of Kiln.Map's MapGroundSearch
// (managed/services/Kiln.Map/MapGround.cs).
#include "ground_model.h"

#include <algorithm>
#include <cmath>

namespace kemf::ground {

bool spot_ok(double x, double z, std::string* why) {
    if (std::isfinite(x) && std::isfinite(z) && x >= 0 && x <= kWorldSize && z >= 0 && z <= kWorldSize) return true;
    if (why) *why = "that spot is outside the world";
    return false;
}

Limits limits_from(double min_x, double min_z, double max_x, double max_z, double top) {
    Limits l;
    if (!std::isfinite(top) || top < kMinTopM || top > kMaxTopM) return l;  // EMF: a top it does not believe is not known
    l.known = true;
    l.top = top;
    const bool finite = std::isfinite(min_x) && std::isfinite(min_z) && std::isfinite(max_x) && std::isfinite(max_z);
    if (finite && max_x - min_x > kMinSideM && max_z - min_z > kMinSideM && max_x - min_x < kMaxSideM && max_z - min_z < kMaxSideM) {
        l.has_sides = true;
        l.min_x = min_x, l.min_z = min_z, l.max_x = max_x, l.max_z = max_z;
    }
    return l;
}

bool inside_sides(const Limits& l, double x, double z, std::string* why) {
    if (!l.known || !l.has_sides || (x >= l.min_x && x <= l.max_x && z >= l.min_z && z <= l.max_z)) return true;
    if (why) *why = "that spot is outside the playable area";  // the game would send a player there to their altar
    return false;
}

namespace {
int rank(uint32_t type) {
    switch (type) {
        case EMF_FOG_DEATH: return 4;
        case EMF_FOG_DANGEROUS: return 3;
        case EMF_FOG_TEMPORARY: return 2;
        case EMF_FOG_NONE: return 1;
        default: return 0;  // mixed, unknown
    }
}
}  // namespace

// EMF fog_check.cpp: a fog level whose index is above the world's progress level is deadly; 0.75 of one kind decides.
FogVerdict fog_classify(const Shroud& s) {
    FogVerdict v;
    if (s.state != Shroud::State::Read) return v;
    for (uint32_t i = 1; i <= 16; ++i)
        if (i > s.progress && std::isfinite(s.w[i])) v.deadly += s.w[i];
    if (s.w[17] >= kFogMajority) {
        v.type = EMF_FOG_TEMPORARY;
    } else if (s.w[0] - s.w[17] >= kFogMajority) {
        v.type = EMF_FOG_NONE;
    } else {
        v.type = kFogMixed;
        for (uint32_t i = 1; i <= 16; ++i)
            if (s.w[i] >= kFogMajority) {
                v.type = i > s.progress ? EMF_FOG_DEATH : EMF_FOG_DANGEROUS;
                break;
            }
    }
    return v;
}

FogVerdict fog_worst(const std::vector<FogVerdict>& all) {
    FogVerdict out;
    int best = -1;
    for (const FogVerdict& v : all) {
        out.deadly = std::max(out.deadly, v.deadly);
        if (v.type == EMF_FOG_UNKNOWN || v.type == kFogMixed) continue;
        if (rank(v.type) > best) {
            best = rank(v.type);
            out.type = v.type;
        }
    }
    if (best < 0 && !all.empty()) out.type = EMF_FOG_NONE;  // only edges: as clear as they read
    if (out.deadly >= kFogDeadlyRefuse) out.type = EMF_FOG_DEATH;
    return out;
}

// EMF: 1 m and 2 m over the landing, and 3 m to each side at 1 m.
std::vector<std::array<double, 3>> fog_points(double x, double y, double z) {
    return {{x, y + 1, z}, {x, y + 2, z}, {x + 3, y + 1, z}, {x - 3, y + 1, z}, {x, y + 1, z + 3}, {x, y + 1, z - 3}};
}

// Kiln.Map's MapGroundSearch.Scan: rays down from top_ to kMinHeight; a refused ray stops here and the next call
// resumes at the same segment.
Column::State Column::scan(const Deps& d, double x, double z) {
    reason_.clear();
    while (top_ > kMinHeight) {
        const double bottom = std::max(kMinHeight, top_ - kRayMax);
        Ray r;
        if (d.ray) r = d.ray(x, z, top_, bottom);
        else r.reason = "Unavailable";
        if (!r.ok) {
            reason_ = r.reason.empty() ? "Refused" : r.reason;
            return State::Refused;
        }
        if (!r.hit) {
            if (bottom == kMinHeight) break;
            top_ = bottom + 1;  // Kiln.Map's one-metre overlap between clear segments
            continue;
        }
        if (r.distance == 0 || r.y == top_) {
            // the ray stops in its first occupied cell, not on that cell's top: visit each lower cell (one air cell
            // between two slabs is not skipped), with kiln.build's geometry, never a compiled-in cell size
            double cell = 0, origin_y = 0;
            if (!d.grid || !d.grid(&cell, &origin_y) || !std::isfinite(cell) || !(cell > 0) || !std::isfinite(origin_y)) {
                reason_ = "WorldNotReady";
                return State::Refused;
            }
            const double c = std::floor((top_ - origin_y) / cell);
            const double next = static_cast<float>(origin_y + (c - 0.5) * cell);
            if (!std::isfinite(next) || next >= top_) {
                reason_ = "InvalidHit";
                return State::Refused;
            }
            top_ = std::max(kMinHeight, next);
            continue;
        }
        if (!std::isfinite(r.distance) || r.distance < 0 || !std::isfinite(r.y) || r.y >= top_ || r.y < bottom) {
            reason_ = "InvalidHit";
            return State::Refused;
        }
        y_ = r.y;
        return State::Found;
    }
    return State::None;  // clear down to the lower bound, or solid all the way
}

bool Search::fail(Answer* out, std::string why) const {
    *out = Answer{};
    out->status = EMF_GROUND_FAILED;
    out->x = x_;
    out->z = z_;
    out->why = std::move(why);
    return true;
}

// EMF GroundService::fog_step: each point read until its fog has loaded; then (or after kFogLoadMs) the worst of them.
bool Search::fog_step(const Deps& d, uint64_t now_ms, Answer* out) {
    bool all = true;
    for (size_t i = 0; i < points_.size(); ++i) {
        if (verdicts_[i].type != EMF_FOG_UNKNOWN) continue;
        const Shroud s = d.shroud ? d.shroud(points_[i][0], points_[i][1], points_[i][2]) : Shroud{};
        if (s.state == Shroud::State::Off) {  // not readable here: the fog stays unknown
            *out = found_;
            return true;
        }
        if (s.state == Shroud::State::Later) {
            all = false;
            continue;
        }
        verdicts_[i] = fog_classify(s);
    }
    const uint64_t fog_age = now_ms >= fog_start_ ? now_ms - fog_start_ : 0;
    if (!all && fog_age < kFogLoadMs) return false;
    const FogVerdict w = fog_worst(verdicts_);
    *out = found_;
    out->deadly = w.deadly;
    // out of time with points still unknown: deadly if what was read says so, else unknown
    out->fog = all || w.type == EMF_FOG_DEATH ? w.type : EMF_FOG_UNKNOWN;
    return true;
}

bool Search::step(const Deps& d, uint64_t now_ms, Answer* out) {
    if (fog_phase_) return fog_step(d, now_ms, out);
    const uint64_t age = now_ms >= start_ ? now_ms - start_ : 0;
    switch (col_.scan(d, x_, z_)) {
        case Column::State::Found: {
            const double y = col_.y();
            col_.restart();  // a later reading starts at the top again
            if (lim_.known && !(y < lim_.top - kBelowBoxM)) {
                // EMF: ground at or over the reset box's top less 4 m is out of reach (a later reading may differ)
                have_candidate_ = false;
                if (age >= kGiveUpMs) return fail(out, "the ground there is out of reach");
                return false;
            }
            if (!have_candidate_ || std::fabs(y - candidate_) > kAgreeM) {
                // EMF: two readings on different steps that agree are the ground
                have_candidate_ = true;
                candidate_ = y;
                if (age >= kGiveUpMs) return fail(out, "the ground there keeps changing");
                return false;
            }
            Answer a;
            a.status = EMF_GROUND_OK;
            a.x = x_;
            a.y = y;
            a.z = z_;
            a.fog = EMF_FOG_UNKNOWN;  // until the shroud is read (fog_step)
            a.deadly = 0;
            // EMF's water rule: read 0.5 m over the ground; a surface 1 to 64 m over the ground is water to land on
            Water w;
            if (d.water && d.water(x_, y + kWaterProbeUp, z_, kWaterMaxDepth - kWaterProbeUp, &w) && w.known && w.wet &&
                w.surface && std::isfinite(w.depth) && w.depth >= 0) {
                const double surface = y + kWaterProbeUp + w.depth;
                if (surface - y >= kWaterLandDepth && surface - y <= kWaterMaxDepth) {
                    a.water = true;
                    a.water_y = surface;
                }
            }
            // the ground is known: the shroud there next (this step). On water it is read at the surface, where the
            // player lands, and at the bed, where one who sinks ends.
            fog_phase_ = true;
            found_ = a;
            fog_start_ = now_ms;
            points_ = fog_points(x_, a.water ? a.water_y : y, z_);
            if (a.water) {
                const auto bed = fog_points(x_, y, z_);
                points_.insert(points_.end(), bed.begin(), bed.end());
            }
            verdicts_.assign(points_.size(), FogVerdict{});
            return fog_step(d, now_ms, out);
        }
        case Column::State::None:
            return fail(out, "there is no ground under that spot");
        case Column::State::Refused:
            break;
    }
    const std::string why = col_.reason();
    if (why == "NotLoaded") {
        col_.restart();  // what streams in may show a higher surface: from the top again
        if (d.load) d.load(x_, z_);  // asks the game for the column's tiles, each step until they are there
        if (age >= kLoadMs) return fail(out, "that place did not load in time (nobody is near it)");
        return false;
    }
    if (why == "BudgetExceeded" || why == "FrameBudget" || why == "WorldNotReady" || why == "InsideProgram") {
        // the step's rays are used up, the world's first step is not out yet, or the world is mid-step: next step
        if (age >= kGiveUpMs) return fail(out, "the ground could not be read in time (" + why + ")");
        return false;
    }
    return fail(out, "the ground could not be read here (" + why + ")");
}

}  // namespace kemf::ground
