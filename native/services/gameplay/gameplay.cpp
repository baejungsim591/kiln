// SPDX-License-Identifier: MIT
// gate: binder gameplay (event:Gameplay: subscribers' cancel/allow decisions are Gate event writes; worldState's zone, spawnRule, offer and inject count the old calls)
// kiln.gameplay: player/world interaction events (crafting, interaction, loot, pickups, building, terraforming,
// teleports, natural spawns) with cancellation where the server can refuse safely, plus native protection zones.
// See native/core/abi/services/kiln_gameplay.h for the contract and docs/re/gameplay.md for the evidence.
#include <cstddef>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "gate_fields.h"
#include "internal.h"
#include "nlohmann/json.hpp"
#include "services/kiln_ui.h"
#include "../../core/src/gate_events.h"
#include "../time/include/kiln_worldstate.h"
#include "services/kiln_players.h"
#include "services/kiln_spawn.h"
#include "services/kiln_world.h"
#include "../owner_retire.h"

namespace kg {

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
Layout L;
Fns fn;
Features F;
EventIds H;
Stats S;
uint64_t g_step = 0;
std::atomic<bool> g_in_step{false};
std::atomic<bool> g_in_sim{false};

void logf(int level, const char* fmt, ...) {
    char buf[1024];
    std::va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= static_cast<int>(sizeof buf)) n = sizeof buf - 1;
    if (g_api) g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}

uint32_t fnv1a(std::string_view s, uint32_t h) {
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x01000193u;
    }
    return h;
}

int64_t m_to_fixed(double m) { return static_cast<int64_t>(std::llround(m * 4294967296.0)); }

uintptr_t world() { return g_api && g_api->server_world ? g_api->server_world() : 0; }

bool entity_position(KilnEntity e, KilnVec3* out) {
    *out = KilnVec3{};
    if (!F.transforms || !e) return false;
    const uintptr_t w = world();
    if (!w) return false;
    const int64_t* t = nullptr;
    if (!seh_get_transform(w, e, &t) || !t) return false;
    out->x = fixed_to_m(t[0]);
    out->y = fixed_to_m(t[1]);
    out->z = fixed_to_m(t[2]);
    return true;
}

void* component(KilnEntity e, uint32_t hash, uint32_t* size) {
    if (size) *size = 0;
    if (!F.components || !e) return nullptr;
    const uintptr_t w = world();
    if (!w) return nullptr;
    void* p = nullptr;
    uint32_t n = 0;
    if (!seh_get_component(w, hash, e, &p, &n)) return nullptr;
    if (size) *size = n;
    return p;
}

// ---------------------------------------------------------------------------------------------- subscribers ----
namespace {

struct Sub {
    KilnHandle handle;
    KilnOwner owner;
    uint32_t mask;
    KilnGameplayFn fn;
    void* user;
    bool live;
};
std::vector<Sub> g_subs;
uint64_t g_next_handle = 1;
std::atomic<uint32_t> g_mask{0};  // union of live masks (read by worker-thread hooks)

void recompute_mask() {
    uint32_t m = 0;
    for (auto& s : g_subs)
        if (s.live) m |= s.mask;
    g_mask.store(m, std::memory_order_release);
}

// bugs-1206 (services/owner_retire.h, owner-retire-p1): the list's thread (the tick thread) looks at its owners again
// whenever an owner was revoked since it last looked, before it calls any subscriber: a revoked owner's subscribers are
// switched off as unsubscribe does, so none of them runs after the observer returned, even in the step that is running
// when another thread revokes it (the observer itself never touches the list).
uint64_t g_swept = 0;  // kiln::retire::epoch() at the last sweep (the list's thread)
void sweep_retired() {
    const uint64_t e = kiln::retire::epoch();
    if (e == g_swept) return;
    g_swept = e;
    bool any = false;
    for (auto& s : g_subs)
        if (s.live && kiln::retire::gone(s.owner)) s.live = false, any = true;
    if (any) recompute_mask();
}

}  // namespace

bool has_subscribers(uint32_t kind) { return kind < 32 && (g_mask.load(std::memory_order_acquire) & (1u << kind)) != 0; }

uint32_t subscriber_count() {
    uint32_t n = 0;
    for (auto& s : g_subs) n += s.live ? 1 : 0;
    return n;
}

