// SPDX-License-Identifier: MIT
// gate: binder creatureState (environment observations through qualified health reads inside native world slice wraps)
#include "environment_damage.h"
#include "inline_hit.h"
#include "services/kiln_world.h"
#include "services/kiln_caps.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
namespace kc::environment {
namespace {
struct Ignored {
    uint32_t size = sizeof(Ignored);
};
inlinehit::Subscriptions<KilnEnvironmentDamage, Ignored, KilnEnvironmentDamageFn> subscribers;
const KilnApi *api = nullptr;
const KilnWorldApi *world = nullptr;
const KilnCapsApi *caps = nullptr;
KilnOwner owner = 0;
Read reader = nullptr;
std::atomic<bool> qualified{false};
std::atomic<uint32_t> mask{0}, session{0};
struct Program {
    const char *name;
    KilnHandle before = 0, after = 0;
    std::atomic<bool> active{false};
};
Program programs[4] = {
    {"fall_damage_infliction"}, {"fog_resistance_update"}, {"bodyheat_depletion"}, {"oxygen_update"}};
struct Before {
    const KilnProgramCtx *ctx = nullptr;
    uint64_t step = 0;
    uint32_t session = 0;
    std::vector<std::pair<KilnEntity, Snapshot>> rows;
};
thread_local std::array<Before, 4> before;
void report(uint32_t active, const std::string &why) {
    static std::string previous;
    static uint32_t last = UINT32_MAX;
    if (previous == why && last == active)
        return;
    previous = why;
    last = active;
    if (caps && caps->report)
        caps->report(
            owner, KilnStr{"combat.environment_damage", 25}, active == 30 ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
            active == 30 ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SERVICE_MISSING, KilnStr{why.data(), why.size()});
}
void KILN_CALL stage(KilnGameSlice *slice, void *raw) {
    const auto index = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(raw));
    if (index >= 4)
        return;
    auto &saved = before[index];
    if (!slice || slice->world_kind != KILN_WORLD_SERVER || !qualified.load() || !programs[index].active.load())
        return;
    if (slice->stage == KILN_WRAP_BEFORE) {
        saved.ctx = nullptr;
        saved.rows.clear();
        if (!subscribers.any() || !slice->program_ctx ||
            (slice->count && (!slice->entity_ids || slice->entity_stride < 4)))
            return;
        saved.ctx = slice->program_ctx;
        saved.step = slice->step;
        saved.session = session.load();
        for (uint32_t n = 0; n < slice->count; ++n) {
            KilnEntity entity = 0;
            std::memcpy(&entity,
                        reinterpret_cast<const uint8_t *>(slice->entity_ids) + size_t(n) * slice->entity_stride, 4);
            Snapshot value;
            if (entity && reader(entity, index + 1, &value))
                saved.rows.emplace_back(entity, value);
        }
        return;
    }
    if (slice->stage != KILN_WRAP_AFTER || saved.ctx != slice->program_ctx || saved.step != slice->step ||
        !saved.session || saved.session != session.load()) {
        saved.ctx = nullptr;
        saved.rows.clear();
        return;
    }
    // Clear the thread-local admission before callbacks: recursion cannot consume this slice twice.
    auto rows = std::move(saved.rows);
    saved.rows.clear();
    saved.ctx = nullptr;
    for (const auto &[entity, was] : rows) {
        Snapshot now;
        if (!reader(entity, index + 1, &now) || now.health >= was.health)
            continue;
        KilnEnvironmentDamage event{};
        event.size = sizeof event;
        event.kind = index + 1;
        event.entity = entity;
        event.session = saved.session;
        event.health_before = was.health;
        event.health_after = now.health;
        event.amount = static_cast<int32_t>(std::min<int64_t>(INT32_MAX, int64_t(was.health) - now.health));
        if (was.health > 0 && now.health <= 0)
            event.flags |= KILN_ENV_DAMAGE_KILLED;
        if (now.instant_known)
            event.flags |= KILN_ENV_DAMAGE_INSTANT_KNOWN;
        if (now.health <= 0 && now.instant)
            event.flags |= KILN_ENV_DAMAGE_INSTANT;
        event.position = now.position;
        std::snprintf(event.display_name, sizeof event.display_name, "Entity %08x", entity);
        Ignored ignored;
        subscribers.run(event, ignored,
                        [](KilnEnvironmentDamageFn fn, const KilnEnvironmentDamage *e, Ignored *, void *user) {
                            return guarded(fn, e, user);
                        });
    }
}
bool active_wrap(KilnHandle h) {
    KilnGameWrapInfo info{};
    info.size = sizeof info;
    return world->game_wrap_info(h, &info) == KILN_OK && info.state == KILN_WRAP_ACTIVE && info.disabled == 0;
}
} // namespace
void ready(const KilnApi *a, KilnOwner o, Read read, bool health) {
    api = a;
    owner = o;
    reader = read;
    world = static_cast<const KilnWorldApi *>(
        api->service(KilnStr{KILN_WORLD_SERVICE, sizeof(KILN_WORLD_SERVICE) - 1}, KILN_WORLD_VERSION));
    caps = static_cast<const KilnCapsApi *>(api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    if (world && world->header.size < offsetof(KilnWorldApi, game_wrap_info) + sizeof(world->game_wrap_info))
        world = nullptr; // shutdown must not inspect wrap slots in a pre-wrap table either
    const bool has_session = api->size >= offsetof(KilnApi, session) + sizeof(api->session) && api->session;
    qualified = health && reader && world && has_session && world->game_program_find && world->game_program_wrap &&
                world->game_program_unwrap && world->game_wrap_info;
    if (kiln_caps_held(caps, KilnStr{"combat.environment_damage", 25}))
        qualified = false;
    report(0, qualified.load() ? "waiting for the four server environment programs"
                               : "core session, qualified health reader or native world slice wraps unavailable");
}
void world_closed() {
    const auto previous_session = session.exchange(0);
    mask = 0;
    for (auto &p : programs)
        p.active = false;
    if (previous_session)
        report(0, "waiting for the next server world");
}
void tick() {
    if (!qualified.load())
        return;
    KilnSessionInfo info{};
    info.size = sizeof info;
    if (!api->session || api->session(&info) != KILN_OK || !info.worlds[KILN_WORLD_SERVER]) {
        world_closed();
        return;
    }
    session = info.sessions[KILN_WORLD_SERVER];
    uint32_t active = 0;
    std::string why;
    for (uint32_t i = 0; i < 4; ++i) {
        auto &p = programs[i];
        if (!p.before || !p.after) {
            const int32_t index = world->game_program_find(KILN_WORLD_SERVER, KilnStr{p.name, std::strlen(p.name)});
            if (index >= 0) {
                KilnHandle a = 0, b = 0;
                if (world->game_program_wrap(owner, KILN_WORLD_SERVER, index, KILN_WRAP_BEFORE, 0, &stage,
                                             reinterpret_cast<void *>(uintptr_t(i)), &a) == KILN_OK &&
                    a &&
                    world->game_program_wrap(owner, KILN_WORLD_SERVER, index, KILN_WRAP_AFTER, 0, &stage,
                                             reinterpret_cast<void *>(uintptr_t(i)), &b) == KILN_OK &&
                    b) {
                    p.before = a;
                    p.after = b;
                } else {
                    if (a)
                        world->game_program_unwrap(a);
                    if (b)
                        world->game_program_unwrap(b);
                }
            }
        }
        p.active = p.before && p.after && active_wrap(p.before) && active_wrap(p.after);
        if (p.active.load())
            active |= 1u << (i + 1);
        else {
            if (!why.empty())
                why += ", ";
            why += p.name;
        }
    }
    mask = active;
    report(active, active == 30 ? "fall, shroud, cold and drowning observed after their actual health changes"
                                : "pending, missing or disabled environment wraps: " + why);
}
KilnResult KILN_CALL subscribe(KilnOwner o, KilnEnvironmentDamageFn fn, void *user, KilnHandle *out) {
    if (out)
        *out = 0;
    if (!o || !fn || !out)
        return KILN_ERR_INVALID_ARGUMENT;
    if (inlinehit::inside)
        return KILN_ERR_WRONG_THREAD;
    if (!qualified.load())
        return KILN_ERR_UNAVAILABLE;
    try {
        return subscribers.add(o, fn, user, out);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
KilnResult KILN_CALL unsubscribe(KilnOwner o, KilnHandle h) {
    if (!o || !h)
        return KILN_ERR_INVALID_ARGUMENT;
    try {
        return subscribers.remove(o, h);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
KilnResult KILN_CALL status(uint32_t *out) {
    if (!out)
        return KILN_ERR_INVALID_ARGUMENT;
    *out = mask.load();
    return qualified.load() ? KILN_OK : KILN_ERR_UNAVAILABLE;
}
KilnResult release(KilnOwner o) {
    try {
        return subscribers.retire(o);
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}
void close_owner(KilnOwner o) {
    try {
        subscribers.close_owner(o);
    } catch (...) {
    }
}
void shutdown() {
    qualified = false;
    mask = 0;
    session = 0;
    if (world && world->game_program_unwrap && world->game_wrap_info) {
        for (auto &p : programs) {
            p.active = false;
            if (p.before)
                world->game_program_unwrap(p.before);
            if (p.after)
                world->game_program_unwrap(p.after);
        }
        for (auto &p : programs)
            for (const auto h : {p.before, p.after})
                if (h) {
                    KilnGameWrapInfo info{};
                    info.size = sizeof info;
                    while (world->game_wrap_info(h, &info) == KILN_OK && info.running)
                        std::this_thread::yield();
                }
    }
    subscribers.close();
}
} // namespace kc::environment
