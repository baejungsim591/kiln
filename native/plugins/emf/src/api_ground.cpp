// SPDX-License-Identifier: MIT
// EMF v34 ground_at on Kiln (kiln#142 G1): ground_model.* (EMF's MIT ground search, ported) walked after each server
// step on kiln.queries' voxel rays and water and kiln.build's grid and loading; since kiln#142 G2 also on kiln.queries'
// playable_bounds (EMF's reset-box checks, taken once at the request as EMF does) and shroud_sample (EMF's shroud at
// the landing). kiln-emf reads nothing of the game itself here; the differences from EMF: ground_model.h.
//
// ground_at may be called from any thread; it is answered once, after a later server step on the server world's tick
// thread, under the mod's context (a world callback). No Kiln limit on how many wait (EMF refuses a 65th): the rays share
// kiln.queries' step budget and a search over it goes on at the next step. A server world that stops answers what
// waits ("the world changed", not as a world callback); kiln-emf's unload drops it unanswered.
#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>
#include <vector>

#include "emf_internal.h"
#include "ground_model.h"
#include "services/kiln_queries.h"

namespace kemf {
namespace {

const KilnQueriesApi* queries() {
    if (!g_api || !g_api->service) return nullptr;
    const auto* q = static_cast<const KilnQueriesApi*>(g_api->service(kstr(KILN_QUERIES_SERVICE), 1));
    return q && q->header.size >= offsetof(KilnQueriesApi, ray_voxels) + sizeof(q->ray_voxels) && q->ray_voxels ? q : nullptr;
}
bool has_ray_by(const KilnQueriesApi* q) {
    return q->header.size >= offsetof(KilnQueriesApi, ray_voxels_by) + sizeof(q->ray_voxels_by) && q->ray_voxels_by;
}
bool has_water(const KilnQueriesApi* q) {
    return q->header.size >= offsetof(KilnQueriesApi, water) + sizeof(q->water) && q->water;
}
bool has_bounds(const KilnQueriesApi* q) {
    return q->header.size >= offsetof(KilnQueriesApi, playable_bounds) + sizeof(q->playable_bounds) && q->playable_bounds;
}
bool has_shroud(const KilnQueriesApi* q) {
    return q->header.size >= offsetof(KilnQueriesApi, shroud_sample) + sizeof(q->shroud_sample) && q->shroud_sample;
}

// The playable area now (kiln.queries playable_bounds, any thread): not known when kiln.queries has no such slot, the
// feature is off, or the game has not set its box in this process yet (then ground_at skips the box's checks).
ground::Limits limits_now(const KilnQueriesApi* q) {
    if (!q || !has_bounds(q)) return {};
    KilnQueryPlayableBounds b{};
    b.size = sizeof b;
    if (q->playable_bounds(&b) != KILN_OK || !b.ok) return {};
    return ground::limits_from(b.min.x, b.min.z, b.max.x, b.max.z, b.max.y);
}
bool server_snapshot(KilnSessionInfo* s) {
    // ground_at accepts worker-thread calls. KilnApi.world is tick-only; session is the any-thread snapshot.
    *s = {};
    s->size = sizeof *s;
    return g_api && g_api->session && g_api->session(s) == KILN_OK && s->worlds[KILN_WORLD_SERVER];
}
bool running(const Mod* m) {
    return !m || (m->status != EMF_MOD_DISABLED && m->status != EMF_MOD_REJECTED && m->status != EMF_MOD_FAILED);
}

bool build_grid(KilnBuildGrid* g) {
    if (!S.build || !S.build->grid) return false;
    *g = {};
    g->size = sizeof *g;
    return S.build->grid(g) == KILN_OK && std::isfinite(g->cell_size) && g->cell_size > 0 && std::isfinite(g->origin.x) &&
           std::isfinite(g->origin.y) && std::isfinite(g->origin.z);
}

// kiln.build ready() over the column (x, z ± 1 m, the whole searched height): true when every tile under it is loaded;
// each call asks the game for the missing ones.
bool load_column(double x, double z) {
    KilnBuildGrid g;
    if (!S.build || !S.build->ready || !build_grid(&g)) return false;
    auto cell = [&](double m, double origin) { return std::floor((m - origin) / g.cell_size); };
    const double x0 = cell(x - 1, g.origin.x), x1 = cell(x + 1, g.origin.x), z0 = cell(z - 1, g.origin.z),
                 z1 = cell(z + 1, g.origin.z), y0 = cell(ground::kMinHeight, g.origin.y), y1 = cell(ground::kFromHeight, g.origin.y);
    constexpr double kCellRange = 1 << 24;  // kiln.build's cell coordinates
    for (double v : {x0, x1, z0, z1, y0, y1})
        if (!std::isfinite(v) || std::fabs(v) >= kCellRange) return false;
    bool all = true;
    for (double y = y0; y <= y1; y += 4096) {  // ready() takes at most 4096 cells an axis
        const int32_t origin[3] = {static_cast<int32_t>(x0), static_cast<int32_t>(y), static_cast<int32_t>(z0)};
        const uint32_t dims[3] = {static_cast<uint32_t>(x1 - x0 + 1), static_cast<uint32_t>(std::min(4096.0, y1 - y + 1)),
                                  static_cast<uint32_t>(z1 - z0 + 1)};
        if (S.build->ready(origin, dims) != KILN_OK) all = false;
    }
    return all;
}

ground::Deps deps_for(const KilnQueriesApi* q, const Mod* m) {
    ground::Deps d;
    const KilnOwner owner = owner_for(m);
    d.ray = [q, owner](double x, double z, double from, double to) {
        KilnQueryRayRequest req{};
        req.size = sizeof req;
        req.realm = 0;
        req.from = {x, from, z};
        req.to = {x, to, z};
        KilnQueryRayResult out{};
        out.size = sizeof out;
        // the mod's own frame budget where kiln.queries takes an owner (as the mod's other reads)
        const KilnResult rc = owner && has_ray_by(q) ? q->ray_voxels_by(owner, &req, &out) : q->ray_voxels(&req, &out);
        ground::Ray r;
        if (rc != KILN_OK) {
            r.reason = rc == KILN_ERR_UNAVAILABLE      ? "queries.voxel_ray is off"
                       : rc == KILN_ERR_WRONG_THREAD   ? "InsideProgram"
                                                       : "the ray was refused";
            return r;
        }
        r.ok = out.ok != 0;
        r.reason = std::string(sv(out.reason));
        r.hit = out.hit != 0;
        r.y = out.position.y;
        r.distance = out.distance;
        return r;
    };
    d.grid = [](double* cell, double* origin_y) {
        KilnBuildGrid g;
        if (!build_grid(&g)) return false;
        *cell = g.cell_size;
        *origin_y = g.origin.y;
        return true;
    };
    d.load = &load_column;
    d.water = [q, owner](double x, double y, double z, double rise, ground::Water* w) {
        if (!has_water(q)) return false;
        KilnQueryWaterRequest req{};
        req.size = sizeof req;
        req.at = {x, y, z};
        req.max_rise = rise;
        KilnQueryWaterResult out{};
        out.size = sizeof out;
        if (q->water(owner, &req, &out) != KILN_OK) return false;
        w->known = out.ok != 0;
        w->wet = out.wet != 0;
        w->surface = out.surface != 0;
        w->depth = out.depth;
        const double land_rise = ground::kWaterLandDepth - ground::kWaterProbeUp;
        if (w->known && w->wet && w->surface && std::isfinite(w->depth) && w->depth >= 0 && w->depth < land_rise) {
            // water() reports a wet lower bound, not the exact surface: a 1 m lake can read 0.984375 m. Check just
            // below EMF's inclusive 1 m threshold in the game's 32.32 coordinates, rather than rounding shallow ponds up.
            req.at.y = y + land_rise - 1.0 / 4294967296.0;
            req.max_rise = 0;
            out = {};
            out.size = sizeof out;
            if (q->water(owner, &req, &out) != KILN_OK || !out.ok) return false;
            if (out.wet) w->depth = land_rise;
        }
        return true;
    };
    if (has_shroud(q)) {
        d.shroud = [q, owner](double x, double y, double z) {
            ground::Shroud s;
            KilnQueryShroudRequest req{};
            req.size = sizeof req;
            req.at = {x, y, z};
            KilnQueryShroudResult out{};
            out.size = sizeof out;
            const KilnResult rc = q->shroud_sample(owner, &req, &out);
            // the world is mid-step, or not ready, or the mod's frame budget is spent: ask again at the next step
            const std::string_view why = sv(out.reason);
            if (rc == KILN_ERR_WRONG_THREAD || (rc == KILN_OK && !out.ok && (why == "WorldNotReady" || why == "FrameBudget"))) {
                s.state = ground::Shroud::State::Later;
            } else if (rc == KILN_OK && out.ok) {
                s.state = out.loaded ? ground::Shroud::State::Read : ground::Shroud::State::Later;  // not loaded yet: later
                s.progress = out.progress;
                static_assert(sizeof s.w == sizeof out.weights, "kiln.queries gives the game's 18 weights");
                std::memcpy(s.w, out.weights, sizeof s.w);
            }  // else: off on this build, or no fog in this world: the fog stays unknown
            return s;
        };
    }
    return d;
}

struct Request {
    Mod* mod;
    EmfWorld* world;
    uint32_t session;  // a new server world may reuse the same address, with no STOPPING event
    EmfGroundCallback cb;
    void* user;
    ground::Search search;
};
struct Done {
    Request request;
    ground::Answer answer;
};
std::mutex mutex;
std::vector<Request> pending;
bool stopping = false;
bool unloaded = false;

ground::Answer failed(const Request& r, const char* why) {
    ground::Answer a;
    a.status = EMF_GROUND_FAILED;
    a.x = r.search.x();
    a.z = r.search.z();
    a.why = why;
    return a;
}

void deliver(std::vector<Done>& done, bool world_cb) {
    for (Done& d : done) {
        const Request& r = d.request;
        if (!r.cb || !running(r.mod)) continue;
        bool in_world = world_cb;
        {
            std::lock_guard lock(mutex);
            if (unloaded) return;  // shutdown also drops results already detached from pending
            KilnSessionInfo s{};
            if (in_world && (stopping || !server_snapshot(&s) || s.worlds[KILN_WORLD_SERVER] != reinterpret_cast<uintptr_t>(r.world) ||
                             s.sessions[KILN_WORLD_SERVER] != r.session)) {
                d.answer = failed(r, "the world changed");
                in_world = false;
            }
        }
        EmfGround g{};
        g.size = sizeof g;
        g.status = d.answer.status;
        g.x = d.answer.x;
        g.y = d.answer.y;
        g.z = d.answer.z;
        g.hop_y = d.answer.hop_y;
        g.why = d.answer.why.c_str();  // "" when OK
        g.fog = d.answer.fog;
        g.deadly = d.answer.deadly;
        g.water = d.answer.water ? 1u : 0u;
        g.water_y = d.answer.water_y;
        ContextScope scope(r.mod, in_world ? r.world : nullptr, in_world);
        struct Call {
            const Request* r;
            const EmfGround* g;
        } c{&r, &g};
        guarded(r.mod, "a ground_at callback", [](void* raw) {
            const auto& c = *static_cast<Call*>(raw);
            c.r->cb(c.r->world, c.g, c.r->user);
        }, &c);
    }
}

bool api_ground_at(EmfWorld* w, double x, double z, EmfGroundCallback cb, void* user) {
    note_call("ground_at");
    Mod* m = caller_mod(_ReturnAddress());
    if (!w || !cb) {
        refuse(m, "ground_at", "no world or no callback", true);
        return false;
    }
    std::string why;
    if (!ground::spot_ok(x, z, &why)) {
        refuse(m, "ground_at", why.c_str(), true);
        return false;
    }
    const KilnQueriesApi* q = queries();
    if (!q) {
        unsupported(m, "ground_at", "kiln.queries voxel rays are not available");
        return false;
    }
    std::lock_guard lock(mutex);
    if (stopping) {
        refuse(m, "ground_at", "the server world is closing", true);
        return false;
    }
    // Validate and remember the same session while serialized with world stop/shutdown and the enqueue.
    KilnSessionInfo s{};
    if (!server_snapshot(&s) || s.worlds[KILN_WORLD_SERVER] != reinterpret_cast<uintptr_t>(w)) {
        refuse(m, "ground_at", "not the server world (a joined game cannot read the ground: ask on the host or the dedicated server)", true);
        return false;
    }
    // EMF takes the world's limits once, at the request: a spot outside the box's sides is refused here
    const ground::Limits limits = limits_now(q);
    if (!ground::inside_sides(limits, x, z, &why)) {
        refuse(m, "ground_at", why.c_str(), true);
        return false;
    }
    pending.push_back(Request{m, w, s.sessions[KILN_WORLD_SERVER], cb, user, ground::Search(x, z, limits, now_ms())});
    return true;
}

}  // namespace

void fill_ground(EmfApi* t) { t->ground_at = &api_ground_at; }

void ground_after_step(EmfWorld* w, uint8_t kind) {
    if (kind != EMF_WORLD_SERVER || !w) return;
    const auto* q = queries();
    std::vector<Done> done;
    {
        std::lock_guard lock(mutex);
        if (stopping || pending.empty()) return;
        KilnSessionInfo s{};
        if (!server_snapshot(&s) || s.worlds[KILN_WORLD_SERVER] != reinterpret_cast<uintptr_t>(w)) return;
        const uint64_t now = now_ms();
        std::vector<Request> keep;
        for (Request& r : pending) {
            if (!running(r.mod)) continue;  // a mod switched off or failed is never called
            ground::Answer a;
            bool answered = true;
            if (r.world != w || r.session != s.sessions[KILN_WORLD_SERVER]) a = failed(r, "the world changed");
            else if (!q) a = failed(r, "the ground cannot be read on this game build (kiln.queries is not available)");
            else answered = r.search.step(deps_for(q, r.mod), now, &a);
            if (answered) done.push_back(Done{std::move(r), std::move(a)});
            else keep.push_back(std::move(r));
        }
        pending = std::move(keep);
    }
    deliver(done, true);  // no lock: a callback may ask again (Teleports does after its hop)
}

void ground_world_stopping() {
    std::vector<Done> done;
    {
        std::lock_guard lock(mutex);
        stopping = true;
        for (Request& r : pending) {
            ground::Answer a = failed(r, "the world changed");
            done.push_back(Done{std::move(r), std::move(a)});
        }
        pending.clear();
    }
    deliver(done, false);
}

void ground_world_started() {
    std::lock_guard lock(mutex);
    stopping = false;
    unloaded = false;
}

void ground_shutdown() {
    std::lock_guard lock(mutex);
    stopping = true;
    unloaded = true;
    pending.clear();  // no callbacks during plugin unload
}

}  // namespace kemf