// ---- the Gate (lane G9, docs/kiln/services/worldstate.md): gameplay decisions are event writes (D4, lane G10's writers) ----
// event:Gameplay: a subscriber's cancel or allow of a cancelable event is a write of that event kind's field under the
// subscriber's owner (one per cast, from inside this dispatch); a zone's denial (worker threads) is counted for its owner
// and flushed as a zone write at the next Pre. The Gate counts per (event field, mod) and who overrode whom; the decision
// itself is applied here exactly as before (D5). The fields and each event kind's field: gate_fields.h (31.33's item transfers,
// container actions and Flame Altar actions included: review of INT3a).
namespace gfs = kg::gatefields;
kiln::gate::events::Kind g_events("event:Gameplay",
                                  {{gfs::kFields[0].name, gfs::kFields[0].type}, {gfs::kFields[1].name, gfs::kFields[1].type},
                                   {gfs::kFields[2].name, gfs::kFields[2].type}, {gfs::kFields[3].name, gfs::kFields[3].type},
                                   {gfs::kFields[4].name, gfs::kFields[4].type}, {gfs::kFields[5].name, gfs::kFields[5].type},
                                   {gfs::kFields[6].name, gfs::kFields[6].type}, {gfs::kFields[7].name, gfs::kFields[7].type},
                                   {gfs::kFields[8].name, gfs::kFields[8].type}, {gfs::kFields[9].name, gfs::kFields[9].type},
                                   {gfs::kFields[10].name, gfs::kFields[10].type}, {gfs::kFields[11].name, gfs::kFields[11].type},
                                   {gfs::kFields[12].name, gfs::kFields[12].type}});
static_assert(gfs::kCount == 13, "event:Gameplay registers every field of gate_fields.h");
constexpr uint32_t kZoneField = gfs::kZone;

int gate_field_of(uint32_t kind) { return gfs::field_of(kind); }

// worldState's noted actions of the old owner-taking calls (kiln-time.dll's hub, found lazily)
const KilnWorldStateApi* ws_hub() {
    static std::atomic<const KilnWorldStateApi*> hub{nullptr};
    if (const KilnWorldStateApi* h = hub.load()) return h;
    const auto* h = static_cast<const KilnWorldStateApi*>(
        g_api->service(KilnStr{KILN_WORLDSTATE_INTERNAL_SERVICE, sizeof(KILN_WORLDSTATE_INTERNAL_SERVICE) - 1}, KILN_WORLDSTATE_INTERNAL_VERSION));
    if (h && (h->header.size < sizeof(KilnWorldStateApi) || h->part_size != sizeof(KilnWorldStatePart))) return nullptr;
    if (h) hub.store(h);
    return h;
}
void gate_noted(KilnOwner owner, const char* action, const nlohmann::json& args, const nlohmann::json& receipt, const char* source) {
    const KilnWorldStateApi* h = ws_hub();
    if (!h) return;
    const uint32_t f = h->field(KilnStr{action, std::strlen(action)});
    if (!f) return;
    const std::string a = args.dump(), r = receipt.dump();
    // inject names no owner, a zone's may be gone: kiln.gameplay's own (no part serves these fields)
    h->noted(owner ? owner : g_owner, f, KilnStr{a.data(), a.size()}, KilnStr{r.data(), r.size()}, KilnStr{source, std::strlen(source)});
}

bool dispatch(KilnGameplayEvent* ev) {
    const bool cancelable = (ev->flags & KILN_GAMEPLAY_F_CANCELABLE) != 0;
    if (!has_subscribers(ev->kind)) return (ev->flags & KILN_GAMEPLAY_F_CANCELED) != 0;
    ++S.dispatched;
    const int gf = g_events.attached() ? gate_field_of(ev->kind) : -1;
    kiln::gate::events::Dispatch gate_dispatch(g_events, ev, sizeof *ev);
    // Index loop: a subscriber may subscribe or unsubscribe (vector may grow; entries are only marked dead).
    for (size_t i = 0; i < g_subs.size(); ++i) {
        sweep_retired();  // an owner revoked meanwhile (any thread): its subscribers run no more
        Sub s = g_subs[i];
        if (!s.live || !(s.mask & (1u << ev->kind))) continue;
        uint32_t verdict = KILN_GAMEPLAY_KEEP;
        unsigned long code = 0;
        if (!seh_subscriber(s.fn, ev, s.user, &verdict, &code)) {
            KG_E("subscriber %llu faulted (0x%08lx) on event kind %u and was removed",
                 static_cast<unsigned long long>(s.handle), code, ev->kind);
            g_subs[i].live = false;
            recompute_mask();
            continue;
        }
        if (!cancelable) continue;
        if (verdict == KILN_GAMEPLAY_CANCEL) ev->flags |= KILN_GAMEPLAY_F_CANCELED;
        else if (verdict == KILN_GAMEPLAY_ALLOW) ev->flags &= ~KILN_GAMEPLAY_F_CANCELED;
        if (gf >= 0 && (verdict == KILN_GAMEPLAY_CANCEL || verdict == KILN_GAMEPLAY_ALLOW)) {
            KilnContentValue v{};
            v.type = KILN_CV_BOOL, v.i = verdict == KILN_GAMEPLAY_CANCEL ? 1 : 0, v.f = static_cast<double>(v.i);
            g_events.write(s.owner, static_cast<uint32_t>(gf), v, ev);
        }
    }
    return (ev->flags & KILN_GAMEPLAY_F_CANCELED) != 0;
}

