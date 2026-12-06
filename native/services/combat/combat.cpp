// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat registers the Gate's creatureState kind: gate_binder.cpp, creature_state.h)
// kiln.combat: health, hits, invulnerability and combat events on the server world.
//
// Engine path (docs/re/combat.md): impact programs queue HitCandidates (0x150 B) in impact::ImpactSystem's pending
// array; the program impact_hit_conclusion (#511, SYSTEM, the only consumer) dedupes them per (root target, impact),
// then calls applyHitToEntity per target and per ImpactHierarchy parent; that function changes Health through attrAdd,
// flags the killing blow and emits the HitEvent clients see. The program `death` (#38) turns Health < 1 into the
// Actor's dead bit and an EntityDiedEvent on the next step; network_health_attribute copies Health into the
// replicated NetworkHealth every step.
//
// Kiln hooks two functions:
//  - impact_hit_conclusion's update: before the original runs (worker thread, the program owns the ImpactSystem), it
//    takes the step's entity hits out of the list when the listener wants to see them first (held one step), puts
//    back the hits the listener decided on in the previous Pre, and appends damage() requests.
//  - applyHitToEntity: drops damage hits on invulnerable entities, and records health before/after (DAMAGED events,
//    the killing blow's attacker for the death event, damage() results).
// EntityDiedEvents are read by an own SYSTEM program registered through kiln.world (events_in EntityDiedEvent).
// The villager guard (villager_guard.h, kiln.combat.villagers, since 0.2.0-dev.31.33): in a start with villager combat
// bodies, applyHitToEntity's hook also drops hits on civilian, downed or untargetable villagers and hits of villagers on
// the players' side (and every hit of a downed one), and turns a lethal hit on a fighting villager into a downing at 1 health;
// Pre puts every villager with a body below 1 back to 1, set_health never takes one below 1, and kiln.decisions' native
// death guard skips his death. Without that backstop no hit lands on a villager and set_mode refuses FIGHTING.
// The listener (managed Kiln.Combat) is called once per step in Pre, where every decision is applied.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "attr_table.h"
#include "combat_internal.h"
#include "../../core/src/entity_stamp.h"
#include "max_health_core.h"
#include "gate_binder.h"
#include "damage_core.h"
#include "hold_filter.h"
#include "reflected_hit.h"
#include "inline_hit.h"
#include "../owner_retire.h"
#include "inline_hit_layout.h"
#include "environment_damage.h"
#include "villager_guard.h"
#include "kiln_api.h"
#include "kiln_hook.hpp"
#include "safetyhook.hpp"  // Context only: mid handlers keep their safetyhook::Context& signature
#include "services/kiln_assets.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat.h"
#include "services/kiln_component_changes.h"
#include "services/kiln_creature_control.h"
#include "services/kiln_decisions.h"
#include "services/kiln_pets.h"
#include "services/kiln_spawn.h"
#include "services/kiln_types.h"
#include "services/kiln_villager_guard.h"
#include "services/kiln_world.h"

using namespace kc;
namespace kc::speed {  // action_speed.cpp: kiln.combat.speed, published by this plugin too
void boot(const KilnApi* api, KilnOwner owner);
void on_ready();
}  // namespace kc::speed
namespace kc::hostility {  // hostility.cpp: kiln.combat.hostility (Kiln.PlayerHostility), published by this plugin too
void boot(const KilnApi* api, KilnOwner owner);
void on_ready();
}  // namespace kc::hostility
namespace kc::shelter {  // shelter.cpp: kiln.combat.shelter (Combat.Shelter), published by this plugin too
void boot(const KilnApi* api, KilnOwner owner, bool hits);
void on_ready();
bool any();
bool drops_hit(uintptr_t world, const uint8_t* hit, int32_t change);
void pre(uintptr_t world);
void world_reset();
}  // namespace kc::shelter
namespace kc::damage {  // damage.cpp: kiln.combat.damage (Combat.OnDamageCalculated), published by this plugin too
void boot(const KilnApi* api, KilnOwner owner, bool hits, bool (*pending_index)(uintptr_t record, uint32_t* index));
Landings land_step(uint8_t* data, uint64_t count, const HitLayout& layout, bool (*already_hit)(void* user, uint32_t impact, uint32_t target),
               void* user);
}  // namespace kc::damage
static_assert(sizeof(KilnCombatEvent) == 144, "KilnCombatEvent layout (managed mirror: Kiln.Combat/Native.cs)");
static_assert(sizeof(KilnAttributeIds) == 28 && sizeof(KilnAttributeValue) == 40, "attribute layouts (managed mirror: Kiln.Combat/Native.cs)");

