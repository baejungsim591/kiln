// SPDX-License-Identifier: MIT
// EMF v34 ground_at on Kiln without the game (ground_model.h). Ported from EMF 0.6.22's src/core/ground_search.cpp and
// ground_service.cpp (MIT, the EMF contributors; licenses/EMF-LICENSE.txt), with the column read of Kiln.Map's
// MapGroundSearch (managed/services/Kiln.Map/MapGround.cs).
#include "ground_model.h"

#include <algorithm>
#include <cmath>

namespace kemf::ground {

bool spot_ok(double x, double z, std::string* why) {
    if (std::isfinite(x) && std::isfinite(z) && x >= 0 && x <= kWorldSize && z >= 0 && z <= kWorldSize) return true;
    if (why) *why = "that spot is outside the world";
    return false;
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

bool Search::step(const Deps& d, uint64_t now_ms, Answer* out) {
    const uint64_t age = now_ms >= start_ ? now_ms - start_ : 0;
    switch (col_.scan(d, x_, z_)) {
        case Column::State::Found: {
            const double y = col_.y();
            col_.restart();  // a later reading starts at the top again
            if (!have_candidate_ || std::fabs(y - candidate_) > kAgreeM) {
                // EMF: two readings on different steps that agree are the ground
                have_candidate_ = true;
                candidate_ = y;
                if (age >= kGiveUpMs) return fail(out, "the ground there keeps changing");
                return false;
            }
            *out = Answer{};
            out->status = EMF_GROUND_OK;
            out->x = x_;
            out->y = y;
            out->z = z_;
            out->fog = EMF_FOG_UNKNOWN;  // no shroud read on Kiln yet (ground_model.h)
            out->deadly = 0;
            // EMF's water rule: read 0.5 m over the ground; a surface 1 to 64 m over the ground is water to land on
            Water w;
            if (d.water && d.water(x_, y + kWaterProbeUp, z_, kWaterMaxDepth - kWaterProbeUp, &w) && w.known && w.wet &&
                w.surface && std::isfinite(w.depth) && w.depth >= 0) {
                const double surface = y + kWaterProbeUp + w.depth;
                if (surface - y >= kWaterLandDepth && surface - y <= kWaterMaxDepth) {
                    out->water = true;
                    out->water_y = surface;
                }
            }
            return true;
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