namespace {

KilnResult KILN_CALL t_subscribe(KilnOwner owner, uint32_t mask, KilnGameplayFn f, void* user, KilnHandle* out) {
    if (!f || !mask) return KILN_ERR_INVALID_ARGUMENT;
    if (g_api->on_tick_thread && !g_api->on_tick_thread() && g_step != 0) return KILN_ERR_WRONG_THREAD;
    // bugs-1206: a revoked owner is refused; one revoked after this check is switched off by the next sweep (the list's
    // thread sweeps before every call, and the mark moves the epoch it compares)
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;
    if (!hooks_interest(mask,owner)) return KILN_ERR_UNAVAILABLE;
    Sub s{g_next_handle++, owner, mask, f, user, true};
    g_subs.push_back(s);
    recompute_mask();
    if (out) *out = s.handle;
    KG_I("subscriber %llu (owner %llu) for kinds 0x%x", static_cast<unsigned long long>(s.handle),
         static_cast<unsigned long long>(owner), mask);
    return KILN_OK;
}

KilnResult KILN_CALL t_unsubscribe(KilnHandle h) {
    for (auto& s : g_subs)
        if (s.handle == h && s.live) {
            s.live = false;
            recompute_mask();
            return KILN_OK;
        }
    return KILN_ERR_NOT_FOUND;
}

// bugs-1206 (services/owner_retire.h): the core revoked `owner`. The mark closes admission at once on any thread: the
// list's thread sweeps before it calls any subscriber (sweep_retired), so none of the owner's runs after this returns,
// and its later subscribe answers KILN_ERR_REVOKED. The sweep itself (switching them off as unsubscribe does, and the
// worker hooks' mask) runs on the list's thread: here when this is the tick thread, else from a task posted there.
void subs_owner_retired(KilnOwner) { sweep_retired(); }
void KILN_CALL subs_owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    kiln::retire::on_tick<&subs_owner_retired>(g_api, g_owner, owner);
}

bool tick_ok() { return !g_api->on_tick_thread || g_api->on_tick_thread() || g_step == 0; }

KilnResult KILN_CALL t_zone_add(KilnOwner owner, const KilnGameplayZone* z, uint32_t* out) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    uint32_t id = 0;
    const KilnResult rc = zone_add(owner, z, &id);
    if (out) *out = id;
    if (rc == KILN_OK) gate_noted(owner, "zone", {{"op", "add"}, {"deny", z ? z->deny : 0}}, {{"id", id}}, "Gameplay.Zones");
    return rc;
}
KilnResult KILN_CALL t_zone_update(uint32_t id, const KilnGameplayZone* z) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    const KilnOwner owner = zone_owner(id);  // the zone's own mod (the member takes no owner)
    const KilnResult rc = zone_update(id, z);
    if (rc == KILN_OK) gate_noted(owner, "zone", {{"op", "update"}, {"id", id}}, {{"id", id}}, "Gameplay.Zones");
    return rc;
}
KilnResult KILN_CALL t_zone_remove(uint32_t id) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    const KilnOwner owner = zone_owner(id);
    const KilnResult rc = zone_remove(id);
    if (rc == KILN_OK) gate_noted(owner, "zone", {{"op", "remove"}, {"id", id}}, {{"id", id}}, "Gameplay.Zones");
    return rc;
}
bool KILN_CALL t_zone_denies(KilnEntity player, KilnVec3 pos, uint32_t action, uint32_t* out_zone) {
    return zone_denies(player, pos, action, out_zone);
}
// since 0.2.0-dev.32.16: any thread that may read the zone snapshot (the tick thread, or a worker inside the step)
bool KILN_CALL t_zone_denies_sphere(KilnEntity player, KilnVec3 center, double radius, uint32_t action, uint32_t* out_zone) {
    const uint32_t z = zone_check_sphere(player, center, radius, action);
    if (out_zone) *out_zone = z == kZoneUndecided ? 0 : z;
    return z != 0;
}
KilnResult KILN_CALL t_inject(const KilnGameplayInject* r) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    const KilnResult rc = inject(r);
    if (rc == KILN_OK && r)  // the member names no owner: counted under kiln.gameplay
        gate_noted(0, "inject", {{"request", {{"kind", r->kind}, {"actor", r->actor}, {"target", r->target}, {"id", r->id}, {"amount", r->amount}}}},
                   nlohmann::json::object(), "kiln.gameplay inject (a caller without an owner)");
    return rc;
}
KilnResult KILN_CALL t_watch(KilnEntity e, bool on) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    return watch(e, on);
}