namespace {

constexpr const char* kName = "kiln.combat";
constexpr uint32_t kKilnImpactTag = 0xCB000000u;  // impact ids of damage() hits: 0xCBxxxxxx
constexpr uint64_t kKillMemorySteps = 750;        // ~30 s: a killing blow names the killer of a death this recent
constexpr uint64_t kStatusSteps = 1500;           // ~60 s: hit_status keeps finished requests this long
constexpr uint64_t kDyingSteps = 50;              // a candidate not marked dead within ~2 s survived
constexpr uint64_t kCorpseSteps = 750;            // ~30 s: loot containers near a corpse count as its drops
constexpr uint32_t kMaxImpactsPerTarget = 4;      // the conclusion's per-target impact map holds 4 (docs/re/combat.md)
constexpr uint32_t kPlayerSlots = 16;             // dedicated server: player entities are slot + 1
constexpr uint32_t kDestroyOnLootHash = fnv1a("keen::ecs::DestroyOnLoot");
constexpr uint32_t kInventoryHash = fnv1a("keen::ecs::Inventory");
// ExperienceSource {lastHitPlayerId +0, xpMod +4}: combat_experience_source sets lastHitPlayerId from each HitEvent whose
// root source is a player (or a player's summon or guard) and gives a death's XP to it; a hit from no one leaves it.
constexpr uint32_t kExperienceSourceHash = fnv1a("keen::ecs::ExperienceSource");

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;

void logf(int32_t level, const char* fmt, ...) {
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}
#define LOGE(...) logf(KILN_LOG_ERROR, __VA_ARGS__)
#define LOGW(...) logf(KILN_LOG_WARN, __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, __VA_ARGS__)

// ---- feature state ----
bool g_health_ok = false, g_hits_ok = false, g_deaths_ok = false;
// The HitCandidate's two transforms a damage request writes (reflected_hit.h), by name from the build's reflection at
// on_ready (resolve_reflected). ok false: damage() refuses alone.
DamageLayout DL;
bool g_falls_ok = false, g_regen_ok = false, g_attr_ok = false;
kiln::RawHook g_conclusion_hook, g_apply_hook;
kiln::MidHook2 g_fall_check_hook, g_fall_store_hook, g_regen_hook, g_attr_hook;
const KilnWorldApi* g_world_api = nullptr;
const KilnSpawnApi* g_spawn_api = nullptr;
KilnHandle g_died_program = 0;
int32_t g_died_slot = -1;
bool g_watch_all = false;  // lab switch (<data>/kiln.combat/watch-all): RESPAWNED for every revived victim

std::atomic<uintptr_t> g_world{0};
std::atomic<void*> g_registry{nullptr};  // impact::AttributeRegistry
std::atomic<void*> g_system{nullptr};    // impact::ImpactSystem
std::atomic<uint64_t> g_step{0};
std::atomic<uint64_t> g_pre_runs{0};

// ---- the villager guard (villager_guard.h) ----
constexpr uint32_t kDynamicNpcHash = fnv1a("keen::ecs::DynamicActiveNpcState");  // a villager (0x9E65507A)
vguard::Table g_vg;
std::atomic<bool> g_vg_on{false};     // hit hook and health functions in: row combat.villager_guard
std::atomic<bool> g_vg_armed{false};  // this start made combat bodies (row villagers.combat.body): the rules run
bool g_vg_arm_checked = false;        // tick: the body row was read (at the first Pre with a server world)
std::atomic<bool> g_vg_backstop{false};  // kiln.decisions' death guard holds (vguard::backstop_live): hits land on him only then
bool g_vg_backstop_set = false;           // tick: set_death_guard took Kiln's guard
bool g_vg_backstop_told = false;          // tick: its loss was logged
uint64_t g_vg_pres = 0;                   // tick: Pre runs since the guard was armed (the scans below)
constexpr uint64_t kVgScanEvery = 25;     // Pre runs between scans for villagers with a body and backstop checks (~1 s)
std::vector<uint32_t> g_vg_bodies;        // tick: the villagers with a body the last scan found (the Pre floor's civilians)
std::mutex g_vg_mu;                         // the backstop's skipped deaths, to put back to 1 in Pre
std::vector<uint32_t> g_vg_skipped;         // g_vg_mu
std::string g_vg_detail;                    // tick: why not armed / no backstop
std::string g_vg_off;                       // why the guard is off (written before the game runs, read-only after)
std::atomic<uint64_t> c_vg_drop_on{0}, c_vg_drop_by{0}, c_vg_clamped{0}, c_vg_floors{0}, c_vg_backstops{0};

// ---- listener ----
std::atomic<KilnCombatListenerFn> g_listener{nullptr};
std::atomic<void*> g_listener_user{nullptr};
std::atomic<uint32_t> g_interest{0};
std::atomic<bool> g_holding{false};
// The listener's return sets the whole mask each step, and it worked that mask out before a handler added on another
// thread existed. What widen_interest added since the listener was called is kept here and put back in when the
// return is taken (both under this lock), or holding went off again right after Events.On had returned.
std::mutex g_interest_mu;
uint32_t g_widened = 0;
HoldFilter g_hold_filter;  // g_mu: the entities the handlers watch (hold_filter, since 0.2.0-dev.27); off: hold every hit
std::atomic<uint64_t> c_unheld{0};  // hits the filter let through without holding (logged with the filter)

// ---- counters ----
std::atomic<uint64_t> c_seen{0}, c_held{0}, c_released{0}, c_canceled{0}, c_modified{0}, c_kiln{0}, c_god{0},
    c_god_restored{0}, c_deaths{0}, c_delivered{0}, c_game_died{0}, c_deferred{0}, c_drops{0}, c_drops_canceled{0}, c_repeats{0};
std::atomic<uint64_t> c_falls{0}, c_falls_canceled{0}, c_falls_modified{0}, c_regen{0}, c_regen_canceled{0}, c_attr{0},
    c_attr_corrected{0}, c_kb{0}, c_kb_modified{0};

struct HitBuf {
    alignas(16) uint8_t b[kMaxHit];
};
struct Held {
    uint64_t id;
    uint64_t step;
    uint64_t request;  // damage() id for AS_GAME_HIT requests, else 0
    HitBuf rec;
    float damage_parts[KILN_DAMAGE_TYPES] = {};
};
struct Request {
    uint64_t id;
    KilnOwner owner;
    uint32_t flags;
    bool deferred;  // already counted in c_deferred
    HitBuf rec;
};
struct Kill {
    uint32_t attacker, source;
    uint64_t step;
    uint8_t origin;
    uint32_t flags;
};
struct ReqState {
    KilnHitStatus st;
    uint64_t step_req, step_done;
    KilnOwner owner;
};

std::mutex g_mu;  // everything below
std::vector<Held> g_held_new;  // taken from the pending list during this step's conclusion
std::vector<Held> g_release;   // decided in Pre; put back in the next conclusion
std::vector<Request> g_requests;
std::unordered_map<uint64_t, ReqState> g_req_state;
std::unordered_map<uint32_t, uint64_t> g_req_by_impact;
std::vector<uint64_t> g_injected;  // damage() requests put into the list by the running conclusion
std::vector<KilnCombatEvent> g_damaged;
std::unordered_map<uint32_t, Kill> g_kills;
std::vector<uint32_t> g_died;                                           // the game's EntityDiedEvents
std::unordered_map<uint32_t, uint64_t> g_dying;                         // may have died (killing blow, set 0) -> step
std::unordered_map<uint32_t, uint64_t> g_reported;                      // DIED sent -> step (until alive again)
std::unordered_map<uint32_t, uint64_t> g_watch;                         // dead players -> step they died
struct Corpse {
    KilnVec3 at;
    uint64_t step;
    uint32_t killer;
    bool baseline = true;                     // next scan records what was already there
    std::unordered_set<uint32_t> before;      // loot entities near it at death (never reported)
    std::unordered_set<uint32_t> sighted;     // seen once; reported on the next scan
    std::unordered_set<uint32_t> reported;
};
std::unordered_map<uint32_t, Corpse> g_corpses;
std::unordered_map<uint32_t, std::unordered_set<KilnOwner>> g_god;     // invulnerable -> holders
std::unordered_map<uint32_t, int32_t> g_god_floor;                      // last health seen
std::atomic<uint32_t> g_god_count{0};
// The Gate's state of god mode (creatureState.invulnerable, gate_binder.cpp): forced on is the sentinel holder below in g_god;
// forced off is an entry here (the old holders of Combat.SetInvulnerable are overridden while it lasts). Under g_mu.
constexpr KilnOwner kGateGodHolder = ~KilnOwner{0};
std::unordered_set<uint32_t> g_god_off;
std::atomic<uint32_t> g_god_off_count{0};
// Fall damage held for the listener: seen in fall_damage_infliction (worker) with its pct zeroed, reported in Pre,
// decided, and applied by the same program in the next step (docs/re/combat.md "Fall damage").
struct FallHeld {
    uint32_t entity;
    float pct, dist;
    uint64_t step;
};
struct FallDecision {
    bool canceled;
    float orig_pct;   // the game's fraction (restored, negated, after the infliction: the game's "applied" mark)
    float pct;        // the fraction to apply now (orig_pct, or the decided amount converted)
    uint64_t step;
};
std::vector<FallHeld> g_fall_held;
std::unordered_map<uint32_t, FallDecision> g_fall_decided;
std::atomic<uint32_t> g_fall_pending{0};  // entries in g_fall_decided + g_fall_held (workers skip their lock at 0)
struct RegenRec {
    uint32_t entity;
    int32_t amount;
};
std::vector<RegenRec> g_regen;  // health_recharge points withheld this step (re-added in Pre)
struct AttrRec {
    uint32_t entity;
    int32_t before, after;
};
std::vector<AttrRec> g_attr;    // changeAttributeValue health gains of this step
uint64_t g_next_id = 1;
uint32_t g_next_impact = 1;

template <typename T>
T& at(uint8_t* p, int64_t off) {
    return *reinterpret_cast<T*>(p + off);
}
template <typename T>
T get(const uint8_t* p, int64_t off) {
    T v;
    std::memcpy(&v, p + off, sizeof v);
    return v;
}

// The pending-hit push's default transform of a fresh record: identity rotation, unit scale, at the origin.
WorldTransform identity_transform() {
    WorldTransform t{};
    t.rot.w = 1.0f;
    t.scale[0] = t.scale[1] = t.scale[2] = 1.0f;
    return t;
}

bool on_tick() { return g_api->on_tick_thread(); }
uintptr_t world() { return g_world.load(std::memory_order_acquire); }
const void* registry() { return g_registry.load(std::memory_order_acquire); }

// kiln.component_changes (since 0.2.0-dev.29, chapter 07 S7): Kiln's own writes of a watched attribute (set_health and
// heal, god mode's restore, the decided regeneration and heal corrections, attribute set/add of Stamina and Mana) tell
// it the whole component before and after, so a watch reports them as Kiln's ("kiln.combat"). Found at on_ready.
const KilnComponentChangesApiV1* g_changes = nullptr;
struct NotedWrite {
    uint32_t index, entity, hash, size = 0;
    uint8_t before[KILN_WATCH_MAX_BYTES];
    // copies only when the service may watch this entity's component (its lock-free filter)
    NotedWrite(uint32_t idx, uint32_t e, uint32_t h) : index(idx && kiln_component_watched(g_changes, e, idx) ? idx : 0), entity(e), hash(h) {
        uint64_t n = 0;
        const void* p = index ? component(world(), hash, entity, &n) : nullptr;
        if (p && n >= 1 && n <= KILN_WATCH_MAX_BYTES && copy_bytes(before, p, n)) size = static_cast<uint32_t>(n);
    }
    void done() const {
        if (!size) return;
        uint64_t n = 0;
        uint8_t after[KILN_WATCH_MAX_BYTES];
        const void* p = component(world(), hash, entity, &n);
        if (p && n == size && copy_bytes(after, p, n)) kiln_component_write(g_changes, g_owner, index, entity, before, after, size, 0, "kiln.combat");
    }
};
// add_health with the note above (every health write of this service goes through it).
bool add_health_noted(uint32_t entity, uint8_t* comp, int32_t delta) {
    const NotedWrite note(KILN_WATCH_HEALTH, entity, kHealthHash);
    const bool ok = add_health(registry(), comp, delta);
    if (ok) note.done();
    return ok;
}
bool is_player_id(uint32_t e) { return e >= 1 && e <= 1023; }

bool god_has(uint32_t e) {
    if (g_god_count.load(std::memory_order_relaxed) == 0) return false;
    std::lock_guard lock(g_mu);
    return g_god.count(e) != 0 && (g_god_off_count.load(std::memory_order_relaxed) == 0 || !g_god_off.count(e));
}

// A villager with a combat body: the game's villager component and Health (no vanilla villager has Health). Any thread
// that may read components (the hit hook, the death boundary, the tick).
bool villager_body(uint32_t e) {
    return e && world() && component(world(), kDynamicNpcHash, e) != nullptr && component(world(), kHealthHash, e) != nullptr;
}

bool position_of(uint32_t e, KilnVec3* out) {
    WorldTransform t{};
    if (!transform(world(), e, &t)) return false;
    *out = KilnVec3{fixed_to_m(t.pos[0]), fixed_to_m(t.pos[1]), fixed_to_m(t.pos[2])};
    return true;
}

KilnCombatEvent blank(uint32_t kind) {
    KilnCombatEvent ev{};
    ev.size = sizeof ev;
    ev.kind = kind;
    ev.health_before = ev.health_after = ev.health_max = -1;
    ev.step = g_step.load();
    return ev;
}

void fill_from_hit(KilnCombatEvent& ev, const uint8_t* r) {
    // the four entities the hold filter tests (hold_filter.h): a held hit's event names the watched entity
    const HitEntities e = hit_entities(r, H);
    ev.target = e.target;
    ev.part = e.part;
    ev.attacker = e.attacker;
    ev.source = e.source;
    ev.hit_flags = get<uint32_t>(r, H.flags);
    ev.damage_types = get<uint16_t>(r, HitOffsets::damage_types);
    ev.reaction = get<uint16_t>(r, HitOffsets::reaction);
    ev.attack_category = get<uint8_t>(r, HitOffsets::attack_category);
    ev.weapon_category = static_cast<uint8_t>(get<uint32_t>(r, HitOffsets::weapon_category));
    ev.impact_id = get<uint32_t>(r, H.impact);
    ev.origin = (ev.impact_id & 0xFF000000u) == kKilnImpactTag ? KILN_ORIGIN_KILN : KILN_ORIGIN_GAME;
    ev.is_player = is_player_id(ev.target);
    const float* p = reinterpret_cast<const float*>(r + HitOffsets::position);
    ev.position = KilnVec3{p[0], p[1], p[2]};
    const float* d = reinterpret_cast<const float*>(r + HitOffsets::direction);
    ev.direction = KilnVec3{d[0], d[1], d[2]};
    ev.push_back = get<uint8_t>(r, HitOffsets::push_back);
}

// ============================================================================ the conclusion hook (worker thread) ==

void finalize_kill(HitBuf& r) {
    // KILN_DAMAGE_KILL: the amount is the target's health right now (the conclusion owns Health writes).
    int32_t cur = 0, max = 0;
    const uint32_t target = get<uint32_t>(r.b, H.target);
    if (read_health(world(), registry(), target, &cur, &max) && cur > 0) at<int32_t>(r.b, H.health_change) = -cur;
}

bool inject(void* sys, const HitBuf& r) {
    uint8_t* slot = alloc_hit(sys);
    if (!slot) return false;
    return copy_bytes(slot, r.b, static_cast<size_t>(H.size));
}

// The repeatable hits this kiln.combat holds or puts back in this conclusion (g_mu held): their impacts count as having hit.
PendingImpacts pending_impacts() {
    PendingImpacts p;
    for (const auto& h : g_held_new) p.add(h.rec.b, H, HitOffsets::ignore_consecutive);
    for (const auto& h : g_release) p.add(h.rec.b, H, HitOffsets::ignore_consecutive);
    return p;
}

void before_conclusion(void* sys, const kc::damage::Landings& parts) {
    std::lock_guard lock(g_mu);
    const uint64_t step = g_step.load();
    if (g_holding.load()) {
        const PendingImpacts pending = pending_impacts();
        uint8_t* data = nullptr;
        uint64_t count = 0;
        if (read_list(sys, &data, &count) && count) {
            // the step's entity hits first: the filter holds whole merge groups (hold_filter.h HoldFilter::hold)
            std::vector<uint8_t> kinds;
            std::vector<const uint8_t*> hits;
            kinds.reserve(count);
            for (uint64_t i = 0; i < count; ++i) {
                uint8_t kind = 0xFF;
                if (!read_u8(data + i * H.size + H.kind, &kind)) break;  // unreadable: the rest is dropped, as before
                kinds.push_back(kind);
                if (kind == 0) hits.push_back(data + i * H.size);
            }
            const std::vector<bool> hold = g_hold_filter.hold(hits, H);
            uint64_t kept = 0;
            size_t next_hit = 0;
            for (uint64_t i = 0; i < kinds.size(); ++i) {
                uint8_t* rec = data + i * H.size;
                if (kinds[i] == 0 && !hold[next_hit++]) {
                    c_unheld.fetch_add(1, std::memory_order_relaxed);
                } else if (kinds[i] == 0 && consecutive_repeat(rec, H, HitOffsets::ignore_consecutive, [&](uint32_t imp, uint32_t e) {
                               return already_hit(sys, imp, e) || pending.contains(imp, e);
                           })) {
                    // a repeat of an impact that already hit the target, or whose earlier hit on it is held or put back
                    // now (in the game's own step it would have landed already): dropped, as the conclusion would in
                    // that step. Held, it would be judged a step later, after a zone's timer may have cleared the
                    // impact's hits, and land unreported (kiln#174); kept, the conclusion would keep one of it and the
                    // put-back hit by size.
                    c_repeats.fetch_add(1, std::memory_order_relaxed);
                    continue;
                } else if (kinds[i] == 0) {  // entity hit: hold it for the listener
                    Held h{g_next_id++, step, 0, {}};
                    if (copy_bytes(h.rec.b, rec, static_cast<size_t>(H.size))) {
                        const uint64_t key = hit_group(rec, H);
                        for (const auto& p : parts)
                            if (p.group == key) { std::memcpy(h.damage_parts, p.final_value, sizeof h.damage_parts); break; }
                        g_held_new.push_back(h);
                        c_held.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }
                }
                if (kept != i) move_bytes(data + kept * H.size, rec, static_cast<size_t>(H.size));
                ++kept;
            }
            if (kept != count) write_count(sys, kept);
        }
    }
    // Hits held earlier that no Pre has looked at for two steps (listener gone, Pre not running) go back unchanged.
    for (auto it = g_held_new.begin(); it != g_held_new.end();) {
        if (step > it->step + 2) {
            g_release.push_back(*it);
            it = g_held_new.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& h : g_release) {
        if (inject(sys, h.rec)) c_released.fetch_add(1, std::memory_order_relaxed);
        if (h.request) {
            auto s = g_req_state.find(h.request);
            if (s != g_req_state.end() && s->second.st.state == KILN_HIT_HELD) {
                s->second.st.state = KILN_HIT_QUEUED;
                g_injected.push_back(h.request);
            }
        }
    }
    g_release.clear();
    // Impacts per root target already in the list: the conclusion applies at most kMaxImpactsPerTarget per target.
    std::unordered_map<uint32_t, std::unordered_set<uint32_t>> impacts;
    if (!g_requests.empty()) {
        uint8_t* data = nullptr;
        uint64_t count = 0;
        if (read_list(sys, &data, &count))
            for (uint64_t i = 0; i < count && i < 4096; ++i) {
                uint32_t t = 0, rt = 0, imp = 0;
                uint8_t kind = 0xFF;
                const uint8_t* rec = data + i * H.size;
                if (!read_u8(rec + H.kind, &kind) || kind != 0 || !read_u32(rec + H.target, &t) ||
                    !read_u32(rec + H.root_target, &rt) || !read_u32(rec + H.impact, &imp))
                    continue;
                impacts[rt ? rt : t].insert(imp);
            }
        for (const auto& h : g_held_new) {  // this step's held hits come back next step, together with those below
            if (h.step != step) continue;
            const uint32_t t = get<uint32_t>(h.rec.b, H.target), rt = get<uint32_t>(h.rec.b, H.root_target);
            impacts[rt ? rt : t].insert(get<uint32_t>(h.rec.b, H.impact));
        }
    }
    std::vector<Request> later;
    for (auto& q : g_requests) {
        const uint32_t target = get<uint32_t>(q.rec.b, H.target);
        auto& set = impacts[target];
        if (set.size() >= kMaxImpactsPerTarget) {
            if (!q.deferred) c_deferred.fetch_add(1, std::memory_order_relaxed);
            q.deferred = true;
            later.push_back(q);
            continue;
        }
        set.insert(get<uint32_t>(q.rec.b, H.impact));
        if ((q.flags & KILN_DAMAGE_KILL)) finalize_kill(q.rec);
        const bool as_game = (q.flags & KILN_DAMAGE_AS_GAME_HIT) && g_holding.load();
        if (as_game && !g_hold_filter.wants(q.rec.b, H)) c_unheld.fetch_add(1, std::memory_order_relaxed);
        if (as_game && g_hold_filter.wants(q.rec.b, H)) {
            g_held_new.push_back(Held{g_next_id++, step, q.id, q.rec});
            c_held.fetch_add(1, std::memory_order_relaxed);
            auto s = g_req_state.find(q.id);
            if (s != g_req_state.end()) s->second.st.state = KILN_HIT_HELD;
            continue;
        }
        if (inject(sys, q.rec)) {
            g_injected.push_back(q.id);
        } else {
            auto s = g_req_state.find(q.id);
            if (s != g_req_state.end()) s->second.st.state = KILN_HIT_DROPPED, s->second.step_done = step;
        }
    }
    g_requests.swap(later);
}

void after_conclusion() {
    std::lock_guard lock(g_mu);
    const uint64_t step = g_step.load();
    for (uint64_t id : g_injected) {
        auto s = g_req_state.find(id);
        if (s == g_req_state.end() || s->second.st.state != KILN_HIT_QUEUED) continue;
        s->second.st.state = KILN_HIT_DROPPED;  // the conclusion did not apply it (target gone, no handleHits, deduped)
        s->second.step_done = step;
        s->second.st.steps = static_cast<uint32_t>(step - s->second.step_req);
    }
    g_injected.clear();
}

// kiln.combat.damage: the step's fresh pending list (nothing held, released or injected yet) gets the damage handlers
// first, so the hold, EntityHurtEvent and the conclusion see their decisions (damage.cpp land_step; no lock of ours held
// while a handler runs).
bool damage_pending_index(uintptr_t record, uint32_t* index) {
    uint8_t* data = nullptr;
    uint64_t count = 0;
    KilnDamageHit h{};
    if (!read_list(g_system.load(std::memory_order_acquire), &data, &count) ||
        !kc::damage::bind_pending(h, record, reinterpret_cast<uintptr_t>(data), count, H.size)) return false;
    *index = h.reserved0;
    return true;
}
struct LandCtx {
    void* sys;
    const PendingImpacts* pending;
};
bool damage_already_hit(void* user, uint32_t impact, uint32_t target) {
    const auto* c = static_cast<const LandCtx*>(user);
    return already_hit(c->sys, impact, target) || c->pending->contains(impact, target);
}
kc::damage::Landings damage_land(void* sys) {
    uint8_t* data = nullptr;
    uint64_t count = 0;
    if (!read_list(sys, &data, &count)) return {};
    kc::damage::HitLayout layout;
    layout.size = H.size, layout.kind = H.kind, layout.flags = H.flags, layout.health_change = H.health_change;
    layout.ignore_consecutive = HitOffsets::ignore_consecutive;
    static_cast<HitFields&>(layout) = H;  // the captured entity fields
    PendingImpacts pending;
    {
        std::lock_guard lock(g_mu);
        pending = pending_impacts();
    }
    const LandCtx ctx{sys, &pending};
    return kc::damage::land_step(data, count, layout, &damage_already_hit, const_cast<LandCtx*>(&ctx));
}

kc::inlinehit::Callbacks g_inline_callbacks;
void inline_caps();
kc::inlinehit::Layout g_inline_layout;
std::atomic<bool> g_inline_on{false},g_inline_faulted{false};
thread_local kc::inlinehit::Once t_inline_once;
uint64_t g_env_fog_at=0;uint32_t g_env_fog_size=0;int64_t g_env_death=-1;bool g_env_fog=false;

void __fastcall hk_conclusion(void* ctx) {
    t_inline_once.reset();
    void* sys = g_system.load(std::memory_order_acquire);
    const auto parts = sys ? damage_land(sys) : kc::damage::Landings{};
    if (sys) before_conclusion(sys, parts);
    g_conclusion_hook.call<void>(ctx);
    if (sys) after_conclusion();
}

// kiln.creature_control's retired-root deny (19d §4.4, §5.2): a hit whose root is a quarantined or retired controlled
// body of this world is denied whole, of every kind (entity, terrain, building), before any other policy and before the
// original: no health change, HitEvent, reaction or aggro. root_policy is a POD call; no lock is held here. Looked up
// in on_ready; absent (no kiln-creature-control.dll), nothing changes.
std::atomic<const KilnCreatureControlApi*> g_control{nullptr};
std::atomic<uint64_t> c_root_denied{0};
bool root_denied(const uint8_t* hit) {
    const KilnCreatureControlApi* cc = g_control.load(std::memory_order_acquire);
    uint32_t root = 0;
    if (!cc || !read_u32(hit + H.root_source, &root) || !root) return false;
    KilnSessionInfo s{};
    s.size = sizeof s;
    if (g_api->session(&s) != KILN_OK || !s.worlds[KILN_WORLD_SERVER]) return false;
    return cc->root_policy(s.sessions[KILN_WORLD_SERVER], root) != 0;
}

// kiln.pets' target rule (dev.32, 19d §4.4/§5.3): every hit a guarded pet body is part of, as root or target, is asked of
// the pets' native safety module before any other policy and before kind != entity passes through: one rule for damage,
// reaction, knockback and aggro, with the final health change and the current health of both ends (an allowed lethal hit on
// a pet is latched and denied there). What the module needs of the game is read here, at this worker-safe seam: the
// players' and enemy AI's components and the faction (keen::ecs::Faction, 1 byte), each guarded; nothing is read for a hit
// no pet is part of. Looked up in on_ready; absent (no kiln-creature-control.dll of dev.32), nothing changes.
std::atomic<const KilnPetsApi*> g_pets{nullptr};
std::atomic<uint64_t> c_pet_denied{0};
constexpr uint32_t kFactionHash = fnv1a("keen::ecs::Faction");                     // 0xA1F30F21, 1 byte: faction +0
constexpr uint32_t kPlayerInputHash = fnv1a("keen::ecs::PlayerInput");             // 0xFB4F945A
constexpr uint32_t kEnemyAiHash = fnv1a("keen::ecs::DynamicEnemy01BehaviorState"); // private; the broker's enemy_ai test
static_assert(kFactionHash == 0xA1F30F21u && kPlayerInputHash == 0xFB4F945Au);

uint8_t pet_class(uintptr_t w, uint32_t e, uint8_t* faction) {
    *faction = KILN_PET_FACTION_UNKNOWN;
    if (!w || !e) return 0;
    uint8_t cls = KILN_PET_CLASS_KNOWN;
    if (component(w, kPlayerInputHash, e)) cls |= KILN_PET_CLASS_PLAYER;
    if (component(w, kEnemyAiHash, e)) cls |= KILN_PET_CLASS_ENEMY_AI;
    uint64_t size = 0;
    const void* f = component(w, kFactionHash, e, &size);
    uint8_t v = 0;
    if (f && size >= 1 && read_u8(f, &v)) *faction = v;
    return cls;
}

bool pets_denied(const uint8_t* hit) {
    const KilnPetsApi* pets = g_pets.load(std::memory_order_acquire);
    if (!pets) return false;
    uint32_t root = 0, target = 0, source = 0;
    if (!read_u32(hit + H.root_source, &root) || !read_u32(hit + H.target, &target)) return false;
    KilnSessionInfo s{};
    s.size = sizeof s;
    if (g_api->session(&s) != KILN_OK || !s.worlds[KILN_WORLD_SERVER]) return false;
    const uint64_t epoch = s.sessions[KILN_WORLD_SERVER];
    if (!pets->involved(epoch, root) && !pets->involved(epoch, target)) return false;
    read_u32(hit + H.source, &source);
    KilnPetHitQuery q{};
    q.size = sizeof q;
    q.world_epoch = epoch;
    q.root_source = root;
    q.source = source;
    q.target = target;
    uint32_t flags = 0, word = 0, aggro = 0;
    uint8_t kind = 0xFF;
    read_u32(hit + H.flags, &flags);
    q.hit_flags = flags;
    if (read_u8(hit + H.kind, &kind)) q.hit_kind = kind;
    else q.hit_kind = 0xFF;
    if (!read_u32(hit + H.health_change, reinterpret_cast<uint32_t*>(&q.health_change))) q.health_change = 0;
    if (read_u32(hit + HitOffsets::reaction, &word)) {
        q.reaction = static_cast<uint16_t>(word & 0xFFFFu);
        q.pushback = static_cast<uint8_t>((word >> 16) & 0xFFu);
    }
    // a forced interrupt reacts; a build whose reflection lacks ForceInterrupt (HB 0) counts every hit as one: the pet's
    // rule then sees the hit as harmful rather than missing an interrupt
    if (!HB.force_interrupt || (flags & HB.force_interrupt)) q.reaction = q.reaction ? q.reaction : 1;
    if (read_u32(hit + HitOffsets::aggro, &aggro)) std::memcpy(&q.aggro, &aggro, sizeof q.aggro);
    int32_t cur = -1, max = -1;
    q.root_health = root && read_health(world(), registry(), root, &cur, &max) ? cur : -1;
    cur = -1;
    q.target_health = target && read_health(world(), registry(), target, &cur, &max) ? cur : -1;
    q.root_class = pet_class(world(), root, &q.root_faction);
    q.target_class = pet_class(world(), target, &q.target_faction);
    return pets->hit_policy(&q) == KILN_PET_HIT_DENY;
}

uint8_t inline_class(uint32_t entity) {
    if(!entity)return 0;
    if(entity<=0x3fe)return 1; // EMF reserved player ids; PlayerInput need not be present
    if(kc::inlinehit::template_component(world(),entity))return 3;
    return component(world(),kHealthHash,entity)?2:0;
}
int32_t inline_health(uint32_t entity) {
    int32_t cur=-1,max=-1;if(read_health(world(),registry(),entity,&cur,&max))return cur;
    const auto* p=static_cast<const uint8_t*>(kc::inlinehit::template_component(world(),entity));
    uint16_t value=0;const auto at=g_inline_layout.destructible_health;const auto size=g_inline_layout.destructible_bytes;
    return p && at<=size && size-at>=2 && copy_bytes(&value,p+at,2)?value:-1;
}
bool environment_read(KilnEntity entity,uint32_t kind,kc::environment::Snapshot*out){
    int32_t current=0,maximum=0;
    if(!read_health(world(),registry(),entity,&current,&maximum))return false;
    *out={};out->health=current;
    if(kind==2){
        uint64_t bytes=0;const auto*p=static_cast<const uint8_t*>(component(world(),fnv1a("keen::ecs::EnvironmentSensor"),entity,&bytes));
        uint8_t fog=0;
        if(g_env_fog && p && bytes==g_env_fog_size && read_u8(p+g_env_fog_at,&fog)){
            out->instant_known=true;out->instant=fog==g_env_death;
        }
    }else{out->instant_known=true;out->instant=kind==4 && entity>0x3fe;}
    return true;
}
bool inline_before(uint8_t* hit) {
    using namespace kc::inlinehit;
    if(!g_inline_on.load() || g_inline_faulted.load() || !g_inline_callbacks.any())return false;
    std::array<uint8_t,kMaxHit> record{};const auto& layout=g_inline_layout;
    if(layout.bytes>record.size() || !copy_bytes(record.data(),hit,layout.bytes)){g_inline_faulted=true;return false;}
    if(record[layout.at[Kind]]!=0){t_inline_once.reset();return false;}
    auto h=facts(layout,record.data());
    bool applies=true;uint64_t size=0;uint8_t handles=1;
    const auto* cf=static_cast<const uint8_t*>(component(world(),fnv1a("keen::ecs::CombatFlags"),h.part,&size));
    if(cf && layout.handles<=size && size-layout.handles>=1 && read_u8(cf+layout.handles,&handles))applies=handles!=0;
    if(!t_inline_once.should_fire(hit,h.impact,h.part,read<uint32_t>(record.data(),layout.at[From]),applies))return false;
    h.health_before=inline_health(h.part);if(h.health_before<0 && h.part!=h.target)h.health_before=inline_health(h.target);
    h.attacker_class=inline_class(h.attacker);h.target_class=inline_class(h.target);
    h.from_mod=(h.impact&0xff000000u)==kKilnImpactTag;
    const uint32_t weapon=read<uint32_t>(record.data(),layout.at[WeaponEntity]);
    const auto* item=static_cast<const uint8_t*>(component(world(),fnv1a("keen::ecs::ItemState"),weapon,&size));
    if(item && layout.item<=size && size-layout.item>=4)read_u32(item+layout.item,&h.weapon_item);
    KilnInlineHitChange change{};change.size=sizeof change;change.amount=h.amount;change.stamina=h.stamina;change.reaction=h.reaction;
    g_inline_callbacks.run(h,change,&kc::inlinehit::guarded);
    if(change.cancel)return true;
    if(change.amount==h.amount && change.stamina==h.stamina && change.reaction==h.reaction)return false;
    changed(layout,change,record.data());
    if(!copy_bytes(hit,record.data(),layout.bytes)){g_inline_faulted=true;return true;}
    return false;
}

void __fastcall hk_apply_hit(uint8_t* prop, void* handle, void* ctx, uint8_t* hit) {
    struct NotePropagation {uint8_t* out;~NotePropagation(){t_inline_once.note(out && *out!=0);}} note{prop};
    if(inline_before(hit)) {
        if(prop)*prop=0;
        uint32_t impact=0;
        if(read_u32(hit+H.impact,&impact) && (impact&0xff000000u)==kKilnImpactTag) {
            std::lock_guard lock(g_mu);
            if(auto r=g_req_by_impact.find(impact);r!=g_req_by_impact.end())
                if(auto state=g_req_state.find(r->second);state!=g_req_state.end()) {
                    state->second.st.state=KILN_HIT_DROPPED;state->second.step_done=g_step.load();
                }
        }
        return; // no original, health/stamina, event, reaction, aggro or credit
    }
    const bool retired_root = root_denied(hit);
    const bool pet_denied = !retired_root && pets_denied(hit);
    if (pet_denied && c_pet_denied.fetch_add(1, std::memory_order_relaxed) == 0) LOGI("a hit was denied by a pet's target rule");
    if (retired_root || pet_denied) {
        if (prop) *prop = 0;
        // a Kiln request (Combat.Damage) ends Dropped, as at the god-mode seam: the hit never happened
        uint32_t impact = 0;
        if (read_u32(hit + H.impact, &impact) && (impact & 0xFF000000u) == kKilnImpactTag) {
            std::lock_guard lock(g_mu);  // bookkeeping only: the original is not called on this path
            if (auto r = g_req_by_impact.find(impact); r != g_req_by_impact.end()) {
                auto st = g_req_state.find(r->second);
                if (st != g_req_state.end() && st->second.st.state == KILN_HIT_QUEUED) {
                    st->second.st.state = KILN_HIT_DROPPED;
                    st->second.step_done = g_step.load();
                }
            }
        }
        if (retired_root && c_root_denied.fetch_add(1, std::memory_order_relaxed) == 0) LOGI("a hit of a retired or quarantined root was denied");
        return;
    }
    uint32_t target = 0, impact = 0, flags = 0;
    uint8_t kind = 0xFF;
    int32_t hc = 0;
    const bool readable = read_u32(hit + H.target, &target) && read_u8(hit + H.kind, &kind) &&
                          read_u32(hit + H.health_change, reinterpret_cast<uint32_t*>(&hc)) &&
                          read_u32(hit + H.impact, &impact) && read_u32(hit + H.flags, &flags);
    if (!readable || kind != 0) {
        g_apply_hook.call<void>(prop, handle, ctx, hit);
        return;
    }
    c_seen.fetch_add(1, std::memory_order_relaxed);
    const bool kiln = (impact & 0xFF000000u) == kKilnImpactTag;
    // the shelter (shelter.cpp): a hit of a creature not on the players' side on a sheltered player never happens, as on
    // a civilian villager below; a bit test while any player is sheltered, nothing otherwise
    if (hc <= 0 && kc::shelter::any() && kc::shelter::drops_hit(world(), hit, hc)) {
        if (prop) *prop = 0;
        if (kiln) {
            std::lock_guard lock(g_mu);
            if (auto r = g_req_by_impact.find(impact); r != g_req_by_impact.end()) {
                auto st = g_req_state.find(r->second);
                if (st != g_req_state.end() && st->second.st.state == KILN_HIT_QUEUED) {
                    st->second.st.state = KILN_HIT_DROPPED;
                    st->second.step_done = g_step.load();
                }
            }
        }
        return;  // no health or stamina change, no HitEvent, no reaction
    }
    // the villager guard: before god mode and before the original, so a dropped hit never happened
    vguard::Facts vf;
    vguard::Verdict verdict = vguard::Verdict::Pass;
    int32_t vg_before = 0;
    uint32_t vg_attacker = 0;
    if (g_vg_armed.load(std::memory_order_acquire) && hc <= 0) {
        read_u32(hit + H.root_source, &vg_attacker);
        vf.target = target;
        vf.change = hc;
        vf.attacker_villager = vg_attacker && vg_attacker != target && villager_body(vg_attacker);
        if (vf.attacker_villager) {
            if (const void* fc = component(world(), kFactionHash, target)) vf.target_faction_known = read_u8(fc, &vf.target_faction);
            vf.attacker_mode = static_cast<uint8_t>(g_vg.mode(vg_attacker, nullptr));
        }
        vf.backstop = g_vg_backstop.load(std::memory_order_acquire);
        vf.target_villager = villager_body(target);
        int32_t max = 0;
        if (vf.target_villager && read_health(world(), registry(), target, &vg_before, &max)) {
            vf.health = vg_before;
            vf.mode = g_vg.mode(target, &vf.flags);
        } else {
            vf.target_villager = false;
        }
        int32_t clamped = hc;
        verdict = vguard::decide(vf, &clamped);
        if (verdict == vguard::Verdict::DropByVillager || verdict == vguard::Verdict::DropOnVillager) {
            (verdict == vguard::Verdict::DropOnVillager ? c_vg_drop_on : c_vg_drop_by).fetch_add(1, std::memory_order_relaxed);
            if (prop) *prop = 0;
            if (kiln) {
                std::lock_guard lock(g_mu);
                if (auto r = g_req_by_impact.find(impact); r != g_req_by_impact.end()) {
                    auto st = g_req_state.find(r->second);
                    if (st != g_req_state.end() && st->second.st.state == KILN_HIT_QUEUED) {
                        st->second.st.state = KILN_HIT_DROPPED;
                        st->second.step_done = g_step.load();
                    }
                }
            }
            return;  // the hit never happened: no health change, no HitEvent, no reaction
        }
        if (verdict == vguard::Verdict::Clamp) {
            at<int32_t>(hit, H.health_change) = clamped;  // what the original applies: he keeps 1 health
            hc = clamped;
        }
    }
    if (hc < 0 && god_has(target)) {
        c_god.fetch_add(1, std::memory_order_relaxed);
        if (kiln) {
            std::lock_guard lock(g_mu);
            if (auto r = g_req_by_impact.find(impact); r != g_req_by_impact.end()) {
                auto s = g_req_state.find(r->second);
                if (s != g_req_state.end() && s->second.st.state == KILN_HIT_QUEUED) {
                    s->second.st.state = KILN_HIT_DROPPED;
                    s->second.step_done = g_step.load();
                }
            }
        }
        return;  // the hit never happened (no health change, no HitEvent, no reaction)
    }
    const uint32_t interest = g_interest.load(std::memory_order_relaxed);
    const bool track = hc != 0 && (kiln || (interest & (KILN_COMBAT_MASK(KILN_COMBAT_DAMAGED) |
                                                         KILN_COMBAT_MASK(KILN_COMBAT_DIED))));
    int32_t before = -1, after = -1, max = -1;
    if (track && !read_health(world(), registry(), target, &before, &max)) before = -1;
    g_apply_hook.call<void>(prop, handle, ctx, hit);
    if (verdict == vguard::Verdict::Clamp) {
        int32_t now = -1, m = 0;
        read_health(world(), registry(), target, &now, &m);
        vguard::Downed d;
        d.entity = target, d.attacker = vg_attacker, d.health_before = vg_before, d.damage = -hc, d.health_after = now, d.step = g_step.load();
        g_vg.downed(d);
        if (c_vg_clamped.fetch_add(1, std::memory_order_relaxed) == 0)
            LOGI("villager guard: a lethal hit on villager %u (by %u) left him at %d health; he is downed", target, vg_attacker, now);
    }
    if (!track) return;
    if (before >= 0 && !read_health(world(), registry(), target, &after, &max)) after = -1;
    const bool killing = before > 0 && after >= 0 && after <= 0;
    std::lock_guard lock(g_mu);
    if (killing) {
        uint32_t attacker = 0, source = 0;
        read_u32(hit + H.root_source, &attacker);
        read_u32(hit + H.source, &source);
        g_kills[target] = Kill{attacker, source, g_step.load(), static_cast<uint8_t>(kiln ? KILN_ORIGIN_KILN : KILN_ORIGIN_GAME),
                               flags};
        g_dying[target] = g_step.load();
    }
    if (kiln) {
        if (auto r = g_req_by_impact.find(impact); r != g_req_by_impact.end()) {
            auto s = g_req_state.find(r->second);
            if (s != g_req_state.end() && s->second.st.state == KILN_HIT_QUEUED) {
                s->second.st.state = KILN_HIT_APPLIED;
                s->second.st.health_before = before;
                s->second.st.health_after = after;
                s->second.st.killing_blow = killing;
                s->second.step_done = g_step.load();
                s->second.st.steps = static_cast<uint32_t>(s->second.step_done - s->second.step_req);
                c_kiln.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    if (before >= 0 && (interest & KILN_COMBAT_MASK(KILN_COMBAT_DAMAGED)) && g_damaged.size() < 20000) {
        KilnCombatEvent ev = blank(KILN_COMBAT_DAMAGED);
        HitBuf copy;
        if (copy_bytes(copy.b, hit, static_cast<size_t>(H.size))) fill_from_hit(ev, copy.b);
        ev.target = target;  // the entity whose health changed (each hierarchy level reports itself)
        ev.amount = after >= 0 ? before - after : -hc;
        ev.health_before = before;
        ev.health_after = after;
        ev.health_max = max;
        ev.lethal = killing;
        if (killing) ev.hit_flags |= HB.killing_blow;  // 0 on a build without WasKillingBlow: `lethal` still says it
        ev.id = g_next_id++;
        g_damaged.push_back(ev);
    }
}

// ============================================================================ death program (worker thread) =====

void KILN_CALL died_each(KilnProgramCtx*, uint64_t* iter, KilnEntity, void*) {
    if (g_died_slot < 0) return;
    uint32_t ids[512];
    uint32_t n = 0;
    if (!walk_died_queue(reinterpret_cast<const uint8_t*>(iter[g_died_slot]), ids, 512, &n) || n == 0) return;
    std::lock_guard lock(g_mu);
    for (uint32_t i = 0; i < n; ++i)
        if (g_died.size() < 20000) g_died.push_back(ids[i]);
}

// ============================================================================ falls, regeneration, attribute heals (worker threads)

uint32_t seh_current_entity(void* program_ctx) {
    __try {
        uint32_t id = 0;
        const uint32_t* p = E.current_entity(program_ctx, &id);
        return p ? *p : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

float* seh_fall_pct(uintptr_t rbp) {
    __try {
        auto* dfd = *reinterpret_cast<uint8_t**>(rbp + E.fall_frame);
        return dfd ? reinterpret_cast<float*>(dfd + E.fall_pct) : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

struct FallRestore {
    uintptr_t dfd = 0;
    float value = 0;
};
thread_local FallRestore tl_fall_restore;

// fall_damage_infliction, per FallDamage entity, before `if (DynamicFallDamage.pct <= 0) skip`.
void hk_fall_check(safetyhook::Context& c) {
    const bool want = (g_interest.load(std::memory_order_relaxed) & KILN_COMBAT_MASK(KILN_COMBAT_FALL)) != 0 &&
                      g_listener.load(std::memory_order_relaxed);
    if (!want && g_fall_pending.load(std::memory_order_relaxed) == 0) return;
    float* pct = seh_fall_pct(c.rbp);
    if (!pct) return;
    const float v = *pct;
    if (v <= 0 && g_fall_pending.load(std::memory_order_relaxed) == 0) return;
    const uint32_t e = seh_current_entity(reinterpret_cast<void*>(c.r15));
    if (!e) return;
    std::lock_guard lock(g_mu);
    if (auto d = g_fall_decided.find(e); d != g_fall_decided.end()) {
        const FallDecision f = d->second;
        g_fall_decided.erase(d);
        g_fall_pending.fetch_sub(1, std::memory_order_relaxed);
        if (f.canceled) {
            *pct = -f.orig_pct;  // what the game leaves after applying it: the next calculation yields 0
        } else {
            *pct = f.pct;        // applied by the original code below; its sign flip is replaced by -orig_pct
            tl_fall_restore = FallRestore{reinterpret_cast<uintptr_t>(pct) - static_cast<uintptr_t>(E.fall_pct), -f.orig_pct};
        }
        return;
    }
    if (v <= 0 || !want) return;
    for (const FallHeld& h : g_fall_held)
        if (h.entity == e) {
            *pct = 0;  // still waiting for the listener
            return;
        }
    if (g_fall_held.size() >= 4096) return;
    g_fall_held.push_back(FallHeld{e, v, pct[-1], g_step.load()});
    g_fall_pending.fetch_add(1, std::memory_order_relaxed);
    *pct = 0;  // skipped this step: no damage, no landing sequence, no sign flip
}

// fall_damage_infliction, the store of the flipped pct (movss [rax+pct], xmm6): keep the game's own "applied" value
// when Kiln applied a different amount.
void hk_fall_store(safetyhook::Context& c) {
    FallRestore& r = tl_fall_restore;
    if (!r.dfd) return;
    if (c.rax == r.dfd) c.xmm6.f32[0] = r.value;
    r.dfd = 0;
}

// health_recharge, before `Health[current] += points`: the points are withheld and re-added in Pre after the listener.
void hk_regen(safetyhook::Context& c) {
    if (!(g_interest.load(std::memory_order_relaxed) & KILN_COMBAT_MASK(KILN_COMBAT_HEAL)) ||
        !g_listener.load(std::memory_order_relaxed))
        return;
    const int32_t amount = static_cast<int32_t>(c.rax & 0xFFFFFFFFu);
    if (amount <= 0) return;
    const uint32_t e = seh_current_entity(reinterpret_cast<void*>(c.r13));
    if (!e) return;
    {
        std::lock_guard lock(g_mu);
        if (g_regen.size() >= 20000) return;
        g_regen.push_back(RegenRec{e, amount});
    }
    c.rax &= ~static_cast<uintptr_t>(0xFFFFFFFFu);  // add 0 (the attribute recalculation still runs)
}

// changeAttributeValue, its record of a Health/Stamina/Mana change (ebx attribute, edi entity, r13d old, r14d new).
void hk_attr(safetyhook::Context& c) {
    if (!(g_interest.load(std::memory_order_relaxed) & KILN_COMBAT_MASK(KILN_COMBAT_HEAL))) return;
    if (static_cast<uint32_t>(c.rbx) != kAttrHealth) return;
    const int32_t before = static_cast<int32_t>(c.r13 & 0xFFFFFFFFu), after = static_cast<int32_t>(c.r14 & 0xFFFFFFFFu);
    if (after <= before) return;
    std::lock_guard lock(g_mu);
    if (g_attr.size() < 20000) g_attr.push_back(AttrRec{static_cast<uint32_t>(c.rdi), before, after});
}

// ============================================================================ Pre (tick thread) ==================

bool seh_call_listener(KilnCombatListenerFn fn, KilnCombatEvent* ev, uint32_t n, void* user, uint32_t* out) {
    __try {
        *out = fn(ev, n, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The world the singletons below belong to (tick thread). A new server world (a client hosting again) re-reads them
// at its first Pre, before its first conclusion: never the previous world's ImpactSystem or AttributeRegistry.
uintptr_t g_bound_world = 0;

// Per-world state ends with its server world (docs/kiln/client.md, "For service authors"): a client can host several
// worlds one after another, and entity ids repeat (the host's player is entity 1 in every world). Held hits and
// damage requests of the old world never reach the next one's ImpactSystem; deaths, kills, corpses, god-mode holds and
// falls are forgotten. Runs on the server world's thread (its destroy, or the next world's first Pre), so no conclusion
// or program of that world runs meanwhile.
void max_health_world_reset();  // max health section below
void max_health_pre();

void reset_world(const char* why) {
    size_t held = 0, requests = 0, gods = 0, tracked = 0;
    {
        std::lock_guard lock(g_mu);
        held = g_held_new.size() + g_release.size();
        requests = g_requests.size();
        gods = g_god.size();
        tracked = g_dying.size() + g_reported.size() + g_watch.size() + g_corpses.size() + g_kills.size();
        const uint64_t step = g_step.load();
        for (auto& [id, s] : g_req_state)
            if (s.st.state != KILN_HIT_APPLIED && s.st.state != KILN_HIT_DROPPED)
                s.st.state = KILN_HIT_DROPPED, s.step_done = step;
        g_held_new.clear();
        g_release.clear();
        g_requests.clear();
        g_injected.clear();
        g_damaged.clear();
        g_kills.clear();
        g_died.clear();
        g_dying.clear();
        g_reported.clear();
        g_watch.clear();
        g_corpses.clear();
        g_god.clear();
        g_god_floor.clear();
        g_god_count.store(0);
        g_god_off.clear();
        g_god_off_count.store(0);
        g_fall_held.clear();
        g_fall_decided.clear();
        g_fall_pending.store(0);
        g_regen.clear();
        g_attr.clear();
    }
    g_vg.clear();
    g_vg_bodies.clear();
    {
        std::lock_guard l(g_vg_mu);
        g_vg_skipped.clear();
    }
    kc::damage::world_reset();
    kc::shelter::world_reset();  // every shelter hold ends with its world
    g_registry.store(nullptr);
    g_system.store(nullptr);
    g_world.store(0, std::memory_order_release);
    g_bound_world = 0;
    kc::gatebind::world_reset();
    max_health_world_reset();
    LOGI("server world closed (%s): %zu held hit(s) and %zu damage request(s) dropped, %zu god-mode hold(s) and %zu "
         "tracked entit(ies) forgotten; waiting for the next server world", why, held, requests, gods, tracked);
}

void KILN_CALL on_world_event(const KilnWorldEvent* ev, void*) {
    if (ev && ev->kind == KILN_WORLD_SERVER && ev->event == KILN_WORLD_STOPPING) {
        kc::environment::world_closed();
        if (g_bound_world) reset_world("the game is closing it");
    }
}

void refresh_singletons(uintptr_t w) {
    static uint64_t last = 0;
    const uint64_t step = g_step.load();
    if (w == g_bound_world && g_registry.load() && g_system.load() && step < last + 250) return;
    last = step;
    g_bound_world = w;
    auto get_s = [&](const char* n) {
        return reinterpret_cast<void*>(g_api->singleton(w, KilnStr{n, std::strlen(n)}));
    };
    void* reg = get_s("impact::AttributeRegistry");
    void* sys = get_s("impact::ImpactSystem");
    if (reg != g_registry.load() || sys != g_system.load()) {
        LOGI("world singletons: AttributeRegistry %p, ImpactSystem %p", reg, sys);
        g_registry.store(reg);
        g_system.store(sys);
    }
}

void god_floors() {
    if (g_god_count.load() == 0) return;
    std::vector<std::pair<uint32_t, int32_t>> fix;
    {
        std::lock_guard lock(g_mu);
        for (auto& [e, floor] : g_god_floor) {
            if (g_god_off.count(e)) continue;  // the Gate forced god mode off (creatureState.invulnerable)
            int32_t cur = 0, max = 0;
            if (!read_health(world(), registry(), e, &cur, &max)) continue;
            if (cur < floor)
                fix.emplace_back(e, floor);
            else
                floor = cur;
        }
    }
    for (auto [e, floor] : fix) {
        auto* comp = static_cast<uint8_t*>(component(world(), kHealthHash, e));
        int32_t *pc = nullptr, *pm = nullptr;
        if (!comp || !health_slots(registry(), comp, &pc, &pm)) continue;
        int32_t cur = 0, max = 0;
        read_health(world(), registry(), e, &cur, &max);
        const int32_t want = std::min(floor, max);
        if (want > cur && add_health_noted(e, comp, want - cur)) c_god_restored.fetch_add(1);
    }
}

// ---- the villager guard in Pre (tick thread) ----
// kiln.decisions' native death guard: a villager with a combat body whose health reached 0 is not marked dead in this step;
// the Pre after puts him back to 1. Runs on the death program's thread: component reads only.
uint32_t KILN_CALL vg_death_guard(uint64_t, uint32_t entity, int32_t) {
    if (!g_vg_armed.load(std::memory_order_acquire) || !villager_body(entity)) return KILN_DEATH_GUARD_PASS;
    {
        std::lock_guard l(g_vg_mu);
        if (g_vg_skipped.size() < 4096) g_vg_skipped.push_back(entity);
    }
    if (c_vg_backstops.fetch_add(1, std::memory_order_relaxed) == 0)
        LOGW("villager guard: villager %u reached 0 health at the death boundary (not through a hit); his death is skipped and he is put back to 1", entity);
    return KILN_DEATH_GUARD_SKIP;
}

// The backstop's state, from set_death_guard's answer and kiln.decisions' rows (a fault or a refused hook lowers them later).
// Tick. `why`: the reason when set_death_guard was not taken (empty otherwise).
void villager_backstop_check(const std::string& why = std::string()) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    auto state = [&](const char* name, bool* found) {
        KilnCapRow r{};
        r.size = sizeof r;
        *found = caps && caps->find && caps->find(KilnStr{name, std::strlen(name)}, &r) == KILN_OK;
        return *found ? r.state : 0u;
    };
    bool gf = false, df = false;
    const uint32_t guards = state("decisions.native_guards", &gf), death = state("events.death", &df);
    const bool live = vguard::backstop_live(g_vg_backstop_set, gf, guards, df, death);
    g_vg_backstop.store(live, std::memory_order_release);
    if (live) {
        g_vg_backstop_told = false;
        return;
    }
    g_vg_detail = "no death backstop, so no villager fights (no hit lands on one): " +
                  (!why.empty() ? why
                   : !g_vg_backstop_set ? std::string("kiln.decisions did not take Kiln's native death guard")
                   : !gf || guards != vguard::kCapAvailable ? std::string("decisions.native_guards is off (kiln.decisions faulted, or the death hook was refused)")
                                                            : std::string("events.death is off (the death hook could not go in)"));
    if (!g_vg_backstop_told) LOGW("villager guard: %s", g_vg_detail.c_str());
    g_vg_backstop_told = true;
}

void villager_guard_arm() {
    g_vg_arm_checked = true;
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    KilnCapRow r{};
    r.size = sizeof r;
    static const char kBody[] = "villagers.combat.body";
    const bool bodies = caps && caps->find && caps->find(KilnStr{kBody, sizeof kBody - 1}, &r) == KILN_OK && r.state == KILN_CAP_AVAILABLE;
    if (!bodies) {
        g_vg_detail = "no villager combat bodies in this start";
        return;
    }
    if (!g_vg_on.load()) {
        g_vg_detail = "villager combat bodies are here and the guard is off";  // kiln.content does not make them then: not reached
        LOGE("villager guard: %s", g_vg_detail.c_str());
        return;
    }
    g_vg_armed.store(true, std::memory_order_release);
    // the death boundary's backstop, when kiln.decisions has the native guard seam (Kiln's guard is set beside the others)
    const auto* d = static_cast<const KilnDecisionsApiV1*>(g_api->service(KilnStr{KILN_DECISIONS_SERVICE, std::strlen(KILN_DECISIONS_SERVICE)}, 1));
    // Several owners' guards since dev.32's integration (kiln_decisions.h: each asked in order, any skip wins; dev.32's
    // pets set theirs beside this one). Without it no villager fights: no hit lands on one (vguard::decide) and set_mode
    // refuses FIGHTING.
    std::string no_backstop;
    if (d && d->header.size >= offsetof(KilnDecisionsApiV1, set_death_guard) + sizeof(void*) && d->set_death_guard) {
        const KilnResult rc = d->set_death_guard(g_owner, &vg_death_guard);
        g_vg_backstop_set = rc == KILN_OK;
        if (rc != KILN_OK)
            no_backstop = "kiln.decisions refused Kiln's native death guard (" + std::to_string(rc) +
                          "): decisions.native_guards and kiln.decisions' log say why";
    } else {
        no_backstop = "kiln.decisions is not here, or older than 0.2.0-dev.29";
    }
    villager_backstop_check(no_backstop);
    LOGI("villager guard: armed (villager combat bodies in this start): lethal hits leave 1 health, civilians are not hit, villagers never hit "
         "the players' side; death backstop %s",
         g_vg_backstop.load() ? "on (kiln.decisions' native guard)" : "off: no villager fights in this start");
}

// Each Pre: every villager with a body below 1 health (recorded, skipped by the backstop, or found by the scan) is put back to 1.
void villager_guard_pre() {
    if (!g_vg_arm_checked) villager_guard_arm();
    if (!g_vg_armed.load(std::memory_order_acquire)) return;
    // about once a second: the backstop's rows, and the villagers with a body (a civilian has no record, and a game write
    // of his health that is no hit, a burn's attribute change or an admin's kill, is put back here before the next death)
    if (g_vg_pres++ % kVgScanEvery == 0) {
        if (g_vg_backstop_set || g_vg_backstop.load()) villager_backstop_check();
        if (g_world_api && g_world_api->find) {
            static std::vector<KilnEntity> buf(4096);
            uint32_t n = 0;
            g_vg_bodies.clear();
            if (g_world_api->find(kDynamicNpcHash, buf.data(), static_cast<uint32_t>(buf.size()), &n) == KILN_OK)
                for (uint32_t i = 0; i < n && i < buf.size(); ++i)
                    if (villager_body(buf[i])) g_vg_bodies.push_back(buf[i]);
        }
    }
    std::vector<uint32_t> skipped;
    {
        std::lock_guard l(g_vg_mu);
        skipped.swap(g_vg_skipped);
    }
    for (uint32_t e : vguard::floor_targets(g_vg.entities(), skipped, g_vg_bodies)) {
        int32_t cur = 0, max = 0;
        if (!read_health(world(), registry(), e, &cur, &max)) continue;
        const int32_t want = vguard::floor_of(cur, max);
        if (!want) continue;
        auto* comp = static_cast<uint8_t*>(component(world(), kHealthHash, e));
        int32_t *pc = nullptr, *pm = nullptr;
        if (!comp || !health_slots(registry(), comp, &pc, &pm)) continue;
        if (add_health_noted(e, comp, want - cur)) c_vg_floors.fetch_add(1, std::memory_order_relaxed);
    }
}

// Groups the held hits per (root target, impact) as the conclusion does, one event per group (its strongest hit).
struct Group {
    size_t leader;
    std::vector<size_t> members;
    int32_t ev = -1;
    int32_t kb = -1;      // KNOCKBACK event index
    bool repeat = false;  // the impact already hit the target: the conclusion would skip it; dropped, not reported
};


// A creature drop: the corpse itself, or an entity of a LootContainer_* template (kiln.spawn's template infos).
bool is_loot_container(uint32_t e) {
    if (!g_spawn_api) return false;
    KilnEntitySnapshot snap{};
    snap.size = sizeof snap;
    if (g_spawn_api->entity_info(e, &snap) != KILN_OK || !snap.has_template) return false;
    KilnTemplateInfo ti{};
    ti.size = sizeof ti;
    if (g_spawn_api->template_get(&snap.template_guid, &ti) != KILN_OK) return false;
    return std::strncmp(ti.name, "LootContainer", 13) == 0;
}

// Loot near watched corpses. Containers must be seen in two scans (>= 12 steps old) before they are reported, so
// the game's default_inventory init program has filled them.
void scan_corpses(uintptr_t w, uint64_t step, uint32_t interest, std::vector<KilnCombatEvent>& events) {
    static std::vector<KilnEntity> buf(4096);
    uint32_t n = 0;
    KilnResult rc = g_world_api->find(kDestroyOnLootHash, buf.data(), static_cast<uint32_t>(buf.size()), &n);
    if (rc == KILN_ERR_BUFFER_TOO_SMALL) {
        buf.resize(n + 256);
        rc = g_world_api->find(kDestroyOnLootHash, buf.data(), static_cast<uint32_t>(buf.size()), &n);
    }
    if (rc != KILN_OK && rc != KILN_ERR_NOT_FOUND) return;
    if (rc == KILN_ERR_NOT_FOUND) n = 0;
    std::vector<std::pair<uint32_t, KilnVec3>> loot;
    for (uint32_t i = 0; i < n; ++i) {
        KilnVec3 p{};
        if (position_of(buf[i], &p)) loot.emplace_back(buf[i], p);
    }
    std::lock_guard lock(g_mu);
    for (auto it = g_corpses.begin(); it != g_corpses.end();) {
        Corpse& c = it->second;
        std::vector<uint32_t> nearby;
        for (auto& [e, p] : loot) {
            const double dx = p.x - c.at.x, dy = p.y - c.at.y, dz = p.z - c.at.z;
            if (dx * dx + dy * dy + dz * dz <= 16.0) nearby.push_back(e);
        }
        if (component(w, kInventoryHash, it->first)) nearby.push_back(it->first);
        if (c.baseline) {
            c.baseline = false;
            c.before.insert(nearby.begin(), nearby.end());
            ++it;
            continue;
        }
        for (uint32_t e : nearby) {
            if (c.before.count(e) || c.reported.count(e)) continue;
            if (e != it->first && !is_loot_container(e)) {  // e.g. a player's grave next to the corpse: never touch it
                c.before.insert(e);
                continue;
            }
            if (c.sighted.insert(e).second) continue;  // first sighting: report on the next scan (inventory filled)
            c.reported.insert(e);
            c_drops.fetch_add(1);
            if (!(interest & KILN_COMBAT_MASK(KILN_COMBAT_DROPS))) continue;
            KilnCombatEvent ev = blank(KILN_COMBAT_DROPS);
            ev.id = g_next_id++;
            ev.target = it->first;
            ev.part = e;
            ev.attacker = c.killer;
            ev.origin = KILN_ORIGIN_GAME;
            position_of(e, &ev.position);
            events.push_back(ev);
        }
        it = step > c.step + kCorpseSteps ? g_corpses.erase(it) : std::next(it);
    }
}

void resolve_attributes_if_due(uint64_t step);  // attributes (v2) section below

void on_pre_impl(const KilnTickInfo* tick) {
    g_step.store(tick->step);
    inline_caps();
    g_pre_runs.fetch_add(1);
    const uintptr_t w = g_api->server_world ? g_api->server_world() : 0;
    if (!w) return;
    if (g_bound_world && w != g_bound_world) reset_world("a new server world started without a stop event");
    g_world.store(w, std::memory_order_release);
    refresh_singletons(w);
    if (!registry()) return;
    kc::environment::tick();
    resolve_attributes_if_due(tick->step);
    god_floors();
    max_health_pre();  // raised creatures follow their natural max (since 0.2.0-dev.32.11)
    kc::gatebind::pre(tick->step);  // the Gate's damage / kill actions and the old API's hits answered
    villager_guard_pre();
    kc::shelter::pre(w);  // sheltered players: the aggro scan, holds of players gone

    const KilnCombatListenerFn fn = g_listener.load();
    const uint32_t interest = fn ? g_interest.load() : 0;
    std::vector<Held> held;
    std::vector<KilnCombatEvent> events;
    std::vector<uint32_t> died;
    {
        std::lock_guard lock(g_mu);
        held.swap(g_held_new);
        events.swap(g_damaged);
        died.swap(g_died);
        // Prune memory.
        const uint64_t step = tick->step;
        for (auto it = g_kills.begin(); it != g_kills.end();)
            it = step > it->second.step + kKillMemorySteps ? g_kills.erase(it) : std::next(it);
        for (auto it = g_req_state.begin(); it != g_req_state.end();) {
            const bool done = it->second.st.state == KILN_HIT_APPLIED || it->second.st.state == KILN_HIT_DROPPED;
            if (done && step > it->second.step_done + kStatusSteps) {
                g_req_by_impact.erase(static_cast<uint32_t>(kKilnImpactTag | (it->first & 0xFFFFFF)));
                it = g_req_state.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!(interest & KILN_COMBAT_MASK(KILN_COMBAT_DAMAGED))) events.clear();

    kc::damage::clear_events();
    // HURT / HEAL for held hits.
    std::vector<Group> groups;
    if (!held.empty()) {
        std::unordered_map<uint64_t, size_t> by_key;
        for (size_t i = 0; i < held.size(); ++i) {
            const uint8_t* r = held[i].rec.b;
            const uint32_t t = get<uint32_t>(r, H.target), rt = get<uint32_t>(r, H.root_target);
            const uint64_t key = (static_cast<uint64_t>(rt ? rt : t) << 32) | get<uint32_t>(r, H.impact);
            auto [it, fresh] = by_key.try_emplace(key, groups.size());
            if (fresh) groups.push_back(Group{i, {}, -1, -1, false});
            Group& g = groups[it->second];
            g.members.push_back(i);
            const int32_t a = std::abs(get<int32_t>(held[g.leader].rec.b, H.health_change));
            if (std::abs(get<int32_t>(r, H.health_change)) > a) g.leader = i;
        }
        for (auto& g : groups) {
            const uint8_t* r = held[g.leader].rec.b;
            const int32_t hc = get<int32_t>(r, H.health_change);
            // A repeat hit of an impact that already hit this target (a swing spanning several steps, a zone spell's
            // calls between its ticks): the game skips it in the step it was made, so it is neither reported nor put back
            // (put back a step late, after a zone's timer cleared the impact's hits, it would land unreported: kiln#174).
            void* sys = g_system.load();
            if (consecutive_repeat(r, H, HitOffsets::ignore_consecutive, [sys](uint32_t imp, uint32_t e) { return already_hit(sys, imp, e); })) {
                g.repeat = true;
                c_repeats.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const uint32_t kind = hc < 0 ? KILN_COMBAT_HURT : hc > 0 ? KILN_COMBAT_HEAL : 0;
            const bool want_kind = kind && (interest & KILN_COMBAT_MASK(kind));
            const bool want_kb = kind != KILN_COMBAT_HEAL && (interest & KILN_COMBAT_MASK(KILN_COMBAT_KNOCKBACK)) &&
                                 (get<uint8_t>(r, HitOffsets::push_back) != 0 || get<uint16_t>(r, HitOffsets::reaction) != 0);
            if (!want_kind && !want_kb) continue;
            KilnCombatEvent ev = blank(kind);
            fill_from_hit(ev, r);
            ev.id = held[g.leader].id;
            kc::damage::remember_event(ev.id, held[g.leader].damage_parts);
            ev.step = held[g.leader].step;
            ev.amount = std::abs(hc);
            ev.cause = KILN_HEAL_HIT;
            if (held[g.leader].request) ev.origin = KILN_ORIGIN_KILN;
            int32_t cur = 0, max = 0;
            if (read_health(w, registry(), ev.target, &cur, &max)) {
                ev.health_before = cur;
                ev.health_max = max;
                ev.lethal = kind == KILN_COMBAT_HURT && ev.amount >= cur && cur > 0;
            }
            const float* dir = reinterpret_cast<const float*>(r + HitOffsets::direction);
            ev.direction = KilnVec3{dir[0], dir[1], dir[2]};
            ev.push_back = get<uint8_t>(r, HitOffsets::push_back);
            if (want_kind) {
                g.ev = static_cast<int32_t>(events.size());
                events.push_back(ev);
            }
            if (want_kb) {  // after its HURT event: the listener skips it when the hit was canceled
                ev.kind = KILN_COMBAT_KNOCKBACK;
                g.kb = static_cast<int32_t>(events.size());
                events.push_back(ev);
                c_kb.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    // FALL, regeneration and attribute HEAL events.
    std::vector<FallHeld> falls;
    std::vector<RegenRec> regen;
    std::vector<AttrRec> attr;
    {
        std::lock_guard lock(g_mu);
        falls.swap(g_fall_held);
        regen.swap(g_regen);
        attr.swap(g_attr);
        // decisions the program never applied (the entity went away): forget them after ~2 s
        for (auto it = g_fall_decided.begin(); it != g_fall_decided.end();) {
            if (tick->step > it->second.step + 50) {
                it = g_fall_decided.erase(it);
                g_fall_pending.fetch_sub(1, std::memory_order_relaxed);
            } else {
                ++it;
            }
        }
    }
    const size_t fall_base = events.size();
    for (const FallHeld& f : falls) {
        c_falls.fetch_add(1, std::memory_order_relaxed);
        KilnCombatEvent ev = blank(KILN_COMBAT_FALL);
        ev.id = g_next_id++;
        ev.target = ev.part = f.entity;
        ev.is_player = is_player_id(f.entity);
        ev.origin = KILN_ORIGIN_GAME;
        ev.step = f.step;
        ev.fall_distance = f.dist;
        ev.fall_fraction = f.pct;
        int32_t cur = 0, max = 0;
        if (read_health(w, registry(), f.entity, &cur, &max)) {
            ev.health_before = cur;
            ev.health_max = max;
            const double after = std::max(0.0, std::floor(static_cast<double>(cur) - static_cast<double>(max) * f.pct));
            ev.amount = cur - static_cast<int32_t>(after);
            ev.lethal = cur > 0 && after <= 0;
        }
        if (god_has(f.entity)) ev.canceled = 1;
        position_of(f.entity, &ev.position);
        events.push_back(ev);
    }
    const size_t regen_base = events.size();
    for (const RegenRec& r : regen) {
        c_regen.fetch_add(1, std::memory_order_relaxed);
        KilnCombatEvent ev = blank(KILN_COMBAT_HEAL);
        ev.id = g_next_id++;
        ev.target = ev.part = r.entity;
        ev.is_player = is_player_id(r.entity);
        ev.origin = KILN_ORIGIN_GAME;
        ev.cause = KILN_HEAL_REGENERATION;
        ev.amount = r.amount;
        int32_t cur = 0, max = 0;
        if (read_health(w, registry(), r.entity, &cur, &max)) ev.health_before = cur, ev.health_max = max;
        position_of(r.entity, &ev.position);
        events.push_back(ev);
    }
    const size_t attr_base = events.size();
    for (const AttrRec& a : attr) {
        c_attr.fetch_add(1, std::memory_order_relaxed);
        KilnCombatEvent ev = blank(KILN_COMBAT_HEAL);
        ev.id = g_next_id++;
        ev.target = ev.part = a.entity;
        ev.is_player = is_player_id(a.entity);
        ev.origin = KILN_ORIGIN_GAME;
        ev.cause = KILN_HEAL_ATTRIBUTE;
        ev.amount = a.after - a.before;
        ev.health_before = a.before;
        ev.health_after = a.after;
        int32_t cur = 0, max = 0;
        if (read_health(w, registry(), a.entity, &cur, &max)) ev.health_max = max;
        position_of(a.entity, &ev.position);
        events.push_back(ev);
    }

    // DIED. The game's death program marks an actor dead (Actor state bit 7) in the step after its Health fell
    // below 1, but sends its EntityDiedEvent only once the actor is in state 12 (its death sequence; only for
    // simulated actors, i.e. near a player) or alive again. Kiln reports the dead mark: for candidates it saw coming
    // (killing blows, set_health 0, players polled every step) at once, and for anything else when the game's
    // EntityDiedEvent arrives. One report per death; the entity is reported again only after it was alive again.
    {
        if (!died.empty()) {
            c_game_died.fetch_add(died.size());
            static bool logged = false;
            if (!logged) {
                logged = true;
                LOGI("first EntityDiedEvent read: entity %u (%zu this step)", died[0], died.size());
            }
        }
        std::vector<uint32_t> now_dead;
        std::lock_guard lock(g_mu);
        for (uint32_t p = 1; p <= kPlayerSlots; ++p)
            if (!g_reported.count(p) && !g_dying.count(p)) {
                bool has_actor = false;
                if (actor_dead(w, p, &has_actor)) g_dying[p] = tick->step;
            }
        for (auto it = g_dying.begin(); it != g_dying.end();) {
            bool has_actor = false;
            const bool dead = actor_dead(w, it->first, &has_actor);
            if (dead && !g_reported.count(it->first)) {
                now_dead.push_back(it->first);
                it = g_dying.erase(it);
            } else if (!has_actor || dead || tick->step > it->second + kDyingSteps) {
                it = g_dying.erase(it);  // no actor (a prop), already reported, or it survived
            } else {
                ++it;
            }
        }
        for (uint32_t e : died)
            if (!g_reported.count(e) && std::find(now_dead.begin(), now_dead.end(), e) == now_dead.end())
                now_dead.push_back(e);
        // Forget reports of entities that are alive again or gone (the respawn watch reports the former itself).
        for (auto it = g_reported.begin(); it != g_reported.end();) {
            bool has_actor = false;
            const bool dead = actor_dead(w, it->first, &has_actor);
            it = (!has_actor || !dead) && it->second != tick->step ? g_reported.erase(it) : std::next(it);
        }
        for (uint32_t e : now_dead) {
            g_reported[e] = tick->step;
            c_deaths.fetch_add(1);
            if (is_player_id(e) || g_watch_all) g_watch[e] = tick->step;
            KilnCombatEvent ev = blank(KILN_COMBAT_DIED);
            ev.id = g_next_id++;
            ev.target = ev.part = e;
            ev.is_player = is_player_id(e);
            ev.origin = KILN_ORIGIN_OTHER;
            if (auto k = g_kills.find(e); k != g_kills.end()) {
                ev.attacker = k->second.attacker;
                ev.source = k->second.source;
                ev.origin = k->second.origin;
                ev.hit_flags = k->second.flags | HB.killing_blow;
                g_kills.erase(k);
            }
            int32_t cur = 0, max = 0;
            if (read_health(w, registry(), e, &cur, &max)) ev.health_after = cur, ev.health_max = max;
            position_of(e, &ev.position);
            if ((interest & KILN_COMBAT_MASK(KILN_COMBAT_DROPS)) && !ev.is_player && g_world_api)
                g_corpses[e] = Corpse{ev.position, tick->step, ev.attacker, {}, {}};
            if (interest & KILN_COMBAT_MASK(KILN_COMBAT_DIED)) events.push_back(ev);
        }
    }

    // RESPAWNED: a watched dead entity whose dead bit cleared (the death program clears it once Health >= 1 again).
    {
        std::vector<uint32_t> back, gone;
        {
            std::lock_guard lock(g_mu);
            for (auto& [e, since] : g_watch) {
                if (since == tick->step) continue;
                bool has_actor = false;
                const bool dead = actor_dead(w, e, &has_actor);
                if (!has_actor) gone.push_back(e);
                else if (!dead) back.push_back(e);
            }
            for (uint32_t e : gone) g_watch.erase(e);
            for (uint32_t e : back) g_watch.erase(e);
        }
        if (interest & KILN_COMBAT_MASK(KILN_COMBAT_RESPAWNED))
            for (uint32_t e : back) {
                KilnCombatEvent ev = blank(KILN_COMBAT_RESPAWNED);
                ev.id = g_next_id++;
                ev.target = ev.part = e;
                ev.is_player = is_player_id(e);
                ev.origin = KILN_ORIGIN_OTHER;
                int32_t cur = 0, max = 0;
                if (read_health(w, registry(), e, &cur, &max)) ev.health_after = cur, ev.health_max = max;
                position_of(e, &ev.position);
                events.push_back(ev);
            }
    }

    // DROPS: loot containers that appear near a corpse (one scan of the DestroyOnLoot entities every 12 steps while
    // a corpse is watched; the corpse itself counts once it has an Inventory: transform_to_loot).
    bool baseline = false;
    {
        std::lock_guard lock(g_mu);
        for (auto& [e, c] : g_corpses) baseline |= c.baseline;
    }
    if (!g_corpses.empty() && (baseline || tick->step % 12 == 0)) scan_corpses(w, tick->step, interest, events);

    // Deliver. Every step, so the listener can change its interest.
    uint32_t next = interest;
    if (fn) {
        {
            std::lock_guard lock(g_interest_mu);
            g_widened = 0;  // what was added before this call is in the listener's own answer
        }
        if (!seh_call_listener(fn, events.data(), static_cast<uint32_t>(events.size()), g_listener_user.load(), &next)) {
            LOGE("the combat listener faulted; removed (held hits go back unchanged)");
            g_listener.store(nullptr);
            next = 0;
            for (auto& ev : events) ev.canceled = 0;
        } else {
            c_delivered.fetch_add(events.size());
        }
    }

    // Canceled drops: destroy the container (kiln.spawn, tick thread).
    for (auto& ev : events)
        if (ev.kind == KILN_COMBAT_DROPS && ev.canceled && g_spawn_api && g_spawn_api->destroy(ev.part) == KILN_OK)
            c_drops_canceled.fetch_add(1);

    // Falls: the decision is applied by fall_damage_infliction in the next step (hk_fall_check).
    {
        std::lock_guard lock(g_mu);
        for (size_t i = 0; i < falls.size(); ++i) {
            const KilnCombatEvent& ev = events[fall_base + i];
            const FallHeld& f = falls[i];
            FallDecision d{false, f.pct, f.pct, tick->step};
            if (ev.canceled) {
                d.canceled = true;
                c_falls_canceled.fetch_add(1, std::memory_order_relaxed);
            } else if (ev.health_before >= 0 && ev.health_max > 0) {
                // the game's amount (its own rounding) unless a handler changed it; then floor(hp - max * pct) = hp - amount
                const double after = std::max(0.0, std::floor(static_cast<double>(ev.health_before) -
                                                              static_cast<double>(ev.health_max) * f.pct));
                const int32_t orig = ev.health_before - static_cast<int32_t>(after);
                if (ev.amount <= 0) {
                    d.canceled = true;
                    c_falls_canceled.fetch_add(1, std::memory_order_relaxed);
                } else if (ev.amount != orig) {
                    d.pct = static_cast<float>((static_cast<double>(ev.amount) - 0.5) / static_cast<double>(ev.health_max));
                    c_falls_modified.fetch_add(1, std::memory_order_relaxed);
                }
                if (!d.canceled && ev.health_before > 0 && ev.amount >= ev.health_before) g_dying[f.entity] = tick->step + 2;
            }
            // the decision replaces the held entry in the pending count
            if (!g_fall_decided.insert_or_assign(f.entity, d).second) g_fall_pending.fetch_sub(1, std::memory_order_relaxed);
        }
    }
    // Regeneration: add the (decided) points now; attribute heals: take back what a handler removed.
    for (size_t i = 0; i < regen.size(); ++i) {
        const KilnCombatEvent& ev = events[regen_base + i];
        if (ev.canceled) {
            c_regen_canceled.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        const int32_t amount = std::max(0, ev.amount);
        if (amount == 0) continue;
        auto* comp = static_cast<uint8_t*>(component(w, kHealthHash, regen[i].entity));
        int32_t cur = 0, max = 0;
        if (!comp || !read_health(w, registry(), regen[i].entity, &cur, &max)) continue;
        const int32_t add = std::min(amount, std::max(0, max - cur));
        if (add > 0) add_health_noted(regen[i].entity, comp, add);
    }
    for (size_t i = 0; i < attr.size(); ++i) {
        const KilnCombatEvent& ev = events[attr_base + i];
        const int32_t given = attr[i].after - attr[i].before;
        const int32_t want = ev.canceled ? 0 : std::max(0, ev.amount);
        if (want == given) continue;
        auto* comp = static_cast<uint8_t*>(component(w, kHealthHash, attr[i].entity));
        int32_t cur = 0, max = 0;
        if (!comp || !read_health(w, registry(), attr[i].entity, &cur, &max)) continue;
        const int32_t target = std::clamp(cur + (want - given), cur >= 1 ? 1 : 0, std::max(max, 0));
        if (target != cur && add_health_noted(attr[i].entity, comp, target - cur)) c_attr_corrected.fetch_add(1, std::memory_order_relaxed);
    }

    kc::damage::clear_events();
    kc::damage::capture_events((next & KILN_COMBAT_MASK(KILN_COMBAT_HURT)) != 0);
    // Apply HURT / HEAL decisions, then queue every held hit for this step's conclusion.
    std::lock_guard lock(g_mu);
    std::vector<bool> drop(held.size(), false);
    for (auto& g : groups) {
        if (g.repeat) {
            for (size_t m : g.members) drop[m] = true;
            continue;
        }
        if (g.ev < 0) continue;
        const KilnCombatEvent& ev = events[g.ev];
        const int32_t hc = get<int32_t>(held[g.leader].rec.b, H.health_change);
        if (ev.canceled) {
            for (size_t m : g.members) drop[m] = true;
            c_canceled.fetch_add(1);
            continue;
        }
        const int32_t amount = std::max(0, ev.amount);
        if (amount == std::abs(hc)) continue;
        // Every hit of the group gets the decided amount, so whichever one the conclusion keeps applies it.
        for (size_t m : g.members) at<int32_t>(held[m].rec.b, H.health_change) = hc < 0 ? -amount : amount;
        c_modified.fetch_add(1);
    }
    // Knockback decisions (after the hit's own): strength, reaction and direction on every hit of the group.
    for (auto& g : groups) {
        if (g.kb < 0 || drop[g.leader]) continue;
        const KilnCombatEvent& kb = events[g.kb];
        const uint8_t* r = held[g.leader].rec.b;
        const uint8_t pb = kb.canceled ? 0 : kb.push_back;
        const uint16_t reaction = kb.canceled ? 0 : kb.reaction;
        float dir[3] = {static_cast<float>(kb.direction.x), static_cast<float>(kb.direction.y), static_cast<float>(kb.direction.z)};
        const double len = std::sqrt(static_cast<double>(dir[0]) * dir[0] + static_cast<double>(dir[1]) * dir[1] +
                                     static_cast<double>(dir[2]) * dir[2]);
        const float* old_dir = reinterpret_cast<const float*>(r + HitOffsets::direction);
        const bool dir_changed = std::isfinite(len) && len > 1e-6 &&
                                 (dir[0] != old_dir[0] || dir[1] != old_dir[1] || dir[2] != old_dir[2]);
        if (dir_changed) for (float& d : dir) d = static_cast<float>(d / len);
        if (pb == get<uint8_t>(r, HitOffsets::push_back) && reaction == get<uint16_t>(r, HitOffsets::reaction) && !dir_changed)
            continue;
        for (size_t m : g.members) {
            at<uint8_t>(held[m].rec.b, HitOffsets::push_back) = pb;
            at<uint16_t>(held[m].rec.b, HitOffsets::reaction) = reaction;
            if (dir_changed) std::memcpy(held[m].rec.b + HitOffsets::direction, dir, sizeof dir);
        }
        c_kb_modified.fetch_add(1, std::memory_order_relaxed);
    }
    for (size_t i = 0; i < held.size(); ++i) {
        if (drop[i]) {
            if (held[i].request) {
                auto s = g_req_state.find(held[i].request);
                if (s != g_req_state.end()) s->second.st.state = KILN_HIT_DROPPED, s->second.step_done = tick->step;
            }
            continue;
        }
        g_release.push_back(held[i]);
    }
    uint32_t old;
    bool hold, hold_changed;
    {
        std::lock_guard lock(g_interest_mu);
        if (g_listener.load()) next |= g_widened;  // a handler added while the listener ran
        old = g_interest.exchange(next);
        hold = (next & (KILN_COMBAT_MASK(KILN_COMBAT_HURT) | KILN_COMBAT_MASK(KILN_COMBAT_HEAL) |
                        KILN_COMBAT_MASK(KILN_COMBAT_KNOCKBACK))) != 0 &&
               g_hits_ok && g_listener.load();
        hold_changed = g_holding.exchange(hold) != hold;
    }
    if (hold_changed)
        LOGI("%s entity hits for the listener (interest 0x%x)", hold ? "holding" : "no longer holding", next);
    else if (old != next)
        LOGI("listener interest 0x%x", next);
}

void KILN_CALL on_pre(const KilnTickInfo* tick, void*) { on_pre_impl(tick); }

// ============================================================================ attributes (v2) ====================
// Health, stamina, mana, body heat and oxygen of any entity, by the game's attribute id. The ids, the slot order and the
// clamp are read from the game's attribute resource (AttributeContainerResource) at the first server world, laid out as
// kiln.types reflects the types, and every id is checked against the registry's own lookup (docs/re/combat.md
// "Attributes"). Nothing here is hard-coded but the five names.

const KilnTypesApi* g_types_api = nullptr;
const KilnAssetsApi* g_assets_api = nullptr;
KilnResult t_set_health(KilnEntity e, int32_t value, int32_t* applied);  // below

struct AttrPair {
    attr::Pair p;
    uint32_t comp_hash = 0;  // FNV-1a of keen::ecs::<root>
    uint32_t comp_size = 0;
};
std::vector<AttrPair> g_attr_pairs;  // written once on the tick thread (state 1), then read-only
std::atomic<int> g_attr_state{0};     // 0 not resolved yet, 1 ready, 2 failed (logged)
int g_attr_tries = 0;
uint64_t g_attr_next_step = 0;

KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }
std::string ss(KilnStr s) { return std::string(s.ptr ? s.ptr : "", s.ptr ? s.len : 0); }

// The reflected layout of the types the parser reads. false (with `why`) when a type is missing or not the shape the
// parser handles; the parser then stays off instead of misreading the resource.
bool reflect_layout(attr::Layout* L, uint32_t* container_type, std::string* why) {
    const KilnTypesApi* T = g_types_api;
    auto info = [&](const KilnType* t, KilnTypeInfo* i) {
        *i = KilnTypeInfo{};
        i->size = sizeof *i;
        return t && T->type_info(t, i) == KILN_OK;
    };
    auto field = [&](const KilnType* t, const char* name, KilnTypeField* f) {
        KilnTypeInfo i;
        if (!info(t, &i)) return false;
        for (uint32_t k = 0; k < i.field_count; ++k)
            if (T->type_field(t, k, f) == KILN_OK && ss(f->name) == name) return true;
        return false;
    };
    // `name` of struct `t` must be a BlobArray (kind) of a type of `elem_size` bytes (0: any); returns its element.
    auto blob_array = [&](const KilnType* t, const char* name, uint32_t* offset, const KilnType** elem, KilnTypeInfo* elem_info) {
        KilnTypeField f;
        KilnTypeInfo fi;
        if (!field(t, name, &f) || !info(f.type, &fi) || fi.kind != KILN_TYPE_BLOB_ARRAY || fi.type_size != 8 || !fi.inner) {
            *why = std::string(name) + " is not a BlobArray";
            return false;
        }
        *offset = static_cast<uint32_t>(f.offset);
        *elem = fi.inner;
        return info(fi.inner, elem_info);
    };
    KilnTypeInfo ci, ei, ii, ni, si, ai;
    const KilnType* container = T->type_by_name(ks("keen::AttributeContainerResource"));
    const KilnType *group = nullptr, *idt = nullptr, *namet = nullptr, *st = nullptr, *cmd = nullptr;
    if (!info(container, &ci)) return *why = "keen::AttributeContainerResource is not in the type table", false;
    *container_type = ci.hash;
    if (!blob_array(container, "attributes", &L->container_attrs, &group, &ei)) return false;
    L->elem_size = ei.type_size;
    KilnTypeField tf;
    if (!field(group, "type", &tf)) return *why = "BaseAttributeResource has no type field", false;
    L->off_type = static_cast<uint32_t>(tf.offset);
    if (!blob_array(group, "ids", &L->off_ids, &idt, &ii) || !blob_array(group, "debugNames", &L->off_names, &namet, &ni) ||
        !blob_array(group, "structure", &L->off_structure, &st, &si))
        return false;
    L->id_size = ii.type_size;
    L->name_size = ni.type_size;
    L->st_size = si.type_size;
    // keen::string is a typedef of keen::BlobString
    KilnTypeInfo bs = ni;
    for (int depth = 0; depth < 4 && bs.kind == KILN_TYPE_TYPEDEF && bs.inner; ++depth)
        if (!info(bs.inner, &bs)) break;
    if (bs.kind != KILN_TYPE_BLOB_STRING || bs.type_size != L->name_size) return *why = "debugNames holds no BlobStrings", false;
    if (L->id_size != 4) return *why = "attribute ids are not 4 bytes", false;
    if (!blob_array(st, "calculation", &L->st_calc, &cmd, &ai) || ai.type_size != 4) return *why = "AttributeStructure.calculation is not a BlobArray of 4-byte commands", false;
    L->cmd_size = ai.type_size;
    const KilnType* ops = T->type_by_name(ks("keen::AttributeOps"));
    KilnTypeInfo oi;
    if (!info(ops, &oi) || oi.kind != KILN_TYPE_ENUM) return *why = "keen::AttributeOps is not in the type table", false;
    int found = 0, max_ops = 0;
    for (uint32_t k = 0; k < oi.field_count; ++k) {
        KilnStr n{};
        int64_t v = 0;
        if (T->type_enum(ops, k, &n, &v) != KILN_OK) continue;
        if (ss(n) == "Load") L->op_load = static_cast<uint32_t>(v), ++found;
        if (ss(n) == "Clamp") L->op_clamp = static_cast<uint32_t>(v), ++found;
        // the maximum's modifier (max health, since 0.2.0-dev.32.11): its formula's ops; missing ones turn only that off
        if (ss(n) == "LoadRef") L->op_loadref = static_cast<uint32_t>(v), ++max_ops;
        if (ss(n) == "Add") L->op_add = static_cast<uint32_t>(v), ++max_ops;
        if (ss(n) == "ScaleToNewMax") L->op_scale = static_cast<uint32_t>(v), ++max_ops;
    }
    L->max_ops_known = max_ops == 3;
    if (found != 2) return *why = "keen::AttributeOps has no Load / Clamp", false;
    return true;
}

// Checks the component type of a pair in kiln.types: a struct that derives from keen::ecs::AttributeComponent and holds
// the pair's slots.
bool check_component(AttrPair* ap, std::string* why) {
    const KilnTypesApi* T = g_types_api;
    const std::string name = "keen::ecs::" + ap->p.root;
    const KilnType* t = T->type_by_name(ks(name.c_str()));
    KilnTypeInfo i{};
    i.size = sizeof i;
    if (!t || T->type_info(t, &i) != KILN_OK || i.kind != KILN_TYPE_STRUCT || ss(i.qualified_name) != name)
        return *why = name + " is not a component type", false;
    if (i.type_size < 8 + 4 * ap->p.attrs.size()) return *why = name + " is too small for its attributes", false;
    bool derived = false;
    int depth = 0;
    for (const KilnType* b = i.inner; b && !derived && depth < 16; ++depth) {  // a bounded walk: reflection is data
        KilnTypeInfo bi{};
        bi.size = sizeof bi;
        if (T->type_info(b, &bi) != KILN_OK) break;
        derived = ss(bi.qualified_name) == "keen::ecs::AttributeComponent";
        b = bi.inner == b ? nullptr : bi.inner;
    }
    if (!derived) return *why = name + " is not an AttributeComponent", false;
    ap->comp_hash = i.hash;
    ap->comp_size = i.type_size;
    return true;
}

void resolve_max_health(const std::vector<AttrPair>& pairs, const attr::Layout& L);  // max health section below

bool resolve_attributes(std::string* why) {
    if (!g_types_api || !g_assets_api) return *why = "kiln.types or kiln.assets is not available", false;
    if (!g_health_ok || !registry()) return *why = "no attribute registry (health access is off)", false;
    attr::Layout L;
    uint32_t container_type = 0;
    if (!reflect_layout(&L, &container_type, why)) return false;
    KilnAssetKey keys[8];
    size_t nkeys = 0;
    if (g_assets_api->resource_list(container_type, keys, 8, &nkeys) != KILN_OK || nkeys == 0)
        return *why = "no keen::AttributeContainerResource resource", false;
    std::vector<AttrPair> pairs;
    std::string last_why = "the resource holds no attribute groups";
    for (size_t k = 0; k < std::min<size_t>(nkeys, 8) && pairs.size() < std::size(attr::kKinds); ++k) {
        size_t need = 0;
        g_assets_api->resource_read(&keys[k], nullptr, 0, &need);
        if (!need || need > (8u << 20)) continue;
        std::vector<uint8_t> bytes(need);
        if (g_assets_api->resource_read(&keys[k], bytes.data(), bytes.size(), &need) != KILN_OK || need != bytes.size()) continue;
        std::vector<attr::Group> groups;
        if (!attr::parse_container(bytes.data(), bytes.size(), L, &groups, &last_why)) continue;
        for (const attr::KindSpec& spec : attr::kKinds) {
            if (std::any_of(pairs.begin(), pairs.end(), [&](const AttrPair& a) { return a.p.kind == spec.kind; })) continue;
            AttrPair ap;
            if (attr::resolve_pair(groups, spec, L, &ap.p, &last_why)) pairs.push_back(std::move(ap));
        }
    }
    for (const attr::KindSpec& spec : attr::kKinds)
        if (std::none_of(pairs.begin(), pairs.end(), [&](const AttrPair& a) { return a.p.kind == spec.kind; }))
            return *why = last_why + " (" + spec.root + ")", false;
    // The registry's own lookup must agree with the resource for every id (group root and slot), and the component
    // type must exist.
    for (AttrPair& ap : pairs) {
        for (size_t i = 0; i < ap.p.attrs.size(); ++i) {
            uint32_t root = 0;
            uint16_t slot = 0;
            if (!attr_lookup(registry(), ap.p.attrs[i].id, &root, &slot) || root != ap.p.root_id || slot != i)
                return *why = ap.p.attrs[i].name + ": the registry does not map its id to slot " + std::to_string(i) + " of " + ap.p.root, false;
        }
        if (!check_component(&ap, why)) return false;
    }
    std::sort(pairs.begin(), pairs.end(), [](const AttrPair& a, const AttrPair& b) { return a.p.kind < b.p.kind; });
    for (const AttrPair& ap : pairs) {
        char min[16] = "none";
        if (ap.p.min_id) std::snprintf(min, sizeof min, "0x%08X", ap.p.min_id);
        LOGI("attributes: %s: component keen::ecs::%s (0x%08X), current 0x%08X, min %s, max 0x%08X, %zu slots, the game's formula %s",
             ap.p.root.c_str(), ap.p.root.c_str(), ap.comp_hash, ap.p.cur_id, min, ap.p.max_id, ap.p.attrs.size(),
             ap.p.game_clamp ? "clamps current to [min, max]" : "does NOT clamp (Kiln clamps)");
        if (ap.p.kind == KILN_ATTR_HEALTH && (ap.p.cur_id != kAttrHealth || ap.p.max_id != kAttrHealthMax))
            LOGW("attributes: the resolved Health ids differ from the constants Kiln was built with (0x%08X / 0x%08X)", kAttrHealth,
                 kAttrHealthMax);
    }
    resolve_max_health(pairs, L);
    g_attr_pairs = std::move(pairs);
    return true;
}

// Once the first server world runs (and again, a few times, if it failed); tick thread.
void resolve_attributes_if_due(uint64_t step) {
    if (g_attr_state.load(std::memory_order_acquire) != 0 || g_attr_tries >= 3 || step < g_attr_next_step) return;
    ++g_attr_tries;
    g_attr_next_step = step + 250;
    std::string why;
    if (resolve_attributes(&why)) {
        g_attr_state.store(1, std::memory_order_release);
        LOGI("attributes: on (%zu pairs resolved from the game's attribute resource)", g_attr_pairs.size());
    } else if (g_attr_tries >= 3) {
        g_attr_state.store(2, std::memory_order_release);
        LOGW("attributes: off: %s", why.c_str());
    } else {
        LOGI("attributes: not resolved yet (%s), trying again", why.c_str());
    }
}

// Where an attribute id lives: its pair and its slot.
const AttrPair* attr_pair_of(uint32_t id, int* slot) {
    for (const AttrPair& ap : g_attr_pairs)
        for (size_t i = 0; i < ap.p.attrs.size(); ++i)
            if (ap.p.attrs[i].id == id) return *slot = static_cast<int>(i), &ap;
    return nullptr;
}

struct AttrLoaded {
    uint8_t* comp = nullptr;
    int32_t* values = nullptr;
    uint8_t count = 0;
};
bool attr_load(uint32_t entity, const AttrPair& ap, AttrLoaded* out) {
    uint64_t size = 0;
    auto* comp = static_cast<uint8_t*>(component(world(), ap.comp_hash, entity, &size));
    if (!comp) return false;
    out->comp = comp;
    return attr_values(comp, size, ap.p.root_id, &out->values, &out->count) && out->count > ap.p.cur_slot &&
           out->count > ap.p.max_slot;
}
bool attr_slot(const AttrLoaded& l, int slot, int32_t* v) { return slot >= 0 && slot < l.count && read_i32(l.values + slot, v); }

void attr_fill(const AttrPair& ap, const AttrLoaded& l, uint32_t id, int slot, KilnAttributeValue* out) {
    const uint32_t size = out->size;
    *out = KilnAttributeValue{};
    out->size = size;
    out->id = id;
    out->kind = ap.p.kind;
    out->current_id = ap.p.cur_id;
    out->max_id = ap.p.max_id;
    out->is_current = id == ap.p.cur_id;
    attr_slot(l, slot, &out->value);
    attr_slot(l, ap.p.cur_slot, &out->current);
    out->has_max = attr_slot(l, ap.p.max_slot, &out->max);
    out->has_min = ap.p.min_slot >= 0 && attr_slot(l, ap.p.min_slot, &out->min);
}

// Common start of the four functions: availability, thread, the id's pair.
KilnResult attr_enter(uint32_t id, bool write, const AttrPair** ap, int* slot) {
    if (!g_health_ok || !world() || !registry()) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (g_attr_state.load(std::memory_order_acquire) != 1) return KILN_ERR_UNAVAILABLE;
    *ap = attr_pair_of(id, slot);
    if (!*ap) return KILN_ERR_INVALID_ARGUMENT;
    if (write && id != (*ap)->p.cur_id) return KILN_ERR_INVALID_ARGUMENT;
    return KILN_OK;
}

KilnResult t_attribute_ids(uint32_t kind, KilnAttributeIds* out) {
    if (!out || out->size < sizeof(KilnAttributeIds)) return KILN_ERR_INVALID_ARGUMENT;
    if (g_attr_state.load(std::memory_order_acquire) != 1) return KILN_ERR_UNAVAILABLE;
    for (const AttrPair& ap : g_attr_pairs) {
        if (ap.p.kind != kind) continue;
        const uint32_t size = out->size;
        *out = KilnAttributeIds{};
        out->size = size;
        out->kind = kind;
        out->current_id = ap.p.cur_id;
        out->min_id = ap.p.min_id;
        out->max_id = ap.p.max_id;
        out->component = ap.comp_hash;
        out->game_clamp = ap.p.game_clamp;
        return KILN_OK;
    }
    return KILN_ERR_INVALID_ARGUMENT;
}

KilnResult t_attribute_get(KilnEntity e, uint32_t id, KilnAttributeValue* out) {
    if (!out || out->size < sizeof(KilnAttributeValue)) return KILN_ERR_INVALID_ARGUMENT;
    const AttrPair* ap = nullptr;
    int slot = 0;
    if (KilnResult rc = attr_enter(id, false, &ap, &slot); rc != KILN_OK) return rc;
    AttrLoaded l;
    if (!attr_load(e, *ap, &l)) return KILN_ERR_NOT_FOUND;
    attr_fill(*ap, l, id, slot, out);
    return KILN_OK;
}

// Sets the pair's current value to `want` (already clamped). Health goes through set_health (god mode, dying list).
KilnResult attr_write(KilnEntity e, const AttrPair& ap, AttrLoaded& l, int64_t want, int32_t cur) {
    int32_t min = 0, max = 0;
    const bool has_max = attr_slot(l, ap.p.max_slot, &max);
    if (ap.p.min_slot >= 0) attr_slot(l, ap.p.min_slot, &min);
    if (has_max) want = std::min<int64_t>(std::max<int64_t>(want, min), std::max(max, min));
    else want = std::max<int64_t>(want, min);
    want = std::min<int64_t>(want, INT32_MAX);
    if (ap.p.kind == KILN_ATTR_HEALTH) {
        int32_t applied = 0;
        return t_set_health(e, static_cast<int32_t>(want), &applied);
    }
    // want and cur are both s32, so want - cur can need 33 bits (an extreme current value): then a second add from the
    // value the first one left (the game's formula may have clamped it).
    const NotedWrite note(ap.p.kind == KILN_ATTR_STAMINA || ap.p.kind == KILN_ATTR_MANA ? ap.p.kind : 0u, e, ap.comp_hash);
    for (int pass = 0; pass < 2 && want != cur; ++pass) {
        const int64_t step = std::clamp<int64_t>(want - cur, INT32_MIN, INT32_MAX);
        if (!attr_add_id(registry(), l.comp, static_cast<int32_t>(step), ap.p.cur_id)) return KILN_ERR_INTERNAL;
        if (step == want - cur) break;  // the usual case: one add
        if (!attr_slot(l, ap.p.cur_slot, &cur)) return KILN_ERR_INTERNAL;
    }
    note.done();
    return KILN_OK;
}

KilnResult attr_change(KilnEntity e, uint32_t id, int64_t value, bool relative, KilnAttributeValue* out) {
    if (out && out->size < sizeof(KilnAttributeValue)) return KILN_ERR_INVALID_ARGUMENT;
    const AttrPair* ap = nullptr;
    int slot = 0;
    if (KilnResult rc = attr_enter(id, true, &ap, &slot); rc != KILN_OK) return rc;
    AttrLoaded l;
    int32_t cur = 0;
    if (!attr_load(e, *ap, &l) || !attr_slot(l, ap->p.cur_slot, &cur)) return KILN_ERR_NOT_FOUND;
    if (KilnResult rc = attr_write(e, *ap, l, relative ? static_cast<int64_t>(cur) + value : value, cur); rc != KILN_OK) return rc;
    if (out) {
        AttrLoaded after;
        if (!attr_load(e, *ap, &after)) return KILN_ERR_NOT_FOUND;
        attr_fill(*ap, after, id, slot, out);
    }
    return KILN_OK;
}

KilnResult t_attribute_set(KilnEntity e, uint32_t id, int32_t value, KilnAttributeValue* out) {
    return attr_change(e, id, value, false, out);
}
KilnResult t_attribute_add(KilnEntity e, uint32_t id, int32_t delta, KilnAttributeValue* out) {
    return attr_change(e, id, delta, true, out);
}

// ============================================================================ max health (since 0.2.0-dev.32.11) ===
// Combat.RaiseMaxHealth: Kiln's share of a creature's Health_Max_Adder, the slot the game's own max-health modifiers add
// to (food, rings, armour); the game's formula makes the max Health_Max_Base + Health_Max_Adder and keeps the current
// value's share, and its network_health_attribute copies the max into NetworkHealth for every client. The slots come from
// the attribute resource by name (<Health>_Max_Base, <Health>_Max_Adder) next to the pair's own, the max formula must be
// exactly base + adder. The per-entity book, the identity match, the plan of each Pre and the entry checks:
// max_health_core.h (host-tested). Kiln's share is its own contribution and only its own writes change it; an entity is
// identified by kiln.world's generation of its id (else kiln.spawn's stamp) and never raised without one. Tick thread,
// never inside a world program's step (kiln.world in_program), except release_owner (the book's mutex).
// docs/re/combat.md "Maximum health".

struct MaxHealthSlots {
    int cur = -1, max = -1, base = -1, adder = -1;
    uint32_t adder_id = 0;
    bool keeps_share = false;
};
MaxHealthSlots g_mh;                    // written once with the attribute pairs (tick thread), read after g_mh_on
std::atomic<bool> g_mh_on{false};
std::mutex g_mh_mu;                     // g_mh_book (taken before g_mu, never inside it)
kc::maxhp::Book g_mh_book;
std::atomic<size_t> g_mh_count{0};      // entities in the book (Pre skips the pass at 0)
kiln::entitystamp::Source g_mh_stamps;  // kiln.spawn's identity stamp of an entity (SpawnTime / tracker serial)
std::atomic<const KilnWorldApi*> g_mh_world{nullptr};  // kiln.world v4: in_program, entity_open (looked up until found)
uint64_t c_mh_writes = 0, c_mh_rebased = 0, c_mh_gone = 0, c_mh_waits = 0;  // under g_mh_mu
bool g_mh_first_said = false, g_mh_wait_said = false;
uint32_t g_mh_open_said = 0;  // tick thread: kiln.world's entity_open answers logged (3 at most)
constexpr uint32_t kEnemyScalingHash = fnv1a("keen::ecs::DynamicEnemyScaling");  // the game's enemy_scaling re-bases it

const KilnWorldApi* mh_world() {
    const KilnWorldApi* w = g_mh_world.load(std::memory_order_acquire);
    if (!w && g_api) {
        w = static_cast<const KilnWorldApi*>(g_api->service(KilnStr{KILN_WORLD_SERVICE, std::strlen(KILN_WORLD_SERVICE)}, 4));
        if (w && w->header.size >= offsetof(KilnWorldApi, in_program) + sizeof(void*)) g_mh_world.store(w, std::memory_order_release);
        else w = nullptr;
    }
    return w;
}
// kiln.world: the calling thread is inside a world program's update or wrap stage (mid-step: no Health read or write)
bool mh_in_program() {
    const KilnWorldApi* w = mh_world();
    return w && w->in_program && w->in_program() != 0;
}
bool mh_world_reads() {
    const KilnWorldApi* w = mh_world();
    return w && w->header.size >= offsetof(KilnWorldApi, entity_open) + sizeof(void*) && w->entity_open;
}
bool mh_spawn_stamps() {
    return g_spawn_api && g_spawn_api->header.size >= offsetof(KilnSpawnApi, entity_info) + sizeof(void*) && g_spawn_api->entity_info;
}

void resolve_max_health(const std::vector<AttrPair>& pairs, const attr::Layout& L) {
    g_mh_on.store(false, std::memory_order_release);
    for (const AttrPair& ap : pairs) {
        if (ap.p.kind != KILN_ATTR_HEALTH) continue;
        attr::MaxBonus mb;
        std::string why;
        if (!attr::resolve_max_bonus(ap.p, L, &mb, &why)) {
            LOGW("max health: off: %s", why.c_str());
            return;
        }
        g_mh.cur = ap.p.cur_slot, g_mh.max = ap.p.max_slot, g_mh.base = mb.base_slot, g_mh.adder = mb.adder_slot;
        g_mh.adder_id = mb.adder_id;
        g_mh.keeps_share = mb.keeps_share;
        g_mh_on.store(true, std::memory_order_release);
        LOGI("max health: on (%s_Max = %s_Max_Base 0x%08X + %s_Max_Adder 0x%08X, slots %d + %d; the current value %s); identity: %s%s",
             ap.p.root.c_str(), ap.p.root.c_str(), mb.base_id, ap.p.root.c_str(), mb.adder_id, mb.base_slot, mb.adder_slot,
             mb.keeps_share ? "keeps its share of the max (the game's ScaleToNewMax)" : "stays as it is",
             mh_world_reads() ? "kiln.world's generation" : "", mh_world_reads() ? (mh_spawn_stamps() ? ", kiln.spawn's stamp" : "")
                                                                               : (mh_spawn_stamps() ? "kiln.spawn's stamp" : "NONE (raises refused)"));
        return;
    }
    LOGW("max health: off: no Health pair");
}

const AttrPair* mh_pair() {
    for (const AttrPair& ap : g_attr_pairs)
        if (ap.p.kind == KILN_ATTR_HEALTH) return &ap;
    return nullptr;
}

// What Kiln can prove about the entity under the id now (tick thread): kiln.world's generation and kiln.spawn's stamp.
kc::maxhp::IdentityNow mh_identity_now(uint32_t e) {
    kc::maxhp::IdentityNow n;
    if (mh_world_reads()) {
        const KilnResult rc = kc::maxhp::open_identity(g_owner, e, &n, mh_world()->entity_open);
        if (rc != KILN_OK && rc != KILN_ERR_NOT_FOUND && g_mh_open_said < 3 && ++g_mh_open_said)
            LOGI("max health: kiln.world entity_open(%u) answered %d (no generation this time; the spawn stamp decides)", e, rc);
    }
    uint64_t stamp = 0;
    if (g_mh_stamps.now(e, kiln::entitystamp::kSpawn, &stamp)) n.stamp = stamp;
    return n;
}
kc::maxhp::Identity mh_identity_of(const kc::maxhp::IdentityNow& n) {
    kc::maxhp::Identity id;
    id.has_gen = n.gen_read, id.gen = n.gen, id.stamp = n.stamp;
    return id;
}

// The entity's Health slots now (tick thread). false: no such entity or no Health.
bool mh_read(uint32_t e, kc::maxhp::Reading* r, uint8_t** comp) {
    const AttrPair* hp = mh_pair();
    AttrLoaded l;
    if (!hp || !attr_load(e, *hp, &l)) return false;
    if (!attr_slot(l, g_mh.cur, &r->current) || !attr_slot(l, g_mh.max, &r->max) || !attr_slot(l, g_mh.base, &r->base) ||
        !attr_slot(l, g_mh.adder, &r->adder))
        return false;
    r->rescaled_by_game = component(world(), kEnemyScalingHash, e) != nullptr;
    *comp = l.comp;
    return true;
}

// Carries out a plan (tick thread, g_mh_mu held, the identity matched): Kiln's share through the game's attrAdd on the
// Adder slot (the max's formula re-runs), then the current value when the plan puts it back at its share. Commits.
KilnResult mh_carry(uint32_t e, const kc::maxhp::Plan& p, uint8_t* comp) {
    if (p.adder_delta != 0) {
        const NotedWrite note(KILN_WATCH_HEALTH, e, kHealthHash);
        if (!attr_add_id(registry(), comp, p.adder_delta, g_mh.adder_id)) return KILN_ERR_INTERNAL;
        note.done();
        ++c_mh_writes;
    }
    if (p.set_current) {
        int32_t applied = 0;
        if (t_set_health(e, p.current, &applied) == KILN_OK) ++c_mh_rebased;
    }
    kc::maxhp::Reading after;
    uint8_t* c2 = nullptr;
    if (!mh_read(e, &after, &c2)) return KILN_ERR_NOT_FOUND;
    if (!g_mh_first_said && p.adder_delta != 0) {
        g_mh_first_said = true;
        LOGI("max health: first raise: entity %u natural %d + Kiln %d -> max %d (current %d)", e, p.natural, p.bonus, after.max, after.current);
    }
    if (after.max != p.natural + p.bonus)
        LOGW("max health: entity %u: the max is %d after the write, %d expected (natural %d + Kiln %d)", e, after.max,
             p.natural + p.bonus, p.natural, p.bonus);
    g_mh_book.commit(e, p, after);
    return KILN_OK;
}

// The plan's reading of a raised entity: its slots and its identity against the one raised.
bool mh_reading(uint32_t e, const kc::maxhp::Entry& en, kc::maxhp::Reading* r, uint8_t** comp) {
    if (!mh_read(e, r, comp)) return false;
    r->match = kc::maxhp::match(en.id, mh_identity_now(e));
    return true;
}

// Each Pre: every raised entity follows its plan; entities gone (no Health, another entity under the id) are forgotten
// without a write; one whose identity cannot be checked now waits (nothing written).
void max_health_pre() {
    if (!g_mh_on.load(std::memory_order_acquire) || g_mh_count.load(std::memory_order_relaxed) == 0) return;
    if (g_attr_state.load(std::memory_order_acquire) != 1 || mh_in_program()) return;
    std::lock_guard lock(g_mh_mu);
    for (uint32_t e : g_mh_book.entities()) {
        kc::maxhp::Entry* en = g_mh_book.find(e);
        if (!en) continue;
        kc::maxhp::Reading r;
        uint8_t* comp = nullptr;
        if (!mh_reading(e, *en, &r, &comp)) {
            g_mh_book.erase(e);
            ++c_mh_gone;
            continue;
        }
        const kc::maxhp::Plan p = kc::maxhp::plan(*en, r);
        if (p.gone) {
            LOGI("max health: entity %u is another entity now: its raise ended (nothing written)", e);
            g_mh_book.erase(e);
            ++c_mh_gone;
            continue;
        }
        if (p.wait) {
            if (!g_mh_wait_said) LOGI("max health: entity %u: its identity could not be checked this step; nothing written (said once)", e);
            g_mh_wait_said = true;
            ++c_mh_waits;
            continue;
        }
        if (p.set_current) LOGI("max health: entity %u: the game re-based its health (base %d -> %d): current %d -> %d of %d", e,
                                en->last_base, r.base, r.current, p.current, p.natural + p.bonus);
        if (mh_carry(e, p, comp) != KILN_OK) g_mh_book.erase(e);
    }
    g_mh_count.store(g_mh_book.size(), std::memory_order_relaxed);
}

// The common start of the three functions (kc::maxhp::enter: in_program first, then availability, arguments, thread).
KilnResult mh_enter(KilnOwner owner, KilnEntity e, KilnMaxHealth* out, bool write) {
    kc::maxhp::EnterState s;
    s.out_ok = out && out->size >= sizeof(KilnMaxHealth);
    if (s.out_ok) {
        const uint32_t size = out->size;
        *out = KilnMaxHealth{};
        out->size = size;
    }
    s.in_program = mh_in_program();
    s.attr_state = g_attr_state.load(std::memory_order_acquire);
    s.mh_on = g_mh_on.load(std::memory_order_acquire);
    s.health_ok = g_health_ok;
    s.world_ready = world() && registry();
    s.identity_source = mh_world_reads() || mh_spawn_stamps();
    s.write = write;
    s.owner = owner;
    s.entity = e;
    s.player = is_player_id(e);
    s.on_tick = on_tick();
    const kc::maxhp::EnterResult r = kc::maxhp::enter(s);
    if (s.out_ok) out->refusal = r.refusal;
    return r.rc;
}

void mh_fill(KilnMaxHealth* out, KilnOwner owner, const kc::maxhp::Reading& r, const kc::maxhp::Entry* en) {
    out->current = r.current;
    out->max = r.max;
    out->bonus = en ? std::max(en->applied, 0) : 0;
    out->natural = r.max - out->bonus;
    out->target = en ? en->target() : 0;
    if (en && owner)
        if (auto it = en->targets.find(owner); it != en->targets.end()) out->own_target = it->second;
}

KilnResult t_max_health_raise(KilnOwner owner, KilnEntity e, int32_t at_least, KilnMaxHealth* out) {
    if (KilnResult rc = mh_enter(owner, e, out, true); rc != KILN_OK) return rc;
    if (at_least < 1 || at_least > KILN_MAX_HEALTH_TARGET_MAX) return out->refusal = KILN_MAX_HEALTH_REFUSAL_VALUE, KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mh_mu);
    // bugs-1206: under the book's lock, which the owner's posted release takes too: refused, or released after it
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;
    kc::maxhp::Reading r;
    uint8_t* comp = nullptr;
    if (!mh_read(e, &r, &comp)) return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
    const kc::maxhp::IdentityNow now = mh_identity_now(e);
    if (now.absent) return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
    if (kc::maxhp::Entry* old = g_mh_book.find(e)) {
        const kc::maxhp::Match m = kc::maxhp::match(old->id, now);
        if (m == kc::maxhp::Match::Other) {  // another entity under the id: the old raise ends without a write
            g_mh_book.erase(e);
            ++c_mh_gone;
        } else if (m == kc::maxhp::Match::Unknown) {  // cannot tell: no write, no change
            mh_fill(out, owner, r, old);
            return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_IDENTITY, KILN_ERR_INVALID_ARGUMENT;
        }
    }
    uint32_t refusal = KILN_MAX_HEALTH_REFUSAL_NONE;
    kc::maxhp::Entry* en = g_mh_book.raise(e, owner, at_least, mh_identity_of(now), &refusal);
    if (!en) {
        mh_fill(out, owner, r, nullptr);
        out->refusal = refusal;
        return refusal == KILN_MAX_HEALTH_REFUSAL_FULL ? KILN_ERR_BUFFER_TOO_SMALL : KILN_ERR_INVALID_ARGUMENT;
    }
    g_mh_count.store(g_mh_book.size(), std::memory_order_relaxed);
    r.match = kc::maxhp::Match::Same;  // just identified
    const kc::maxhp::Plan p = kc::maxhp::plan(*en, r);
    if (KilnResult rc = mh_carry(e, p, comp); rc != KILN_OK) {
        g_mh_book.release(e, owner);  // nothing of this raise is kept when its write failed
        if (rc == KILN_ERR_NOT_FOUND) out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH;
        return rc;
    }
    kc::maxhp::Reading after;
    if (!mh_read(e, &after, &comp)) return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
    mh_fill(out, owner, after, g_mh_book.find(e));
    return KILN_OK;
}

KilnResult t_max_health_release(KilnOwner owner, KilnEntity e, KilnMaxHealth* out) {
    if (KilnResult rc = mh_enter(owner, e, out, true); rc != KILN_OK) return rc;
    std::lock_guard lock(g_mh_mu);
    kc::maxhp::Reading r;
    uint8_t* comp = nullptr;
    kc::maxhp::Entry* en = g_mh_book.find(e);
    if (!mh_read(e, &r, &comp)) {
        if (en) g_mh_book.erase(e), ++c_mh_gone;  // gone: nothing to give back
        g_mh_count.store(g_mh_book.size(), std::memory_order_relaxed);
        return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
    }
    if (en) {
        r.match = kc::maxhp::match(en->id, mh_identity_now(e));
        if (r.match == kc::maxhp::Match::Other) {  // another entity: its slot is not Kiln's to touch
            g_mh_book.erase(e);
            ++c_mh_gone;
            en = nullptr;
        } else if (g_mh_book.release(e, owner) && r.match == kc::maxhp::Match::Same) {
            const kc::maxhp::Plan p = kc::maxhp::plan(*en, r);
            if (KilnResult rc = mh_carry(e, p, comp); rc != KILN_OK) return rc;
            if (!mh_read(e, &r, &comp)) return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
        }  // Unknown: the owner's raise is gone from the book; a later Pre gives the share back once the identity checks
    }
    g_mh_count.store(g_mh_book.size(), std::memory_order_relaxed);
    mh_fill(out, owner, r, g_mh_book.find(e));
    return KILN_OK;
}

KilnResult t_max_health_get(KilnOwner owner, KilnEntity e, KilnMaxHealth* out) {
    if (KilnResult rc = mh_enter(owner, e, out, false); rc != KILN_OK) return rc;
    std::lock_guard lock(g_mh_mu);
    kc::maxhp::Reading r;
    uint8_t* comp = nullptr;
    if (!mh_read(e, &r, &comp)) return out->refusal = KILN_MAX_HEALTH_REFUSAL_NO_HEALTH, KILN_ERR_NOT_FOUND;
    const kc::maxhp::Entry* en = g_mh_book.find(e);
    if (en && kc::maxhp::match(en->id, mh_identity_now(e)) == kc::maxhp::Match::Other) en = nullptr;  // not this entity's
    mh_fill(out, owner, r, en);
    return KILN_OK;
}

// release_owner's part (any thread): the owner's raises end; the next Pre gives back what no other raise needs.
size_t max_health_release_owner(KilnOwner owner) {
    std::lock_guard lock(g_mh_mu);
    return g_mh_book.release_owner(owner);
}

void max_health_world_reset() {
    std::lock_guard lock(g_mh_mu);
    if (g_mh_book.size())
        LOGI("max health: %zu raised entit(ies) forgotten with the world (%llu write(s), %llu re-base(s) corrected, %llu gone, %llu wait(s))",
             g_mh_book.size(), static_cast<unsigned long long>(c_mh_writes), static_cast<unsigned long long>(c_mh_rebased),
             static_cast<unsigned long long>(c_mh_gone), static_cast<unsigned long long>(c_mh_waits));
    g_mh_book.clear();
    g_mh_count.store(0, std::memory_order_relaxed);
}

// ============================================================================ table ==============================

KilnResult t_health(KilnEntity e, KilnHealth* out) {
    if (!out || out->size < sizeof(KilnHealth)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_health_ok || !world() || !registry()) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    int32_t cur = 0, max = 0;
    if (!read_health(world(), registry(), e, &cur, &max)) return KILN_ERR_NOT_FOUND;
    bool has_actor = false;
    out->current = cur;
    out->max = max;
    // Not the raw mark: the game's death program re-derives it from Health once per step, so right after a heal of a
    // dead entity (or SetHealth(0) of a living one) the raw mark is one step behind. `dead` is the mark as that run
    // will leave it (docs/re/combat.md "Death").
    out->dead = actor_dead_after_check(world(), e, cur, &has_actor);
    out->has_actor = has_actor;
    out->invulnerable = god_has(e);
    return KILN_OK;
}

KilnResult t_set_health(KilnEntity e, int32_t value, int32_t* applied) {
    if (!g_health_ok || !world() || !registry()) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    auto* comp = static_cast<uint8_t*>(component(world(), kHealthHash, e));
    int32_t *pc = nullptr, *pm = nullptr;
    if (!comp || !health_slots(registry(), comp, &pc, &pm)) return KILN_ERR_NOT_FOUND;
    int32_t cur = 0, max = 0;
    if (!read_health(world(), registry(), e, &cur, &max)) return KILN_ERR_NOT_FOUND;
    int32_t want = std::clamp(value, 0, std::max(max, 0));
    // God mode: never 0 (the game's death check runs in the step before the next Pre could restore it); a lower value
    // is undone at the next Pre like any other loss.
    if (want < 1 && god_has(e)) want = std::min(1, std::max(max, 0));
    // the villager guard: a villager with a combat body is never written below 1 (a 0 is the game's death of him)
    if (want < 1 && g_vg_armed.load(std::memory_order_acquire) && villager_body(e)) {
        want = vguard::set_floor(want, max);
        if (want >= 1) c_vg_floors.fetch_add(1, std::memory_order_relaxed);
    }
    if (want != cur && !add_health_noted(e, comp, want - cur)) return KILN_ERR_INTERNAL;
    read_health(world(), registry(), e, &cur, &max);
    {
        std::lock_guard lock(g_mu);
        if (auto f = g_god_floor.find(e); f != g_god_floor.end() && cur > f->second) f->second = cur;
        if (cur <= 0) g_dying[e] = g_step.load();
    }
    if (applied) *applied = cur;
    return KILN_OK;
}

KilnResult t_heal(KilnEntity e, int32_t amount, int32_t* healed) {
    if (amount < 0) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_health_ok || !world() || !registry()) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    int32_t cur = 0, max = 0;
    if (!read_health(world(), registry(), e, &cur, &max)) return KILN_ERR_NOT_FOUND;
    const int64_t want = std::min<int64_t>(static_cast<int64_t>(cur) + amount, max);
    int32_t now = cur;
    if (KilnResult rc = t_set_health(e, static_cast<int32_t>(want), &now); rc != KILN_OK) return rc;
    if (healed) *healed = now - cur;
    return KILN_OK;
}

KilnResult damage_impl(KilnOwner owner, const KilnDamageRequest* req, uint64_t* out_id) {
    if (!req || req->size < sizeof(KilnDamageRequest) || !req->target) return KILN_ERR_INVALID_ARGUMENT;
    if (!(req->flags & KILN_DAMAGE_KILL) && req->amount == 0) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_hits_ok || !world() || !registry() || !g_system.load()) return KILN_ERR_UNAVAILABLE;
    // the record's transforms and the flag bits this request sets come from the build's reflection (on_ready): a build
    // where one is missing refuses the request (the reason is in kiln.log), never a guessed layout
    const bool heal = !(req->flags & KILN_DAMAGE_KILL) && req->amount < 0;
    if (!damage_writable(DL, HB, heal, (req->flags & KILN_DAMAGE_FORCE_INTERRUPT) != 0)) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    WorldTransform tt{};
    if (!transform(world(), req->target, &tt)) return KILN_ERR_NOT_FOUND;
    if (req->flags & KILN_DAMAGE_NO_CREDIT) {
        // Tick thread, Pre: no job reads it now. The component is server-only (nothing to replicate).
        uint64_t size = 0;
        uint32_t was = 0;
        if (void* xs = component(world(), kExperienceSourceHash, req->target, &size); xs && size >= 4 && read_u32(xs, &was) && was) {
            const uint32_t none = 0;
            if (copy_bytes(xs, &none, 4)) LOGI("damage(): kill credit of %u cleared (was player %u)", req->target, was);
        }
    }
    Request q{};
    q.owner = owner;
    q.flags = req->flags;
    uint8_t* r = q.rec.b;
    std::memcpy(r + DL.target_transform, &tt, sizeof tt);
    const double tx = fixed_to_m(tt.pos[0]), ty = fixed_to_m(tt.pos[1]) + 1.0, tz = fixed_to_m(tt.pos[2]);
    float* pos = reinterpret_cast<float*>(r + HitOffsets::position);
    pos[0] = static_cast<float>(tx), pos[1] = static_cast<float>(ty), pos[2] = static_cast<float>(tz);
    float* nrm = reinterpret_cast<float*>(r + HitOffsets::normal);
    nrm[0] = 0, nrm[1] = 1, nrm[2] = 0;
    // the attacker's transform, else the engine's allocation default (pending-hit push): identity rotation, unit scale
    WorldTransform src = identity_transform(), at_t{};
    if (req->attacker && transform(world(), req->attacker, &at_t)) {
        src = at_t;
        double dx = tx - fixed_to_m(at_t.pos[0]), dz = tz - fixed_to_m(at_t.pos[2]);
        const double len = std::sqrt(dx * dx + dz * dz);
        float* dir = reinterpret_cast<float*>(r + HitOffsets::direction);
        if (len > 1e-3) dir[0] = static_cast<float>(dx / len), dir[2] = static_cast<float>(dz / len);
    }
    std::memcpy(r + DL.source_transform, &src, sizeof src);
    at<uint32_t>(r, H.root_source) = req->attacker;
    at<uint32_t>(r, H.target) = req->target;
    at<uint32_t>(r, H.root_target) = req->target;
    at<uint32_t>(r, H.source) = req->source ? req->source : req->attacker;
    at<uint32_t>(r, HitOffsets::permission_source) = req->attacker;
    uint32_t flags = 0;
    if (req->flags & KILN_DAMAGE_FORCE_INTERRUPT) flags |= HB.force_interrupt;
    if (heal) flags |= HB.healing;
    at<uint32_t>(r, H.flags) = flags;
    at<int32_t>(r, H.health_change) = (req->flags & KILN_DAMAGE_KILL) ? -1 : -req->amount;
    at<float>(r, HitOffsets::aggro) = req->aggro;
    at<uint16_t>(r, HitOffsets::reaction) = req->reaction;
    at<uint8_t>(r, HitOffsets::push_back) = req->push_back;
    uint8_t faction = 0;
    if (const void* f = component(world(), kFactionHash, req->target)) read_u8(f, &faction);
    at<uint8_t>(r, HitOffsets::target_faction) = faction;
    at<uint8_t>(r, H.kind) = 0;
    at<uint8_t>(r, HitOffsets::send_hit_event) = (req->flags & KILN_DAMAGE_SILENT) ? 0 : 1;
    at<uint8_t>(r, HitOffsets::ignore_consecutive) = 0;
    if (req->flags & KILN_DAMAGE_KILL) {
        int32_t cur = 0, max = 0;
        if (read_health(world(), registry(), req->target, &cur, &max) && cur > 0)
            at<int32_t>(r, H.health_change) = -cur;
    }
    std::lock_guard lock(g_mu);
    q.id = g_next_id++;
    const uint32_t impact = kKilnImpactTag | (g_next_impact++ & 0xFFFFFF);
    at<uint32_t>(r, H.impact) = impact;
    ReqState s{};
    s.st.size = sizeof s.st;
    s.st.state = KILN_HIT_QUEUED;
    s.st.health_before = s.st.health_after = -1;
    s.step_req = g_step.load();
    s.owner = owner;
    g_req_state[q.id] = s;
    g_req_by_impact[impact] = q.id;
    g_requests.push_back(q);
    if (out_id) *out_id = q.id;
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOGI("first damage() request: target %u attacker %u amount %d flags 0x%x (impact 0x%08x)", req->target,
             req->attacker, req->amount, req->flags, impact);
    }
    return KILN_OK;
}

// The old API's hit (Combat.Damage / Kill, EMF's, a native mod's): the same request, counted as its owner's creatureState
// damage / kill action when it concludes (never journaled: the health it took is the action's effect).
KilnResult t_damage(KilnOwner owner, const KilnDamageRequest* req, uint64_t* out_id) {
    uint64_t id = 0;
    const KilnResult rc = damage_impl(owner, req, &id);
    if (out_id) *out_id = id;
    if (rc == KILN_OK && req)
        kc::gatebind::note_hit(owner, id, req->target, (req->flags & KILN_DAMAGE_KILL) != 0, req->amount,
                               (req->flags & KILN_DAMAGE_KILL) ? "Combat.Kill" : "Combat.Damage");
    return rc;
}

KilnResult t_hit_status(uint64_t id, KilnHitStatus* out) {
    if (!out || out->size < sizeof(KilnHitStatus)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mu);
    auto s = g_req_state.find(id);
    if (s == g_req_state.end()) return KILN_ERR_NOT_FOUND;
    const uint32_t size = out->size;
    *out = s->second.st;
    out->size = size;
    if (out->state == KILN_HIT_QUEUED || out->state == KILN_HIT_HELD)
        out->steps = static_cast<uint32_t>(g_step.load() - s->second.step_req);
    return KILN_OK;
}

KilnResult t_set_invulnerable(KilnOwner owner, KilnEntity e, bool on) {
    if (!e) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_health_ok) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    int32_t cur = -1, max = 0;
    if (on && !read_health(world(), registry(), e, &cur, &max)) return KILN_ERR_NOT_FOUND;
    std::lock_guard lock(g_mu);
    if (on && kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206: under g_mu, as the owner's release
    if (on) {
        auto& holders = g_god[e];
        holders.insert(owner);
        if (!g_god_floor.count(e)) g_god_floor[e] = cur;
    } else if (auto it = g_god.find(e); it != g_god.end()) {
        it->second.erase(owner);
        if (it->second.empty()) {
            g_god.erase(it);
            g_god_floor.erase(e);
        }
    }
    g_god_count.store(static_cast<uint32_t>(g_god.size()));
    return KILN_OK;
}
KilnResult t_set_invulnerable_gated(KilnOwner owner, KilnEntity e, bool on) {
    const KilnResult rc = t_set_invulnerable(owner, e, on);
    if (rc == KILN_OK) kc::gatebind::god_hold(owner, e, on);  // the holder's Gate pin (session only), outside g_mu
    return rc;
}

bool t_invulnerable(KilnEntity e) { return god_has(e); }

// release_owner's part after the drain (never waits): god mode, max-health raises, queued hits, the Gate's god pins
void release_held(KilnOwner owner);
KilnResult t_release_owner(KilnOwner owner) {
    if(kc::inlinehit::inside)return KILN_ERR_WRONG_THREAD;
    try {
        const auto inline_rc=g_inline_callbacks.retire(owner);
        if(inline_rc!=KILN_OK)return inline_rc;
        const auto env_rc=kc::environment::release(owner);if(env_rc!=KILN_OK)return env_rc;
    } catch(...) { return KILN_ERR_INTERNAL; }
    release_held(owner);
    return KILN_OK;
}
void release_held(KilnOwner owner) {
    kc::gatebind::owner_released(owner);
    max_health_release_owner(owner);  // its max-health raises end (the next Pre gives the share back); before g_mu
    std::lock_guard lock(g_mu);
    for (auto it = g_god.begin(); it != g_god.end();) {
        it->second.erase(owner);
        if (it->second.empty()) {
            g_god_floor.erase(it->first);
            it = g_god.erase(it);
        } else {
            ++it;
        }
    }
    g_god_count.store(static_cast<uint32_t>(g_god.size()));
    std::erase_if(g_requests, [&](const Request& q) {
        if (q.owner != owner) return false;
        if (auto s = g_req_state.find(q.id); s != g_req_state.end()) s->second.st.state = KILN_HIT_DROPPED;
        return true;
    });
}

KilnResult t_set_listener(KilnCombatListenerFn fn, void* user) {
    g_listener_user.store(user);
    g_listener.store(fn);
    if (!fn) g_interest.store(0);
    LOGI("listener %s", fn ? "set" : "removed");
    return KILN_OK;
}

KilnResult t_status(KilnCombatStatus* out) {
    // Callers built before the fall/regen fields pass the shorter size and get the fields they know.
    if (!out || out->size < offsetof(KilnCombatStatus, falls)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t want = out->size;
    KilnCombatStatus full{};
    KilnCombatStatus* o = &full;
    o->size = want < sizeof full ? want : static_cast<uint32_t>(sizeof full);
    o->falls = g_falls_ok;
    o->regen = g_regen_ok;
    o->attr_heals = g_attr_ok;
    o->falls_seen = c_falls.load();
    o->falls_canceled = c_falls_canceled.load();
    o->falls_modified = c_falls_modified.load();
    o->regen_seen = c_regen.load();
    o->regen_canceled = c_regen_canceled.load();
    o->attr_heals_seen = c_attr.load();
    o->attr_heals_corrected = c_attr_corrected.load();
    o->knockbacks_seen = c_kb.load();
    o->knockbacks_modified = c_kb_modified.load();
    KilnCombatStatus* const user = out;
    out = o;
    out->health = g_health_ok && registry();
    out->hits = g_hits_ok && g_system.load();
    out->deaths = g_deaths_ok;
    out->holding = g_holding.load();
    out->interest = g_interest.load();
    out->hits_seen = c_seen.load();
    out->hits_held = c_held.load();
    out->hits_released = c_released.load();
    out->hits_canceled = c_canceled.load();
    out->hits_modified = c_modified.load();
    out->kiln_hits = c_kiln.load();
    out->god_blocked = c_god.load();
    out->god_restored = c_god_restored.load();
    out->deaths_seen = c_deaths.load();
    out->events_delivered = c_delivered.load();
    out->invulnerable = g_god_count.load();
    out->game_died_events = c_game_died.load();
    out->hits_deferred = c_deferred.load();
    out->drops_seen = c_drops.load();
    out->drops_canceled = c_drops_canceled.load();
    out->repeat_hits = c_repeats.load();
    std::memcpy(user, o, o->size);
    return KILN_OK;
}

// A handler added between two steps: the kinds it wants count from now, not from the listener's next return (which sets
// the whole mask as before, and is the only place the mask narrows). Without this a hit on a new watcher's entity was
// held by the widened filter and then let go unannounced, because its kind was not in the mask yet.
void widen_interest(uint32_t mask) {
    if (!mask || !g_listener.load()) return;
    uint32_t old, next;
    bool began = false;
    {
        std::lock_guard lock(g_interest_mu);
        g_widened |= mask;
        old = g_interest.fetch_or(mask);
        next = old | mask;
        const bool hold = (next & (KILN_COMBAT_MASK(KILN_COMBAT_HURT) | KILN_COMBAT_MASK(KILN_COMBAT_HEAL) |
                                   KILN_COMBAT_MASK(KILN_COMBAT_KNOCKBACK))) != 0 &&
                          g_hits_ok;
        if (hold) began = !g_holding.exchange(true);
    }
    if (next == old) return;
    if (began) LOGI("holding entity hits for the listener (interest 0x%x, a handler was added)", next);
    else LOGI("listener interest 0x%x (a handler was added)", next);
}

KilnResult KILN_CALL t_hold_filter(const KilnEntity* entities, uint32_t count, uint32_t interest) {
    if (count > HoldFilter::kMax || (count && !entities)) return KILN_ERR_INVALID_ARGUMENT;
    {
        std::lock_guard lock(g_mu);
        // said only when it changes: it is pushed at every added subscription, whatever the event
        if (g_hold_filter.set(entities, count))
            LOGI("hold filter: %s (%llu hit(s) let through unheld so far)",
                 g_hold_filter.all() ? "every hit" : (std::to_string(g_hold_filter.size()) + " watched entit(ies)").c_str(),
                 static_cast<unsigned long long>(c_unheld.load()));
    }
    widen_interest(interest);
    return KILN_OK;
}

// ---- the Gate (creatureState): the writes with their caller's owner, journaled under it ----
KilnResult value_note(KilnOwner owner, KilnEntity e, const char* field, KilnGateKey* key, KilnContentValue* before) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t f = kc::gatebind::field_index(field);
    if (f != UINT32_MAX) kc::gatebind::value(e, f, key, before);
    return KILN_OK;
}
void value_noted(KilnOwner owner, KilnEntity e, const char* field, const KilnGateKey& key, const KilnContentValue& before, const char* source) {
    const uint32_t f = kc::gatebind::field_index(field);
    KilnGateKey k2{};
    KilnContentValue after{};
    if (f == UINT32_MAX || before.type == KILN_CV_NONE || !kc::gatebind::value(e, f, &k2, &after)) return;
    if (after.i == before.i) return;  // nothing changed: nothing to journal
    kc::gatebind::note_value(owner, f, key, before, after, source);
}
const char* attr_field(uint32_t id) {
    int slot = 0;
    const AttrPair* ap = attr_pair_of(id, &slot);
    if (!ap) return nullptr;
    switch (ap->p.kind) {
        case KILN_ATTR_HEALTH: return "health";
        case KILN_ATTR_STAMINA: return "attributes.stamina";
        case KILN_ATTR_MANA: return "attributes.mana";
        case KILN_ATTR_BODY_HEAT: return "attributes.bodyHeat";
        case KILN_ATTR_OXYGEN: return "attributes.oxygen";
        default: return nullptr;
    }
}
KilnResult t_set_health_by(KilnOwner owner, KilnEntity e, int32_t value, int32_t* applied) {
    KilnGateKey key{};
    KilnContentValue before{};
    if (KilnResult rc = value_note(owner, e, "health", &key, &before); rc != KILN_OK) return rc;
    const KilnResult rc = t_set_health(e, value, applied);
    if (rc == KILN_OK) value_noted(owner, e, "health", key, before, "Combat.SetHealth");
    return rc;
}
KilnResult t_heal_by(KilnOwner owner, KilnEntity e, int32_t amount, int32_t* healed) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    int32_t h = 0;
    const KilnResult rc = t_heal(e, amount, &h);
    if (healed) *healed = h;
    if (rc == KILN_OK) {
        int32_t cur = 0, max = 0;
        if (world() && registry()) read_health(world(), registry(), e, &cur, &max);
        kc::gatebind::note_heal(owner, e, amount, h, cur, "Combat.Heal");
    }
    return rc;
}
KilnResult attr_by(KilnOwner owner, KilnEntity e, uint32_t id, int32_t v, bool relative, KilnAttributeValue* out) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    const char* field = attr_field(id);
    KilnGateKey key{};
    KilnContentValue before{};
    if (field) value_note(owner, e, field, &key, &before);
    const KilnResult rc = relative ? t_attribute_add(e, id, v, out) : t_attribute_set(e, id, v, out);
    if (rc == KILN_OK && field) value_noted(owner, e, field, key, before, relative ? "Attributes.Add" : "Attributes.Set");
    return rc;
}
KilnResult t_attribute_set_by(KilnOwner owner, KilnEntity e, uint32_t id, int32_t v, KilnAttributeValue* out) { return attr_by(owner, e, id, v, false, out); }
KilnResult t_attribute_add_by(KilnOwner owner, KilnEntity e, uint32_t id, int32_t d, KilnAttributeValue* out) { return attr_by(owner, e, id, d, true, out); }

// The binder's Ops over kiln.combat's own code (gate_binder.cpp; its writes are the Gate's, never noted again)
kc::gatebind::CombatSide combat_side() {
    kc::gatebind::CombatSide s;
    s.health = [](uint32_t e, KilnHealth* out) { out->size = sizeof *out; return t_health(e, out); };
    s.set_health = [](uint32_t e, int32_t v) { int32_t a = 0; return t_set_health(e, v, &a); };
    s.attr_get = [](uint32_t e, uint32_t kind, int32_t* out) -> KilnResult {
        KilnAttributeIds ids{};
        ids.size = sizeof ids;
        if (KilnResult rc = t_attribute_ids(kind, &ids); rc != KILN_OK) return rc;
        KilnAttributeValue v{};
        v.size = sizeof v;
        if (KilnResult rc = t_attribute_get(e, ids.current_id, &v); rc != KILN_OK) return rc;
        *out = v.current;
        return KILN_OK;
    };
    s.attr_set = [](uint32_t e, uint32_t kind, int32_t v) -> KilnResult {
        KilnAttributeIds ids{};
        ids.size = sizeof ids;
        if (KilnResult rc = t_attribute_ids(kind, &ids); rc != KILN_OK) return rc;
        return t_attribute_set(e, ids.current_id, v, nullptr);
    };
    s.god_has = [](uint32_t e) { return god_has(e); };
    s.god_holders = [](uint32_t e) {
        std::lock_guard lock(g_mu);
        auto it = g_god.find(e);
        if (it == g_god.end()) return false;
        for (KilnOwner o : it->second)
            if (o != kGateGodHolder) return true;
        return false;
    };
    s.god_gate = [](uint32_t e, int state) {
        int32_t cur = -1, max = 0;
        const bool readable = state == 1 && world() && registry() && read_health(world(), registry(), e, &cur, &max);
        std::lock_guard lock(g_mu);
        if (state == 1) {
            g_god[e].insert(kGateGodHolder);
            if (!g_god_floor.count(e) && readable) g_god_floor[e] = cur;
        } else if (auto it = g_god.find(e); it != g_god.end()) {
            it->second.erase(kGateGodHolder);
            if (it->second.empty()) {
                g_god.erase(it);
                g_god_floor.erase(e);
            }
        }
        if (state == 0) g_god_off.insert(e);
        else g_god_off.erase(e);
        g_god_count.store(static_cast<uint32_t>(g_god.size()));
        g_god_off_count.store(static_cast<uint32_t>(g_god_off.size()));
    };
    s.damage = [](KilnOwner owner, const KilnDamageRequest* req, uint64_t* id) { return damage_impl(owner, req, id); };
    s.hit_status = [](uint64_t id, KilnHitStatus* out) { out->size = sizeof *out; return t_hit_status(id, out); };
    s.heal = [](uint32_t e, int32_t amount, int32_t* healed) { return t_heal(e, amount, healed); };
    return s;
}
// ---- kiln.combat.villagers (kiln_villager_guard.h) ----
KilnResult KILN_CALL vg_set_mode(KilnEntity e, uint32_t mode, uint32_t flags) {
    if (!e || mode > KILN_VILLAGER_DOWNED || (flags & ~KILN_VILLAGER_TARGETABLE)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_vg_on.load() || !g_vg_armed.load()) return KILN_ERR_UNAVAILABLE;
    if (!vguard::may_set(static_cast<uint8_t>(mode), g_vg_backstop.load())) return KILN_ERR_UNAVAILABLE;  // no backstop: no fight
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!villager_body(e)) return KILN_ERR_NOT_FOUND;
    return g_vg.set(e, static_cast<uint8_t>(mode), flags) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}
uint32_t KILN_CALL vg_mode(KilnEntity e, uint32_t* flags) { return g_vg.mode(e, flags); }
uint32_t KILN_CALL vg_read_downed(KilnVillagerDowned* out, uint32_t capacity) {
    if (!out || !capacity || !on_tick()) return 0;
    std::vector<vguard::Downed> d(std::min<uint32_t>(capacity, 1024));
    const size_t n = g_vg.read(d.data(), d.size());
    for (size_t i = 0; i < n; ++i)
        out[i] = KilnVillagerDowned{d[i].entity, d[i].attacker, d[i].health_before, d[i].damage, d[i].health_after, 0, d[i].step};
    return static_cast<uint32_t>(n);
}
KilnResult KILN_CALL vg_status(KilnVillagerGuardStatus* out) {
    if (!out || out->size < sizeof(KilnVillagerGuardStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    *out = KilnVillagerGuardStatus{};
    out->size = size;
    out->on = g_vg_on.load(), out->armed = g_vg_armed.load(), out->backstop = g_vg_backstop.load();
    out->records = static_cast<uint32_t>(g_vg.size());
    out->dropped_on = c_vg_drop_on.load(), out->dropped_by = c_vg_drop_by.load(), out->clamped = c_vg_clamped.load();
    out->floors = c_vg_floors.load(), out->backstops = c_vg_backstops.load(), out->downed_lost = g_vg.lost();
    const std::string detail = g_vg_on.load() ? (on_tick() ? g_vg_detail : std::string()) : g_vg_off;
    std::snprintf(out->detail, sizeof out->detail, "%s", detail.c_str());
    return KILN_OK;
}
const KilnVillagerGuardApi kGuardTable = {{sizeof(KilnVillagerGuardApi), KILN_VILLAGER_GUARD_VERSION}, &vg_set_mode, &vg_mode, &vg_read_downed, &vg_status};

KilnResult KILN_CALL t_hit_subscribe(KilnOwner owner,KilnInlineHitFn fn,void* user,KilnHandle* out) {
    if(out)*out=0;
    if(!owner || !fn || !out)return KILN_ERR_INVALID_ARGUMENT;
    if(kc::inlinehit::inside)return KILN_ERR_WRONG_THREAD;
    if(!g_inline_on.load() || g_inline_faulted.load())return KILN_ERR_UNAVAILABLE;
    try{return g_inline_callbacks.add(owner,fn,user,out);}catch(...){return KILN_ERR_INTERNAL;}
}
KilnResult KILN_CALL t_hit_unsubscribe(KilnOwner owner,KilnHandle handle) {
    if(!owner || !handle)return KILN_ERR_INVALID_ARGUMENT;
    try{return g_inline_callbacks.remove(owner,handle);}catch(...){return KILN_ERR_INTERNAL;}
}

const KilnCombatApi kTable = {
    {sizeof(KilnCombatApi), KILN_COMBAT_VERSION},
    &t_health, &t_set_health, &t_heal, &t_damage, &t_hit_status, &t_set_invulnerable_gated, &t_invulnerable,
    &t_release_owner, &t_set_listener, &t_status,
    &t_attribute_ids, &t_attribute_get, &t_attribute_set, &t_attribute_add,
    &t_hold_filter,  // since 0.2.0-dev.27
    &t_set_health_by, &t_heal_by, &t_attribute_set_by, &t_attribute_add_by,  // since 0.2.0-dev.32 round 3 (the Gate)
    &t_max_health_raise, &t_max_health_release, &t_max_health_get,          // since 0.2.0-dev.32.11
    &t_hit_subscribe, &t_hit_unsubscribe,
    &kc::environment::subscribe, &kc::environment::unsubscribe, &kc::environment::status,
};

// bugs-1206 (services/owner_retire.h, owner-retire-p1): the core revoked `owner`. Admission closes here, on the revoking
// thread (also inside a hit callback), never waiting: its hit and environment callbacks start no more, even in the step
// that is running, and its later hit_subscribe, environment_subscribe, max_health_raise and set_invulnerable answer
// KILN_ERR_REVOKED (their checks run under the locks the release takes). God mode, max-health raises and queued hits end
// at once on the tick thread outside a hit callback (they never wait); the drain (waiting for a callback still running)
// and, from another thread, the rest run as release_owner from a task posted to the tick thread, never here.
void owner_retired(KilnOwner owner) { t_release_owner(owner); }
void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    g_inline_callbacks.close_owner(owner);
    kc::environment::close_owner(owner);
    if (!kc::inlinehit::inside && g_api->on_tick_thread && g_api->on_tick_thread()) release_held(owner);
    if (!kiln::retire::defer<&owner_retired>(g_api, g_owner, owner))
        LOGW("owner %llu revoked: its hit callbacks are closed; the rest waits for release_owner (no task could be posted)",
             static_cast<unsigned long long>(owner));
}

// ============================================================================ boot ===============================

bool sym(const char* name, uintptr_t* out) {
    return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out;
}
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

void resolve() {
    uintptr_t a = 0;
    if (sym("combat/AttrFind", &a)) E.attr_find = reinterpret_cast<AttrFindFn>(a);
    if (sym("combat/AttrAdd", &a)) E.attr_add = reinterpret_cast<AttrAddFn>(a);
    if (sym("GetComponent", &a)) E.get_component = reinterpret_cast<GetComponentFn>(a);
    if (sym("GetEntityTransform", &a)) E.get_transform = reinterpret_cast<GetEntityTransformFn>(a);
    if (sym("combat/AllocPendingHit", &a)) E.alloc_hit = reinterpret_cast<AllocPendingHitFn>(a);
    if (sym("combat/AlreadyHit", &a)) E.already_hit = reinterpret_cast<AlreadyHitFn>(a);
    sym("combat/ApplyHit", &E.apply_hit);
    sym("combat/HitConclusion", &E.conclusion);
    cst("combat/actor.state", &E.actor_state);
    // The override layer of the game's state test; without it the raw state bits are read (as before).
    int64_t af = -1, on = -1, off = -1;
    uintptr_t state_test = 0;
    if (feat("combat.actor_states") && sym("combat/ActorStateTest", &state_test) && cst("combat/actor.state_flags", &af) &&
        cst("combat/actor.state_on", &on) && cst("combat/actor.state_off", &off) && af > 0 && on > 0 && off > 0)
        E.actor_flags = af, E.actor_on = on, E.actor_off = off;
    LOGI("actor state: +0x%llx%s", static_cast<unsigned long long>(E.actor_state),
         E.actor_flags >= 0 ? " through the game's state test (override flag, on/off layers resolved)" : " raw bits (state test unresolved)");
    const bool singletons = g_api->size >= offsetof(KilnApi, singleton) + sizeof(void*) && g_api->singleton &&
                            g_api->server_world && feat("singletons");
    // the attribute layout the game's add-to-attribute reads (since 0.2.0-dev.32.16 captured: @combat/AttrAdd.layout,
    // inputs of combat.health): positive disp8 operands of those reads
    int64_t slot = -1, storage = -1, aflags = -1, count = -1;
    const auto disp8_pos = [](int64_t v) { return v >= 0 && v < 0x80; };  // a positive disp8 (x86-64 encoding)
    const bool attr_layout = cst("combat/attr.desc_slot", &slot) && cst("combat/attr.storage", &storage) &&
                             cst("combat/attr.flags", &aflags) && cst("combat/attr.count", &count) && disp8_pos(slot) &&
                             disp8_pos(storage) && disp8_pos(aflags) && disp8_pos(count);
    g_health_ok = feat("combat.health") && E.attr_find && E.attr_add && E.get_component && singletons && attr_layout;
    if (g_health_ok) {
        E.attr_slot = slot, E.attr_storage = storage, E.attr_flags = aflags, E.attr_count = count;
        E.attr_min = (std::max)({int64_t{sizeof(uint32_t)}, storage + int64_t{sizeof(uint16_t)}, aflags + 1, count + 1});
    }
    int64_t size = 0, kind = 0, flags = 0, hc = 0;
    HitFields ent;  // the entity ids (since 0.2.0-dev.32.16 captured: @combat/HitConclusion.entities, inputs of combat.hits)
    g_hits_ok = g_health_ok && feat("combat.hits") && E.alloc_hit && E.apply_hit && E.conclusion && E.get_transform &&
                cst("combat/hits.pool", &E.hits_pool) && cst("combat/hits.count", &E.hits_count) &&
                cst("combat/hit.size", &size) && cst("combat/hit.kind", &kind) && cst("combat/hit.flags", &flags) &&
                cst("combat/hit.health_change", &hc) && cst("combat/hit.target", &ent.target) &&
                cst("combat/hit.root_target", &ent.root_target) && cst("combat/hit.source", &ent.source) &&
                cst("combat/hit.root_source", &ent.root_source) && cst("combat/hit.impact", &ent.impact) &&
                E.hits_count == E.hits_pool + 8 &&
                // the fixed (uncaptured) fields sit between these; a different record means a different layout
                size == 0x150 && kind == 0x144 && flags == 0x98 && hc == 0xBC && ent.fits(size);
    if (g_hits_ok) H.size = size, H.kind = kind, H.flags = flags, H.health_change = hc, static_cast<HitFields&>(H) = ent;
    g_deaths_ok = feat("combat.deaths") && cst("combat/evq.first", &E.evq_first) &&
                  cst("combat/evq.blocks", &E.evq_blocks) && cst("combat/evq.count", &E.evq_count) &&
                  cst("combat/evq.next", &E.evq_next) && cst("combat/evq.block_shift", &E.evq_shift) &&
                  E.evq_shift >= 8 && E.evq_shift <= 16 && E.actor_state > 0;
    // Falls, regeneration, attribute heals (mid points; docs/re/combat.md "Fall damage", "Regeneration").
    uintptr_t ce = 0, fall_eid = 0;
    if (sym("world/CurrentEntityId", &ce)) E.current_entity = reinterpret_cast<Engine::CurrentEntityFn>(ce);
    int64_t frame = 0, pct = -1, pct2 = -1;
    g_falls_ok = g_health_ok && feat("combat.falls") && E.current_entity && sym("combat/FallCheck", &E.fall_check) &&
                 sym("combat/FallStore", &E.fall_store) && sym("combat/FallEntityId", &fall_eid) && fall_eid == ce &&
                 cst("combat/fall.frame", &frame) && cst("combat/fall.pct", &pct) && cst("combat/fall.pct2", &pct2) &&
                 pct == pct2 && pct == 0xC && frame >= 0x80 && frame <= 0xFF;
    if (g_falls_ok) {
        E.fall_frame = frame - 0x100;  // a negative rbp displacement (disp8)
        E.fall_pct = pct;
    }
    g_regen_ok = g_health_ok && feat("combat.regen") && E.current_entity && sym("combat/RegenAdd", &E.regen_add);
    g_attr_ok = g_health_ok && feat("combat.attr_heals") && sym("combat/AttrChangeRecord", &E.attr_record);
    LOGI("resolved: falls %s, regeneration %s, attribute heals %s", g_falls_ok ? "on" : "OFF", g_regen_ok ? "on" : "OFF",
         g_attr_ok ? "on" : "OFF");
    LOGI("resolved: health %s, hits %s (record 0x%llx), deaths %s", g_health_ok ? "on" : "OFF",
         g_hits_ok ? "on" : "OFF", static_cast<unsigned long long>(size), g_deaths_ok ? "on" : "OFF");
}

bool install_mid(kiln::MidHook2& h, uintptr_t at, void (*fn)(safetyhook::Context&), const char* what, const char* label) {
    if (!h.install(g_api, g_owner, at, fn, label)) {
        LOGE("mid hook %s at %p failed (%s)", what, reinterpret_cast<void*>(at), h.error());
        return false;
    }
    return true;
}

void install_mid_hooks() {
    if (g_falls_ok) {
        g_falls_ok = install_mid(g_fall_check_hook, E.fall_check, &hk_fall_check, "fall check", "combat/FallCheck") &&
                     install_mid(g_fall_store_hook, E.fall_store, &hk_fall_store, "fall store", "combat/FallStore");
        if (!g_falls_ok) g_fall_check_hook = {}, g_fall_store_hook = {};
    }
    if (g_regen_ok) g_regen_ok = install_mid(g_regen_hook, E.regen_add, &hk_regen, "regeneration add", "combat/RegenAdd");
    if (g_attr_ok)
        g_attr_ok = install_mid(g_attr_hook, E.attr_record, &hk_attr, "attribute change record", "combat/AttrChangeRecord");
    LOGI("mid hooks: fall_damage_infliction %s, health_recharge %s, changeAttributeValue %s", g_falls_ok ? "on" : "off",
         g_regen_ok ? "on" : "off", g_attr_ok ? "on" : "off");
}

bool install_hooks() {
    if (!g_hits_ok) return false;
    if (!g_conclusion_hook.install(g_api, g_owner, E.conclusion, reinterpret_cast<void*>(&hk_conclusion), "combat/HitConclusion")) {
        LOGE("hooking impact_hit_conclusion failed");
        return false;
    }
    if (!g_apply_hook.install(g_api, g_owner, E.apply_hit, reinterpret_cast<void*>(&hk_apply_hit), "combat/ApplyHit")) {
        LOGE("hooking applyHitToEntity failed");
        g_conclusion_hook.revoke();  // both or neither, as before
        return false;
    }
    return true;
}

// Row combat.villager_guard (kiln.content makes villager combat bodies only while it is on: its boot prepare reads it,
// after every on_ready).
void report_vg_row() {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    if (!caps || !caps->report) return;
    static const char kRow[] = "combat.villager_guard";
    const bool on = g_vg_on.load();
    const std::string text = on ? "lethal hits on villagers with a combat body leave 1 health" : g_vg_off;
    caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, on ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                 on ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

// ============================================================================ reflected layouts (on_ready) =======
// Since 0.2.0-dev.32.16: what kiln.combat writes or tests that the build's reflection (kiln.types) describes is read
// here, once, before the game runs (on_ready precedes the game's entry point): Kiln's WorldTransform view, the two
// transforms of a damage request's HitCandidate and the HitEventFlags bits it sets or reports. A name the build lacks
// turns off only what needs it, with a kiln.log line; nothing falls back to a compiled value.

void resolve_reflected() {
    const KilnTypesApi* T = g_types_api;
    std::string why;
    E.transform_ok = check_transform_layout(T, &why);
    if (!E.transform_ok) LOGW("transforms: off (%s): damage requests refuse and events carry no position", why.c_str());
    HB = hit_bits(T);
    if (!HB.killing_blow || !HB.healing || !HB.force_interrupt)
        LOGW("hit flags: keen::ecs::HitEventFlags lacks %s%s%s on this build (kiln.types): damage requests that need one refuse; "
             "events report lethal hits without the KillingBlow bit; a pet's rule counts every hit as an interrupt",
             HB.killing_blow ? "" : "WasKillingBlow ", HB.healing ? "" : "WasHealing ", HB.force_interrupt ? "" : "ForceInterrupt");
    // after combat.hits' own check (resolve()): without the feature sigdb's reason stands, and damage() refuses on it
    if (g_hits_ok) {
        why.clear();
        DL = check_damage_layout(T, E.transform_ok, H.size, &why);
        if (!DL.ok) LOGW("damage requests: off (%s)", why.c_str());
    }
    // a joined client's replicated health (the creatureState binder's replica reads): the build's NetworkHealth
    why.clear();
    const bool net_health = check_view(T, "keen::ecs::NetworkHealth", sizeof(cstate::NetworkHealth),
                                       {{"health", offsetof(cstate::NetworkHealth, current), sizeof(uint32_t)},
                                        {"healthMax", offsetof(cstate::NetworkHealth, max), sizeof(uint32_t)}},
                                       &why);
    kc::gatebind::set_network_health(net_health);
    if (!net_health && kc::gatebind::registered())
        LOGW("replicated health: off (%s): a joined client reads no creature's health through creatureState", why.c_str());
    LOGI("reflected: WorldTransform %s; HitEventFlags KillingBlow 0x%x, Healing 0x%x, ForceInterrupt 0x%x; damage record "
         "transforms %s (+0x%llx, +0x%llx)",
         E.transform_ok ? "matches" : "DIFFERS", HB.killing_blow, HB.healing, HB.force_interrupt, DL.ok ? "on" : "OFF",
         static_cast<unsigned long long>(DL.target_transform), static_cast<unsigned long long>(DL.source_transform));
}

void inline_caps() {
    const auto* caps=static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE,sizeof(KILN_CAPS_SERVICE)-1},1));
    if(!caps || caps->header.size<offsetof(KilnCapsApi,report)+sizeof(caps->report) || !caps->report)return;
    const bool fault=g_inline_faulted.load();const bool on=g_inline_on.load() && !fault;
    const std::string text=fault?"candidate copy/write faulted; inline hit changes are off until restart":
        on?"worker-safe snapshot and inline changes; entity hits only":
        !g_inline_layout.why.empty()?g_inline_layout.why:"qualified hit hooks are unavailable";
    static std::string previous;static const KilnCapsApi* reported=nullptr;
    if(caps==reported && previous==text)return;
    if(caps->report(g_owner,KilnStr{"combat.before_hit",17},on?KILN_CAP_AVAILABLE:KILN_CAP_UNAVAILABLE,
        on?KILN_CAP_REASON_NONE:fault?KILN_CAP_REASON_FAULTED:KILN_CAP_REASON_SYMBOL_MISSING,KilnStr{text.data(),text.size()})==KILN_OK){previous=text;reported=caps;}
}

void KILN_CALL on_ready(void*) {
    g_inline_layout=kc::inlinehit::resolve(kiln::game_enum::types(g_api),static_cast<uint32_t>(H.size));
    if(g_inline_layout.ok) {
        using namespace kc::inlinehit;
        for(const auto [field,offset]:std::initializer_list<std::pair<Field,int64_t>>{
            {Attacker,H.root_source},{Source,H.source},{Target,H.root_target},{Part,H.target},{Amount,H.health_change},
            {Flags,H.flags},{Impact,H.impact},{Kind,H.kind}})
            if(offset<0 || g_inline_layout.at[field]!=static_cast<uint64_t>(offset)) {
                g_inline_layout.ok=false;g_inline_layout.why="reflected hit fields disagree with the qualified hook captures";break;
            }
    }
    uintptr_t template_fn=0;
    if(sym("GetTemplateComponent",&template_fn))kc::inlinehit::get_template=reinterpret_cast<kc::inlinehit::TemplateFn>(template_fn);
    else if(g_inline_layout.ok)g_inline_layout.why="GetTemplateComponent is unavailable";
    g_inline_on=g_hits_ok && E.get_component && kc::inlinehit::get_template && g_inline_layout.ok;
    inline_caps();
    const auto*env_types=kiln::game_enum::types(g_api);uint32_t fog_width=0;
    g_env_fog_size=kiln::game_enum::type_size(env_types,"keen::ecs::EnvironmentSensor");
    g_env_death=kiln::game_enum::value(env_types,"keen::FogType","Death");
    g_env_fog=g_env_death>=0 && g_env_death<=255 && kiln::game_enum::field(env_types,"keen::ecs::EnvironmentSensor","fogType",&g_env_fog_at,&fog_width) &&
        fog_width==1 && g_env_fog_at<g_env_fog_size;
    kc::environment::ready(g_api,g_owner,&environment_read,g_health_ok);
    // the factions the shelter's and the villager guard's rules compare (factions.h), by name from the build's reflection,
    // before either reads them (since 0.2.0-dev.32.16); a missing name turns off the shelter (its on_ready) and the guard
    kc::game_factions() = read_factions(kiln::game_enum::types(g_api));
    if (g_vg_on.load() && !kc::game_factions().players_known()) {
        g_vg_on.store(false);
        g_vg_off = "the villager death guard cannot tell the players' side: " + factions_missing(kc::game_factions(), true);
        LOGW("villager guard: off (%s): kiln.content makes no villager combat body", g_vg_off.c_str());
        report_vg_row();
    }
    kc::speed::on_ready();
    kc::hostility::on_ready();
    kc::shelter::on_ready();
    char path[1024] = {};
    size_t len = 0;
    if (g_api->path(KILN_PATH_DATA, path, sizeof path - 32, &len) == KILN_OK) {
        std::string p(path, len);
        p += "\\kiln.combat\\watch-all";
        // p is UTF-8: a narrow Win32 call would read it in the ANSI code page
        std::wstring w(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), nullptr, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), w.data(), static_cast<int>(w.size()));
        g_watch_all = GetFileAttributesW(w.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (g_watch_all) LOGI("lab switch watch-all: RESPAWNED for every revived victim");
    }
    if (const auto* cc = static_cast<const KilnCreatureControlApi*>(
            g_api->service(KilnStr{KILN_CREATURE_CONTROL_SERVICE, std::strlen(KILN_CREATURE_CONTROL_SERVICE)}, 1));
        cc && cc->header.size >= offsetof(KilnCreatureControlApi, root_policy) + sizeof(cc->root_policy) && cc->root_policy)
        g_control.store(cc, std::memory_order_release);
    if (const auto* pets = static_cast<const KilnPetsApi*>(g_api->service(KilnStr{KILN_PETS_SERVICE, std::strlen(KILN_PETS_SERVICE)}, 1));
        pets && pets->header.size >= offsetof(KilnPetsApi, involved) + sizeof(pets->involved) && pets->hit_policy && pets->involved)
        g_pets.store(pets, std::memory_order_release);
    g_spawn_api = static_cast<const KilnSpawnApi*>(
        g_api->service(KilnStr{KILN_SPAWN_SERVICE, std::strlen(KILN_SPAWN_SERVICE)}, 1));
    if (g_spawn_api && g_spawn_api->header.size < sizeof(KilnSpawnApi)) g_spawn_api = nullptr;
    g_types_api = static_cast<const KilnTypesApi*>(g_api->service(KilnStr{KILN_TYPES_SERVICE, std::strlen(KILN_TYPES_SERVICE)}, 1));
    if (g_types_api && g_types_api->header.size < offsetof(KilnTypesApi, type_enum) + sizeof(void*)) g_types_api = nullptr;
    resolve_reflected();  // before the game runs: transforms, damage record transforms, hit flag bits
    g_assets_api = static_cast<const KilnAssetsApi*>(g_api->service(KilnStr{KILN_ASSETS_SERVICE, std::strlen(KILN_ASSETS_SERVICE)}, 1));
    if (g_assets_api && g_assets_api->header.size < offsetof(KilnAssetsApi, resource_list) + sizeof(void*)) g_assets_api = nullptr;
    LOGI("attributes: kiln.types %s, kiln.assets %s", g_types_api ? "found" : "MISSING", g_assets_api ? "found" : "MISSING");
    g_changes = kiln_component_changes_find(g_api);  // 07 S7: Kiln's own attribute writes are named in component watches
    if (!g_deaths_ok) return;
    // the event's own layout, by name (since 0.2.0-dev.32.16), and a record that fits the queue's blocks (evq.block_shift
    // is 8..16 here): without it no death is read
    if (std::string why; !died_layout(g_types_api, (int64_t{1} << E.evq_shift) - 8, &E.died_rec, &E.died_entity, &why)) {
        LOGW("%s: no death events", why.c_str());
        g_deaths_ok = false;
        return;
    }
    g_world_api = static_cast<const KilnWorldApi*>(
        g_api->service(KilnStr{KILN_WORLD_SERVICE, std::strlen(KILN_WORLD_SERVICE)}, 1));
    if (!g_world_api || g_world_api->header.size < sizeof(KilnWorldApi)) {
        LOGW("kiln.world is not available: no death events");
        g_deaths_ok = false;
        return;
    }
    static const KilnStr kEvents[] = {{"EntityDiedEvent", 15}};
    KilnProgramDesc d{};
    d.size = sizeof d;
    d.flags = KILN_PROGRAM_SYSTEM | KILN_PROGRAM_HOST_ONLY;
    d.name = KilnStr{"kiln_combat_deaths", 18};
    d.each = &died_each;
    d.events_in = KilnNames{kEvents, 1, 0};
    KilnHandle h = 0;
    if (KilnResult rc = g_world_api->register_program(g_owner, &d, &h); rc != KILN_OK) {
        LOGW("kiln.world refused program kiln_combat_deaths (%d): no death events", rc);
        g_deaths_ok = false;
        return;
    }
    g_died_program = h;
    g_died_slot = g_world_api->program_slot(h, KILN_SLOT_EVENT_IN, kEvents[0]);
    if (g_died_slot < 0) {
        LOGW("program kiln_combat_deaths: no events-in slot; no death events");
        g_deaths_ok = false;
        return;
    }
    LOGI("program kiln_combat_deaths registered through kiln.world (EntityDiedEvent in iterator slot %d)", g_died_slot);
}

}  // namespace

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, register_service) + sizeof(void*))
        return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    info->id = KilnStr{kName, std::strlen(kName)};
    info->version = KilnStr{"1", 1};
    info->on_ready = &on_ready;
    info->on_unload = [](void*) {
        kiln::retire::shut_down();  // bugs-1206: no owner-retiring task runs after this
        g_inline_on = false; g_inline_callbacks.close(); kc::environment::shutdown();
    };
    resolve();
    if (g_hits_ok && !install_hooks()) g_hits_ok = false;
    install_mid_hooks();
    if (g_hits_ok) LOGI("hooked impact_hit_conclusion %p and applyHitToEntity %p", reinterpret_cast<void*>(E.conclusion),
                        reinterpret_cast<void*>(E.apply_hit));
    KilnHandle h = 0;
    if (KilnResult rc = api->subscribe_tick(owner, KILN_TICK_PRE, &on_pre, nullptr, &h); rc != KILN_OK) return rc;
    // A hosting client destroys its server world when the player leaves (menu, another server); a core without world
    // events still gets the reset at the next world's first Pre (a new world pointer).
    KilnHandle wh = 0;
    const KilnResult wrc = api->size >= offsetof(KilnApi, subscribe_world) + sizeof(void*) && api->subscribe_world
                               ? api->subscribe_world(owner, &on_world_event, nullptr, &wh)
                               : KILN_ERR_UNAVAILABLE;
    if (wrc != KILN_OK) LOGI("no world events (rc %d): per-world state resets when a new server world starts", wrc);
    kc::speed::boot(api, owner);  // kiln.combat.speed (action speed): its own table, links only once a rate is set
    kc::gatebind::boot(api, owner, combat_side());  // the Gate's creatureState kind (no Gate on this core: nothing)
    g_mh_stamps.init(api);  // max health: kiln.spawn's identity stamps (looked up when first asked)
    kc::hostility::boot(api, owner);  // kiln.combat.hostility (player against player): attaches only once a pair is hostile
    // the villager guard: on with the hit hook and the health functions; kiln.content makes no villager combat body without it
    g_vg_on.store(g_hits_ok && g_health_ok);
    if (!g_vg_on.load())
        g_vg_off = std::string("the villager death guard needs the hit hook and the health functions: ") +
                   (!g_health_ok ? "combat.health" : "combat.hits") + " did not resolve on this build";
    report_vg_row();  // again at on_ready when the build lacks a faction the guard compares (factions.h)
    api->register_service(owner, KilnStr{KILN_VILLAGER_GUARD_SERVICE, std::strlen(KILN_VILLAGER_GUARD_SERVICE)}, &kGuardTable);
    // the shelter (kiln.combat.shelter, row combat.shelter): the villager guard's civilian path for players, on the same hook
    kc::shelter::boot(api, owner, g_hits_ok);
    // kiln.combat.damage (0.2.0-dev.32.9, kiln#174): the end of the game's damage computation; links only with a handler
    kc::damage::boot(api, owner, g_hits_ok, &damage_pending_index);
    if (!kiln::retire::attach(api, owner, &owner_retiring)) LOGI("kiln.hooks has no owner cleanup: a revoked owner's subscriptions stay");
    // Published even when parts are off on this build: those functions return KILN_ERR_UNAVAILABLE, status() says so.
    return api->register_service(owner, KilnStr{KILN_COMBAT_SERVICE, std::strlen(KILN_COMBAT_SERVICE)}, &kTable);
}