KilnResult KILN_CALL t_status(KilnGameplayStatus* out) {
    // Callers built before the entity fields existed pass the shorter size; they get the fields they know.
    if (!out || out->size < offsetof(KilnGameplayStatus, entity_hooks)) return KILN_ERR_INVALID_ARGUMENT;
    // Before the new Host's announcement, a status probe is a legacy consumer (including old OnBoot code).
    // Serve it conservatively now, so old callers do not disable themselves on a lazy false flag. A modern Host
    // announces before scanning; its readonly status probes keep idle groups untouched.
    hooks_world_started();
    std::lock_guard publication(hooks_publication());
    KilnGameplayStatus s{};
    s.size = sizeof s;
    s.intercept = F.intercept;
    s.emit = program_active();
    s.craft_hook = hooks_installed(KILN_GAMEPLAY_HOOK_CRAFT);
    hooks_status(&s);
    s.build_hooks = build_installed();
    s.build_hook_state = build_state();
    s.build_hook_mask = build_mask();
    const auto why = build_reason();
    std::snprintf(s.build_hook_reason, sizeof s.build_hook_reason, "%s", why.c_str());
    s.terraform_hook = hooks_installed(KILN_GAMEPLAY_HOOK_TERRAFORM);
    s.spawn_hook = hooks_installed(KILN_GAMEPLAY_HOOK_SPAWN);
    s.teleport = F.components;
    s.world = world() != 0;
    s.zones = static_cast<uint32_t>(zone_count());
    s.subscribers = subscriber_count();
    s.steps = S.steps;
    s.events_seen = S.events_seen;
    s.dispatched = S.dispatched;
    s.canceled = S.canceled;
    s.denied = S.denied.load();
    s.hook_records = S.hook_records;
    s.entity_hooks = entities_ready();
    s.discard = F.discard;
    discard_status(&s.discards_seen, &s.discards_canceled);
    entities_status(&s.entities_joined, &s.entities_left, &s.entities_filtered, &s.entity_categories);
    const uint32_t want = out->size;
    std::memcpy(out, &s, want < sizeof s ? want : sizeof s);
    out->size = want < sizeof s ? want : static_cast<uint32_t>(sizeof s);
    return KILN_OK;
}

KilnResult KILN_CALL t_entity_filter(uint32_t categories) { return entity_filter(categories); }

KilnResult KILN_CALL t_recipe(uint32_t id, KilnGameplayRecipe* out) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    return recipe(id, out);
}
KilnResult KILN_CALL t_workshop_recipes(uint32_t ws, uint32_t* out, uint32_t cap, uint32_t* n) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    return workshop_recipes(ws, out, cap, n);
}

std::string guid_text(const uint8_t* g) {
    if (!g) return {};
    char b[40];
    std::snprintf(b, sizeof b, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[0], g[1], g[2], g[3], g[4],
                  g[5], g[6], g[7], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    return b;
}

KilnResult KILN_CALL t_spawn_replace(KilnOwner owner, const uint8_t* from, const uint8_t* to, float chance) {
    const KilnResult rc = hooks_spawn_replace(owner, from, to, chance);
    if (rc == KILN_OK) {
        KG_I("spawn_replace (owner %llu): chance %.2f", static_cast<unsigned long long>(owner), chance);
        gate_noted(owner, "spawnRule", {{"from", guid_text(from)}, {"to", guid_text(to)}, {"chance", chance}}, nlohmann::json::object(),
                   "Gameplay.ReplaceNaturalSpawns");
    }
    return rc;
}

KilnResult KILN_CALL t_spawn_replace_clear(KilnOwner owner, uint32_t* out) {
    const uint32_t n = hooks_spawn_replace_clear(owner);
    if (out) *out = n;
    if (n) gate_noted(owner, "spawnRule", {{"clear", true}}, {{"removed", n}}, "Gameplay.ReplaceNaturalSpawns");
    return KILN_OK;
}

KilnResult KILN_CALL t_component_change(KilnOwner owner, KilnEntity e, uint32_t hash, const void* data, uint32_t size,
                                        uint32_t op) {
    if (!tick_ok()) return KILN_ERR_WRONG_THREAD;
    const KilnResult rc = component_change(owner, e, hash, data, size, op);
    if (rc == KILN_OK)
        gate_noted(owner, "offer", {{"entity", "e:" + std::to_string(e)}, {"op", op == KILN_GAMEPLAY_COMPONENT_ADD ? "add" : "remove"}, {"component", hash}},
                   nlohmann::json::object(), "Gameplay offers");
    return rc;
}

KilnResult KILN_CALL t_request_build(KilnOwner owner) { return build_request(owner) ? KILN_OK : KILN_ERR_UNAVAILABLE; }
// Kiln.Host reads this member by its offset (GameplayBuildDemand.Request: the host has no reference to Kiln.Gameplay).
static_assert(offsetof(KilnGameplayApi, request_build) == 8 + 15 * sizeof(void*) &&
                  offsetof(KilnGameplayApi, request_hooks) == offsetof(KilnGameplayApi, request_build) + sizeof(void*),
              "request_build remains the 16th member; request_hooks follows it");
static_assert(sizeof(KilnGameplayApi) == offsetof(KilnGameplayApi, zone_denies_sphere) + sizeof(void*),
              "zone_denies_sphere (since 0.2.0-dev.32.16) is appended last");

KilnResult KILN_CALL t_request_hooks(KilnOwner owner,uint32_t groups) {
    if(groups & ~KILN_GAMEPLAY_HOOK_ALL) return KILN_ERR_INVALID_ARGUMENT;
    return hooks_request(groups,owner) ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

const KilnGameplayApi kTable = {
    {sizeof(KilnGameplayApi), KILN_GAMEPLAY_VERSION},
    &t_subscribe,
    &t_unsubscribe,
    &t_zone_add,
    &t_zone_update,
    &t_zone_remove,
    &t_zone_denies,
    &t_inject,
    &t_watch,
    &t_status,
    &t_recipe,
    &t_workshop_recipes,
    &t_entity_filter,
    &t_spawn_replace,
    &t_spawn_replace_clear,
    &t_component_change,
    &t_request_build,
    &t_request_hooks,
    &t_zone_denies_sphere,
};

KilnHandle g_pre = 0, g_post = 0, g_late_pre = 0, g_build_world = 0;
void KILN_CALL on_build_world(const KilnWorldEvent* e, void*) {
    if (e->event == KILN_WORLD_STARTED) hooks_world_started(true);
    // the server world goes (a hosted game ends): its entity ids mean nothing in the next one. No Pre runs without a
    // server world, so on_pre's own "no world" branch cannot see this.
    if (e->event == KILN_WORLD_STOPPING && e->kind == KILN_WORLD_SERVER) protect_world_reset();
}

void KILN_CALL on_client_hooks_pre(const KilnTickInfo*,void*) { hooks_poll(); }

void KILN_CALL on_late_pre(const KilnTickInfo*, void*) { g_in_sim.store(true, std::memory_order_release); }

// KILN_GAMEPLAY_TICK: subscribers with bit 0 return their mask for this step's events.
void tick_subscribers() {
    bool changed = false;
    for (size_t i = 0; i < g_subs.size(); ++i) {
        sweep_retired();  // bugs-1206: an owner revoked meanwhile (any thread): its subscribers run no more
        Sub s = g_subs[i];
        if (!s.live || !(s.mask & 1u)) continue;
        KilnGameplayEvent ev;
        std::memset(&ev, 0, sizeof ev);
        ev.size = sizeof ev;
        ev.kind = KILN_GAMEPLAY_TICK;
        ev.step = g_step;
        uint32_t want = 0;
        unsigned long code = 0;
        if (!seh_subscriber(s.fn, &ev, s.user, &want, &code)) {
            KG_E("subscriber %llu faulted (0x%08lx) on the tick event and was removed",
                 static_cast<unsigned long long>(s.handle), code);
            g_subs[i].live = false;
            changed = true;
            continue;
        }
        hooks_interest(want,s.owner);
        const uint32_t m = want | 1u;
        if (m != s.mask) {
            g_subs[i].mask = m;
            changed = true;
        }
    }
    if (changed) recompute_mask();
}

void KILN_CALL on_pre(const KilnTickInfo* tick, void*) {
    (void)tick;
    g_in_sim.store(false, std::memory_order_release);
    static bool had_world = false;
    if (!world()) {
        if (had_world) {
            program_world_reset();
            protect_world_reset();
        }
        had_world = false;
        return;
    }
    had_world = true;
    ++g_step;
    // The managed host subscribes its Pre when it loads mods (first server steps); a Pre subscription made now is
    // appended after it (the core refreshes its list at the next step), so it marks the end of every Pre.
    if (g_step == 50 && !g_late_pre &&
        g_api->subscribe_tick(g_owner, KILN_TICK_PRE, &on_late_pre, nullptr, &g_late_pre) != KILN_OK)
        g_late_pre = 0;
    tick_subscribers();
    if (g_events.attached()) g_events.flush(zone_uses(), kZoneField);  // the zones' denials since the last Pre
    hooks_poll();
    g_in_step.store(false, std::memory_order_relaxed);
    zones_refresh();
    protect_refresh();  // the objects' snapshot is this step's before any check reads it
    declined_check("next Pre");
    declined_reset();
    if (F.intercept && intercept_wanted()) intercept_pre();
    teleport_pre();
    protect_pre();  // before discard_pre: a refused Destroy of another inventory's stack is consumed, so no ItemTossEvent
    discard_pre();
    g_in_step.store(true, std::memory_order_relaxed);
    if (!g_late_pre) g_in_sim.store(true, std::memory_order_release);  // until the late Pre exists
}

void KILN_CALL on_post(const KilnTickInfo* tick, void*) {
    (void)tick;
    g_in_sim.store(false, std::memory_order_release);
    g_in_step.store(false, std::memory_order_relaxed);
    if (!world()) return;
    declined_check("Post");
    hooks_post();
    entities_post();
    teleport_post();
    zones_retire();
    protect_post();
}

bool sym(const char* name, uintptr_t* out) {
    *out = 0;
    return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out != 0;
}
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

void resolve() {
    H.craft_request = ecs_hash("CraftRecipeEvent");
    H.accept_offer = ecs_hash("AcceptOfferedInteractionEvent");
    H.loot = ecs_hash("LootInteractionEvent");
    H.pickup = ecs_hash("PickupEvent");
    H.accepted = ecs_hash("InteractionAcceptedEvent");
    H.declined = ecs_hash("DeclinedInteraction");
    H.teleport = ecs_hash("Teleport");
    H.teleport_count = ecs_hash("TeleportCount");

    uintptr_t a = 0;
    cst("world.storage", &L.world_storage);
    if (sym("GetComponent", &a)) {
        fn.get_component = reinterpret_cast<Fns::GetComponentFn>(a);
        F.components = L.world_storage > 0;
    }
    if (sym("GetEntityTransform", &a)) {
        fn.get_transform = reinterpret_cast<Fns::GetTransformFn>(a);
        F.transforms = true;
    }
    if (feat("gameplay.intercept") && cst("gameplay/storage.pending", &L.pending) &&
        cst("gameplay/storage.pending_count", &L.pending_count) && cst("gameplay/buffer.used", &L.buffer_used) &&
        cst("gameplay/record.size", &L.record_size)) {
        cst("gameplay/buffer.stride", &L.buffer_stride);
        F.intercept = L.world_storage > 0 && L.buffer_stride >= 0x18 && L.record_size == 6 && L.buffer_used == 0x10;
        if (!F.intercept)
            KG_W("pending-event layout unexpected (record.size %lld, buffer.used %lld, stride %lld): intercept off",
                 static_cast<long long>(L.record_size), static_cast<long long>(L.buffer_used),
                 static_cast<long long>(L.buffer_stride));
    }
    if (feat("gameplay.queues")) {
        F.queues = cst("gameplay/storage.queues", &L.queues) && cst("gameplay/events.map.cap", &L.ev_cap) &&
                   cst("gameplay/events.map.count", &L.ev_count) && cst("gameplay/events.map.bits", &L.ev_bits) &&
                   cst("gameplay/events.map.keys", &L.ev_keys) && cst("gameplay/events.map.values", &L.ev_values);
    }
    if (feat("gameplay.emit") && sym("gameplay/EmitEvent", &a)) {
        fn.emit = reinterpret_cast<Fns::EmitFn>(a);
        uintptr_t p = 0, b = 0;
        if (sym("gameplay/JobProgramId", &p) && sym("gameplay/JobEventBuffer", &b)) {
            fn.job_program = reinterpret_cast<Fns::JobProgramIdFn>(p);
            fn.job_buffer = reinterpret_cast<Fns::JobBufferFn>(b);
            F.emit = true;
        }
    }
    if (feat("gameplay.craft")) F.craft = sym("gameplay/CraftRecipe", &fn.craft);
    if (F.craft && feat("gameplay.craft_phase")) {  // since 0.2.0-dev.29: an automated station's cycle is one CRAFTED
        int64_t flags = -1, ctx = -1, outputs = 0;
        if (cst("gameplay/craft.flags_frame", &flags) && cst("gameplay/craft.ctx_frame", &ctx) &&
            cst("gameplay/craft.outputs_only", &outputs) && flags > ctx && flags - ctx < 0x100 && outputs > 0 && outputs < 0x100) {
            L.craft_phase.flags_offset = flags - ctx;
            L.craft_phase.outputs_only = static_cast<uint32_t>(outputs);
        }
    }
    if (feat("gameplay.build")) {
        F.build = sym("gameplay/PlaceBlueprint", &fn.place_block) && sym("gameplay/PlaceProp", &fn.place_prop) &&
                  sym("gameplay/PlacePropBody", &fn.place_prop_body) && sym("gameplay/PlacePropFalse", &fn.place_prop_false) &&
                  sym("gameplay/PlacePropDone", &fn.place_prop_done) &&
                  sym("gameplay/PlacePropDoneFalse", &fn.place_prop_done_false) &&
                  sym("gameplay/DismantleBlock", &fn.dismantle) && sym("gameplay/DismantleBlock2", &fn.dismantle2) &&
                  sym("gameplay/PickUpProp", &fn.pick_up) && cst("gameplay/op.player", &L.op_player) &&
                  L.op_player > 0 && L.op_player < 0x1000;
    }
    if (feat("gameplay.terraform")) {
        F.terraform = sym("gameplay/TerraformImpact", &fn.terraform) && cst("gameplay/impact.arg_offset", &L.arg_offset) &&
                      cst("gameplay/impact.arg_base", &L.arg_base) && cst("gameplay/impact.arg_stride", &L.arg_stride);
    }
    if (feat("gameplay.spawn"))
        F.spawn = sym("gameplay/QueueSpawn", &fn.queue_spawn) && sym("gameplay/RandomSpawnerSpawnRet", &fn.spawner_ret);
    if (feat("gameplay.discard"))
        F.discard = F.components && cst("gameplay/pi.item.version", &L.pi_item_version) &&
                    cst("gameplay/pi.item.type", &L.pi_item_type) && cst("gameplay/pi.item.slot", &L.pi_item_slot) &&
                    cst("gameplay/scpi.item", &L.scpi_item) && cst("gameplay/pi.transfer.version", &L.pi_tr_version) &&
                    cst("gameplay/pi.transfer.type", &L.pi_tr_type) && cst("gameplay/pi.transfer.slot", &L.pi_tr_slot) &&
                    cst("gameplay/scpi.transfer", &L.scpi_tr);
    protect_resolve();
    cst("gameplay/teleport.applied", &L.tp_applied);
    cst("gameplay/teleport.find_ground", &L.tp_find_ground);
    cst("gameplay/teleport.target_entity", &L.tp_target_entity);
}

const KilnUiTickApi* g_compat_ui=nullptr;
KilnHandle g_compat_menu=0;
void KILN_CALL on_compat_menu(uint64_t,void*) {
    // on_ready precedes CLR startup. The first game UI frame is after CLR returned and before Host's menu loader,
    // since our subscription was registered first. No additional UI hook is installed by subscribing here.
    hooks_world_started();
    g_compat_ui->unsubscribe(g_compat_menu);
    g_compat_menu=0;
}
// A group refused for unchecked threads during play goes in at the next no-world moment: a client's menu frame.
KilnHandle g_no_world=0;
void KILN_CALL on_no_world_frame(uint64_t,void*) {
    if(g_compat_ui->in_menu && !g_compat_ui->in_menu()) return;  // a world steps: not now
    hooks_poll_no_world();
}
void KILN_CALL on_ready(void*) {
    g_compat_ui=static_cast<const KilnUiTickApi*>(g_api->service(kstr(KILN_UI_TICK_SERVICE),1));
    if(g_compat_ui && g_compat_ui->header.size>=sizeof(KilnUiTickApi) && g_compat_ui->subscribe && g_compat_ui->unsubscribe)
        g_compat_ui->subscribe(g_owner,&on_compat_menu,nullptr,&g_compat_menu);

    const auto* players = static_cast<const KilnPlayersApi*>(
        g_api->service(KilnStr{KILN_PLAYERS_SERVICE, sizeof(KILN_PLAYERS_SERVICE) - 1}, 1));
    zones_set_players_service(players);
    if (!players) KG_W("kiln.players is unavailable: zones allow nobody by Steam ID (admins neither)");
    const auto* spawn = static_cast<const KilnSpawnApi*>(
        g_api->service(KilnStr{KILN_SPAWN_SERVICE, sizeof(KILN_SPAWN_SERVICE) - 1}, 1));
    hooks_set_spawn_service(spawn);
    entities_set_spawn_service(spawn);
    protect_set_services(players, spawn);
    if (!spawn) KG_W("kiln.spawn is unavailable: canceling a natural spawn cannot destroy it");
    const auto* w = g_api->service(KilnStr{KILN_WORLD_SERVICE, sizeof(KILN_WORLD_SERVICE) - 1}, 1);
    if (F.intercept || F.emit) {
        events::current = events::resolve(kiln::game_enum::types(g_api));
        const std::pair<const char*, const events::Body*> bodies[] = {{"craft requests", &events::current.craft},
            {"interaction requests", &events::current.accept}, {"loot requests", &events::current.loot},
            {"pickup observations", &events::current.pickup}, {"accepted interactions", &events::current.accepted},
            {"declined interactions", &events::current.declined}};
        for (const auto& [name, body] : bodies)
            if (!body->ok()) KG_W("%s are unavailable: %s (other event kinds stay as they were)", name, body->why);
    }
    program_register(w);
    const auto* gi = static_cast<const KilnGateInternalApi*>(
        g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof(KILN_GATE_INTERNAL_SERVICE) - 1}, KILN_GATE_INTERNAL_VERSION));
    const auto* gp = static_cast<const KilnGateApi*>(g_api->service(KilnStr{KILN_GATE_SERVICE, sizeof(KILN_GATE_SERVICE) - 1}, KILN_GATE_VERSION));
    if (g_events.attach(gi, gp, g_owner)) KG_I("kiln.gameplay: its decisions are event:Gameplay writes of the Gate");
    else KG_W("kiln.gameplay: the Gate did not take event:Gameplay (its decisions are not counted per mod)");
}

}  // namespace

bool hooks_watch_no_world(bool on) {
    if(!g_compat_ui || g_compat_ui->header.size<sizeof(KilnUiTickApi) || !g_compat_ui->subscribe || !g_compat_ui->unsubscribe)
        return false;  // no UI tick (a dedicated server): nothing to wait for in this process
    if(on && !g_no_world && g_compat_ui->subscribe(g_owner,&on_no_world_frame,nullptr,&g_no_world)!=KILN_OK) g_no_world=0;
    if(!on && g_no_world) { g_compat_ui->unsubscribe(g_no_world); g_no_world=0; }
    return !on || g_no_world!=0;
}
}  // namespace kg

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    using namespace kg;
    if (api->abi_version != KILN_ABI_VERSION || api->size < sizeof(KilnApi)) return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    info->id = KilnStr{KILN_GAMEPLAY_SERVICE, sizeof(KILN_GAMEPLAY_SERVICE) - 1};
    info->version = KilnStr{"1", 1};
    info->on_ready = &on_ready;
    info->on_unload = [](void*) { kiln::retire::shut_down(); };  // bugs-1206: no owner-retiring task runs after the exit
    resolve();
    recipes_init();
    hooks_install();
    const bool entity_hooks = entities_install();
    KilnHandle client_hooks=0;
    api->subscribe_world_tick(owner,KILN_WORLD_CLIENT,KILN_TICK_PRE,&on_client_hooks_pre,nullptr,&client_hooks);
    if (api->subscribe_world(owner, &on_build_world, nullptr, &g_build_world) != KILN_OK) {
        KG_E("kiln.gameplay: cannot observe first world for host compatibility");
        return KILN_ERR_UNAVAILABLE;
    }
    if (api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &g_pre) != KILN_OK ||
        api->subscribe_tick(owner, KILN_TICK_POST, &on_post, nullptr, &g_post) != KILN_OK) {
        KG_E("kiln.gameplay: no tick subscription; the service is unavailable");
        return KILN_ERR_UNAVAILABLE;
    }
    KG_I("kiln.gameplay: intercept %s (queues %s), emit %s, "
         "discard %s, components %s, transforms %s, craft phase %s; hashes craft %08x accept %08x loot %08x "
         "pickup %08x accepted %08x declined %08x",
         F.intercept ? "on" : "off", F.queues ? "on" : "off", F.emit ? "on" : "off", F.discard ? "on" : "off",
         F.components ? "on" : "off", F.transforms ? "on" : "off",
         L.craft_phase.known() ? "on (an automated station's cycle is one CRAFTED)" : "off (a station's cycle reports twice)",
         H.craft_request, H.accept_offer, H.loot, H.pickup, H.accepted, H.declined);
    if (!F.intercept && !F.craft && !F.build && !F.terraform && !F.spawn && !F.components && !entity_hooks)
        return KILN_ERR_UNAVAILABLE;
    if (!kiln::retire::attach(api, owner, &subs_owner_retiring))
        KG_W("kiln.gameplay: kiln.hooks has no owner cleanup: a revoked owner's subscribers stay until it unsubscribes");
    const KilnResult rc = api->register_service(owner, KilnStr{KILN_GAMEPLAY_SERVICE, sizeof(KILN_GAMEPLAY_SERVICE) - 1}, &kTable);
    if (rc == KILN_OK && protect_register(owner) != KILN_OK) KG_W("kiln.gameplay.protect could not be published");
    if (rc == KILN_OK && hammer_register(owner) != KILN_OK) KG_W("kiln.gameplay.hammer could not be published");
    return rc;
}
