// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.shelter, 0.2.0-dev.32.1: hits dropped in combat.cpp's applyHitToEntity hook and an enemy's buffs answered in applyBuff's Before attachment are behaviour hooks D7; since 0.2.0-dev.32.2 the aggro scan only reads and decides: an enemy forgets its sheltered players through kiln.world's frame ai.target binder, kiln.internal.world.aitarget, which writes, records the shared effect and notes it under the holds' owners; unproven in a real game)
// kiln.combat.shelter (0.2.0-dev.32.1): a player who is no one's target. Contract: native/core/abi/services/
// kiln_combat_shelter.h; the rules: shelter_core.h (host-tested); evidence: docs/re/npc-internals.md 3.7. Published by
// kiln-combat.dll beside kiln.combat.villagers, whose civilian path this extends to players:
//  - hits: combat.cpp's applyHitToEntity hook asks drops() for every damage hit while any player is sheltered (a bit
//    test; for a hit on a sheltered player one Faction read of the creature behind it, and for a trap's or the
//    environment's faction one DynamicAggro lookup: a trap's hit lands, a plant spitter's does not) and drops the hit as
//    for a civilian villager: no health or stamina change, no reaction, no HitEvent;
//  - aggro: kiln.npcai shields the sheltered players in the game's Hostile leaf (its Pre reads list()), so no enemy
//    gathers them as a candidate; and every kScanEvery Pre this file finds what an enemy already had (reads only) and
//    asks kiln.world's frame ai.target binder (kiln.internal.world.aitarget forget) to clear it in the coming step: the
//    aggro slots that name a sheltered player (as the game resets a slot: 0x167e80 zeroes the AggroTarget, 0x1b0 bytes, and
//    its path query's nextCheckTime; 0x16b180 and 0x1a8 bytes on server 27054986: the binder takes each build's layout
//    from its reflection) and a current target that is one (as the game drops a target: targetEntityId 0,
//    changeCounter + 1, flags 0; and the next target change allowed now), unless the switch timer holds it. The binder
//    re-reads the bytes and the claims when it runs, records one effect per enemy shared by the holds on the players it
//    forgot, and notes it to the Gate (frame[e:<enemy>].ai.target) under their owners. A hold's end is handed to it at the
//    next Pre (an ended claim: no write, nothing restored). Only when kiln.npcai's shield can run, the reflected layout
//    was found and the binder can apply (status.aggro); otherwise hits only, and the row says why;
//  - buffs: while anyone is sheltered, a Before attachment on the game's applyBuff native (kiln.abilities' native_attach,
//    no hook of its own; sigdb combat-shelter.json pins the native's arguments and answer) asks buff_drops() for a call
//    whose target is a sheltered player (a bit test for any other) and answers it as the game does when nothing is
//    applied (error 0, value 0): an enemy's debuff (its attack's impact, projectile, explosion and the pool it leaves all
//    have the enemy as their ImpactHierarchy root) never reaches the player. Attached at the first hold, let go after
//    kBuffIdle Pre runs with no one sheltered (status.buffs; the row says why when it cannot run).
// Holds end with their release, the owner's release (Kiln.Combat at a mod's unload), the player leaving (kiln.players'
// LEFT, or the entity gone at a scan) and the server world stopping (combat.cpp's reset_world).
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "combat_internal.h"
#include "hold_filter.h"
#include "kiln_api.h"
#include "services/kiln_abilities.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat_shelter.h"
#include "services/kiln_npcai.h"
#include "services/kiln_players.h"
#include "services/kiln_types.h"
#include "services/kiln_world.h"
#include "shelter_core.h"
#include "../owner_retire.h"
#include "../world/kiln_world_aitarget_internal.h"  // kiln.internal.world.aitarget: the frame ai.target binder's forget

namespace kc::shelter {
void boot(const KilnApi* api, KilnOwner owner, bool hits);
void on_ready();
bool any();
bool drops_hit(uintptr_t world, const uint8_t* hit, int32_t change);
void pre(uintptr_t world);
void world_reset();
}  // namespace kc::shelter

namespace {
using namespace kc;
using namespace kc::shelter;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
bool g_hits = false;  // the hit hook is in (combat.hits): set once at boot; off again at on_ready without the factions
std::string g_off;    // why the shelter is off while the hit hook is in (on_ready: keen::FactionType names missing)
Holds g_holds;

const KilnWorldApi* g_world = nullptr;
const KilnWorldAiTargetInternalApi* g_target = nullptr;  // kiln.world's frame ai.target binder (every aggro write is its)
const KilnTypesApi* g_types = nullptr;
const KilnNpcAiApi* g_npcai = nullptr;
const KilnCapsApi* g_caps = nullptr;

// the creature components the scan reads (FNV-1a of the qualified name: the key of the game's component lookups)
constexpr uint32_t kAggroHash = fnv1a("keen::ecs::DynamicAggro");
constexpr uint32_t kTargetsHash = fnv1a("keen::ecs::SelectedTargets");

// The reflected layout the scan reads by (-1: not found). Server 26430253: DynamicAggro 0xb20 {targets +0 (6 x
// AggroTarget 0x1b0: entityId +0x34), pathQueries +0xa20 (6 x 0x28: nextCheckTime +8), nextAllowedTargetChangeTime +0xb10};
// SelectedTargets {targets +0 (16 x TargetInfo 0x88: targetEntityId +0x64, changeCounter +0x80, flags +0x82)}. Server
// 27054986: DynamicAggro 0xaf0 (AggroTarget 0x1a8, pathQueries +0x9f0, nextAllowedTargetChangeTime +0xae0), the rest as before.
struct Layout {
    int64_t aggro_size = -1, slots = -1, slot_size = -1, slot_entity = -1, queries = -1, query_size = -1, query_next = -1,
            next_change = -1;
    int64_t targets_size = -1, target0 = -1, target_entity = -1, target_counter = -1, target_flags = -1;
    bool complete() const {
        return aggro_size > 0 && slots >= 0 && slot_size > 0 && slot_entity >= 0 && queries >= 0 && query_size > 0 &&
               query_next >= 0 && next_change >= 0 && targets_size > 0 && target0 >= 0 && target_entity >= 0 &&
               target_counter >= 0 && target_flags >= 0;
    }
    // every read the scan makes lies inside the component
    bool sane() const {
        return complete() && slot_size <= 0x400 && slots + kSlots * slot_size <= aggro_size && slot_entity + 4 <= slot_size &&
               queries + kSlots * query_size <= aggro_size && query_next + 8 <= query_size && next_change + 8 <= aggro_size &&
               target0 + target_entity + 4 <= targets_size && target0 + target_counter + 2 <= targets_size &&
               target0 + target_flags + 1 <= targets_size;
    }
};
Layout L;
bool g_layout = false;          // tick: L found and sane
uint32_t g_layout_tries = 0;    // tick: scans that looked for it
constexpr uint32_t kLayoutTries = 50;  // about 10 s of scans before aggro is decided off for want of the layout

std::atomic<int> g_aggro{-1};  // -1 not decided, 0 off, 1 on (status.aggro, the row)
std::mutex g_detail_mu;
std::string g_detail = "decided once a server world runs";  // g_detail_mu
uint64_t g_pres = 0;           // tick: Pre runs with a server world

std::atomic<uint64_t> c_hits{0}, c_slots{0}, c_targets{0}, c_kept{0}, c_ended{0};

// ---- buffs (the applyBuff attachment) ----
const KilnAbilitiesApi* g_ab = nullptr;
using IterSelfFn = uint32_t*(__fastcall*)(void* iter, uint32_t* out);
IterSelfFn g_iter_self = nullptr;      // combat/shelter.IterSelf: the iterator's entity, the source applyBuff passes on
int64_t g_ctx_iter = 0x30;             // NativeCtx's iterator (combat/shelter.ctx_iter)
int64_t g_hier_root = -1;              // the reflected ImpactHierarchy.rootImpactId
constexpr uint32_t kHierarchyHash = fnv1a("keen::ecs::ImpactHierarchy");
bool g_buffs_ok = false;               // set at on_ready: the attachment can run on this build
bool g_buff_refused = false;           // tick: kiln.abilities refused it (status.buffs 0 from then on)
std::string g_buffs_why = "decided once Kiln's services are ready";  // g_detail_mu: why buffs still land ("" when they don't)
KilnHandle g_buff_attach = 0;          // tick
uint64_t g_buff_idle = 0;              // tick: Pre runs attached with no one sheltered
constexpr uint64_t kBuffIdle = 750;    // about 30 s: a player walking in and out of a calm zone does not attach each time
std::atomic<uintptr_t> g_buff_world{0};  // the server world the attachment reads in (set in Pre, 0 when it closes)
std::atomic<uint64_t> c_buffs{0};

void logf(int32_t level, const char* fmt, ...) {
    char buf[640];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    std::string line = "shelter: ";
    line.append(buf, static_cast<size_t>(n));
    g_api->log(g_owner, level, KilnStr{line.data(), line.size()});
}
#define LOGI(...) logf(KILN_LOG_INFO, __VA_ARGS__)
#define LOGW(...) logf(KILN_LOG_WARN, __VA_ARGS__)

bool on_tick() { return g_api->on_tick_thread && g_api->on_tick_thread(); }
uintptr_t server_world() { return g_api->server_world ? g_api->server_world() : 0; }
KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }

void report_row() {
    if (!g_caps || !g_caps->report) return;
    std::string why;
    {
        std::lock_guard l(g_detail_mu);
        why = g_detail;
    }
    std::string buffs;
    {
        std::lock_guard l(g_detail_mu);
        buffs = g_buffs_why;
    }
    const std::string text = row_text(g_hits, g_aggro.load(), why, buffs, g_off);
    static const char kRow[] = "combat.shelter";
    g_caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, g_hits ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                   g_hits ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

// ---- the reflected layout (kiln.types) ----
// A field of `type` (or of a base class) by name: its offset and its type. false: no such field.
bool field(const KilnType* type, const char* name, int64_t* offset, const KilnType** of = nullptr) {
    for (const KilnType* s = type; s;) {
        KilnTypeInfo info{};
        info.size = sizeof info;
        if (g_types->type_info(s, &info) != KILN_OK) return false;
        for (uint32_t i = 0; i < info.field_count; ++i) {
            KilnTypeField f{};
            if (g_types->type_field(s, i, &f) != KILN_OK) continue;
            if (std::strlen(name) == f.name.len && std::memcmp(f.name.ptr, name, f.name.len) == 0) {
                *offset = static_cast<int64_t>(f.offset);
                if (of) *of = f.type;
                return true;
            }
        }
        s = info.inner;  // a base class
    }
    return false;
}
int64_t size_of(const KilnType* t) {
    KilnTypeInfo info{};
    info.size = sizeof info;
    return t && g_types->type_info(t, &info) == KILN_OK ? static_cast<int64_t>(info.type_size) : -1;
}
// The element type of a StaticArray field (its `inner`).
const KilnType* element(const KilnType* array) {
    KilnTypeInfo info{};
    info.size = sizeof info;
    return array && g_types->type_info(array, &info) == KILN_OK ? info.inner : nullptr;
}

bool read_layout() {
    if (!g_types || !g_types->type_by_name || !g_types->type_info || !g_types->type_field) return false;
    Layout l;
    const KilnType* aggro = g_types->type_by_name(ks("keen::ecs::DynamicAggro"));
    const KilnType* sel = g_types->type_by_name(ks("keen::ecs::SelectedTargets"));
    if (!aggro || !sel) return false;
    l.aggro_size = size_of(aggro);
    l.targets_size = size_of(sel);
    const KilnType *slots = nullptr, *queries = nullptr, *infos = nullptr;
    field(aggro, "targets", &l.slots, &slots);
    field(aggro, "pathQueries", &l.queries, &queries);
    field(aggro, "nextAllowedTargetChangeTime", &l.next_change);
    field(sel, "targets", &l.target0, &infos);
    const KilnType* slot = element(slots);
    const KilnType* query = element(queries);
    const KilnType* info = element(infos);
    l.slot_size = size_of(slot), l.query_size = size_of(query);
    if (slot) field(slot, "entityId", &l.slot_entity);
    if (query) field(query, "nextCheckTime", &l.query_next);
    if (info) {
        field(info, "targetEntityId", &l.target_entity);
        field(info, "changeCounter", &l.target_counter);
        field(info, "flags", &l.target_flags);
    }
    if (!l.sane()) return false;
    L = l;
    LOGI("layout: DynamicAggro 0x%llx (slots +0x%llx x 0x%llx, entityId +0x%llx; path queries +0x%llx x 0x%llx, next check +0x%llx; "
         "next target change +0x%llx), SelectedTargets 0x%llx (targets[0] +0x%llx: entity +0x%llx, counter +0x%llx, flags +0x%llx)",
         (unsigned long long)l.aggro_size, (unsigned long long)l.slots, (unsigned long long)l.slot_size,
         (unsigned long long)l.slot_entity, (unsigned long long)l.queries, (unsigned long long)l.query_size,
         (unsigned long long)l.query_next, (unsigned long long)l.next_change, (unsigned long long)l.targets_size,
         (unsigned long long)l.target0, (unsigned long long)l.target_entity, (unsigned long long)l.target_counter,
         (unsigned long long)l.target_flags);
    return true;
}

// kiln.world's frame ai.target binder: resolved at on_ready, asked again while it is not there (tick)
const KilnWorldAiTargetInternalApi* target_api() {
    if (g_target || !g_api) return g_target;
    const auto* t = static_cast<const KilnWorldAiTargetInternalApi*>(
        g_api->service(ks(KILN_WORLD_AITARGET_INTERNAL_SERVICE), KILN_WORLD_AITARGET_INTERNAL_VERSION));
    g_target = t && t->header.version == KILN_WORLD_AITARGET_INTERNAL_VERSION &&
                       t->header.size >= offsetof(KilnWorldAiTargetInternalApi, forget_release) + sizeof(void*) && t->ready &&
                       t->forget && t->forget_release
                   ? t
                   : nullptr;
    return g_target;
}
// why the binder cannot apply a forget now ("" when it can)
std::string binder_why() {
    const auto* t = target_api();
    if (!t) return "kiln.internal.world.aitarget is not here (kiln-world.dll of another build, or not loaded)";
    char why[256] = {};
    return t->ready(why, sizeof why) == KILN_OK ? std::string() : std::string(why[0] ? why : "not ready");
}

// The aggro state from this file's layout, kiln.npcai's and the binder's: the row and the log follow a change. Tick.
void refresh_aggro() {
    if (!g_layout && g_layout_tries < kLayoutTries) {
        ++g_layout_tries;
        g_layout = read_layout();
    }
    const bool layout_decided = g_layout || g_layout_tries >= kLayoutTries;
    bool failed = false;
    if (g_npcai) {
        KilnNpcAiStatus s{};
        s.size = sizeof s;
        failed = g_npcai->status(&s) != KILN_OK || (s.reserved & 1u);
    }
    const std::string why = aggro_why(g_layout, g_npcai != nullptr, failed, binder_why());
    const int next = !why.empty() ? (layout_decided || !g_npcai || failed ? 0 : -1) : 1;
    const int prev = g_aggro.exchange(next);
    bool changed_why = false;
    {
        std::lock_guard l(g_detail_mu);
        const std::string detail = next < 0 ? std::string("decided once a server world runs") : why;
        changed_why = detail != g_detail;
        g_detail = detail;
    }
    // the row (and the log) follow the state and, while aggro is off, its reason: kiln.world's binder may refuse for
    // another reason later (its writes not ready, then no layout for this build), never a stale one
    if (next == prev && !(next == 0 && changed_why)) return;
    report_row();
    if (next > 0) LOGI("aggro on: enemies do not target a sheltered player (kiln.npcai's shield) and drop one they have");
    else if (next == 0) LOGW("aggro off, hits only: %s", why.c_str());
}

// ---- the scan (tick, Pre: no job runs) ----
// What a forget did when the binder ran it (tick, a later Pre): the counters and the first log lines
void KILN_CALL on_forgot(const KilnAiTargetForgetResult* r, void*) {
    if (!r || (r->status != KILN_WORLD_WRITE_DONE && r->status != KILN_WORLD_WRITE_UNCHANGED)) return;
    if (r->slots && c_slots.fetch_add(r->slots, std::memory_order_relaxed) == 0)
        LOGI("an enemy (%u) had a sheltered player in its aggro: %u slot(s) cleared", r->creature, r->slots);
    if (r->dropped && c_targets.fetch_add(1, std::memory_order_relaxed) == 0)
        LOGI("an enemy (%u) targeted a sheltered player (%u): it lets go", r->creature, r->dropped);
}

// The holds that ended since the last Pre go to the binder as ended claims (any thread queued them; no write)
void hand_over_ended() {
    const std::vector<uint64_t> ended = g_holds.take_ended();
    const auto* t = target_api();
    if (ended.empty() || !t) return;
    for (size_t at = 0; at < ended.size(); at += 4096)
        t->forget_release(g_owner, ended.data() + at, static_cast<uint32_t>(std::min<size_t>(4096, ended.size() - at)));
}

void scan(uintptr_t world) {
    static std::vector<KilnEntity> buf(4096);
    uint32_t n = 0;
    KilnResult rc = g_world->find(kAggroHash, buf.data(), static_cast<uint32_t>(buf.size()), &n);
    if (rc == KILN_ERR_BUFFER_TOO_SMALL) {
        buf.resize(n + 512);
        rc = g_world->find(kAggroHash, buf.data(), static_cast<uint32_t>(buf.size()), &n);
    }
    const auto* target = target_api();
    if (rc != KILN_OK || !target) return;
    const Bits& bits = g_holds.bits();
    // the sheltered players and their claims, once per scan: every enemy that needs it forgets all of them (the binder
    // decides by the bytes of the step it runs in and the claims still live then)
    const std::vector<Holds::Sheltered> sheltered = g_holds.snapshot();
    std::vector<KilnAiTargetClaim> claims;
    std::vector<KilnAiTargetSheltered> entities;
    for (const auto& s : sheltered)
        for (const auto& c : s.claims) claims.push_back(KilnAiTargetClaim{c.hold, c.owner});
    size_t at = 0;
    for (const auto& s : sheltered) {
        entities.push_back(KilnAiTargetSheltered{s.player, static_cast<uint32_t>(s.claims.size()), claims.data() + at});
        at += s.claims.size();
    }
    static const char kSource[] = "Combat.Shelter";
    for (uint32_t k = 0; k < n && k < buf.size(); ++k) {
        const KilnEntity e = buf[k];
        uint64_t size = 0, tsize = 0;
        const auto* ag = static_cast<const uint8_t*>(component(world, kAggroHash, e, &size));
        if (!ag || static_cast<int64_t>(size) < L.aggro_size) continue;
        AggroView v;
        for (uint32_t i = 0; i < kSlots; ++i) read_u32(ag + L.slots + i * L.slot_size + L.slot_entity, &v.slots[i]);
        copy_bytes(&v.next_change, ag + L.next_change, 8);
        const auto* sel = static_cast<const uint8_t*>(component(world, kTargetsHash, e, &tsize));
        if (sel && static_cast<int64_t>(tsize) < L.targets_size) sel = nullptr;
        if (sel) read_u32(sel + L.target0 + L.target_entity, &v.target);
        // the Faction only for an enemy that has a sheltered player: two lookups per creature and scan, three for those
        if (!names_sheltered(v, bits)) continue;
        if (const void* fc = component(world, kFactionHash, e)) v.faction_known = read_u8(fc, &v.faction);
        const AggroPlan p = plan(v, bits);
        if (p.kept) c_kept.fetch_add(1, std::memory_order_relaxed);
        if (!p.any()) continue;
        // the binder clears it in the coming step (as the game resets a slot and drops a target), or says why not
        const KilnResult r = target->forget(g_owner, e, entities.data(), static_cast<uint32_t>(entities.size()),
                                            KilnStr{kSource, sizeof kSource - 1}, &on_forgot, nullptr);
        if (r != KILN_OK && r != KILN_ERR_NOT_FOUND) {
            static bool said = false;
            if (!said) LOGW("kiln.world's ai.target binder took no forget for enemy %u (rc %d): its aggro stays", e, r);
            said = true;
        }
    }
}

// ---- buffs: the Before attachment on applyBuff (the thread that runs impact_simulation, inside the step) ----
// What buff_drops() reads, the way the game and the hit rule read it: the source applyBuff gives applyBuffCore (the game's
// own IterSelf on the call's iterator, NativeCtx+0x30, exactly as the native calls it), its ImpactHierarchy root, and the
// Faction / DynamicAggro lookups the hit hook makes. A fault here is kiln.abilities' thunk guard's: the game's native runs.
struct BuffGame {
    const KilnNativeCall* c;
    uintptr_t world;
    uint32_t source() const {
        auto* ctx = static_cast<uint8_t*>(c->engine[2]);
        if (!ctx || !g_iter_self) return 0;
        void* iter = *reinterpret_cast<void**>(ctx + g_ctx_iter);
        if (!iter) return 0;
        uint32_t e = 0;
        const uint32_t* p = g_iter_self(*reinterpret_cast<void**>(iter), &e);
        return p ? *p : 0;
    }
    uint32_t root(uint32_t e) const {
        uint64_t size = 0;
        const auto* h = static_cast<const uint8_t*>(component(world, kHierarchyHash, e, &size));
        uint32_t r = 0;
        if (!h || g_hier_root < 0 || size < static_cast<uint64_t>(g_hier_root) + 4 || !read_u32(h + g_hier_root, &r)) return 0;
        return r;
    }
    bool faction(uint32_t e, uint8_t* f) const {
        const void* fc = component(world, kFactionHash, e);
        return fc && read_u8(fc, f);
    }
    bool brain(uint32_t e) const { return component(world, kAggroHash, e) != nullptr; }
};

void KILN_CALL on_apply_buff(KilnNativeCall* c, void*) {
    const Bits& b = g_holds.bits();
    if (!c || !b.count() || c->original_called) return;  // nobody sheltered, or the game's native already ran (a mod's wrap)
    const uintptr_t w = g_buff_world.load(std::memory_order_acquire);
    if (!w) return;
    const BuffCall call{c->args, c->argc, static_cast<const uint8_t*>(c->layout), c->layout_count, c->data, c->data_size};
    BuffGame g{c, w};
    BuffSeen seen;
    if (!buff_drops(call, b, g, &seen)) return;
    c->out_error = 0;  // the native's own answer when applyBuffCore applies nothing: error 0, value 0
    c->out_value = 0;
    if (c_buffs.fetch_add(1, std::memory_order_relaxed) == 0)
        LOGI("a buff of %u (faction %u%s; applied by %u, program 0x%08x site 0x%08x) on sheltered player %u was not applied",
             seen.judged, seen.facts.faction, seen.facts.brain ? ", an enemy's brain" : "", seen.source, c->program_id, c->site,
             seen.target);
}

void set_buffs_why(const std::string& why) {
    {
        std::lock_guard l(g_detail_mu);
        g_buffs_why = why;
    }
    report_row();
}

// Tick, outside a native call: attached while anyone is sheltered in a server world, let go kBuffIdle Pre runs after the
// last hold ended (or at once when the world closes). A call from inside a native call is refused (WRONG_THREAD) and the
// next Pre tries again.
void sync_buffs(bool closing = false) {
    if (!g_buffs_ok || g_buff_refused || !g_ab) return;
    const bool want = !closing && g_holds.bits().count() != 0 && g_buff_world.load() != 0;
    if (want) {
        g_buff_idle = 0;
        if (g_buff_attach) return;
        uint32_t refusal = 0;
        KilnHandle h = 0;
        // Before, priority 1000: the shelter answers before a mod's Before or Natives.Wrap of a lower priority (0 by
        // default); one that calls CallOriginal anyway (Decided not checked) still runs the game's native
        const KilnResult rc = g_ab->native_attach(g_owner, KILN_NATIVE_APPLY_BUFF, nullptr, KILN_NATIVE_BEFORE, 1000,
                                                  &on_apply_buff, nullptr, &h, &refusal);
        if (rc == KILN_OK) {
            g_buff_attach = h;
            static bool said = false;
            if (!said) LOGI("buffs: attached to applyBuff: an enemy's buff on a sheltered player is not applied");
            said = true;
        } else if (rc != KILN_ERR_WRONG_THREAD) {
            g_buff_refused = true;
            char why[160];
            std::snprintf(why, sizeof why, "kiln.abilities refused the applyBuff attachment (rc %d, refusal %u)", rc, refusal);
            LOGW("buffs off: %s; enemies' buffs still land on sheltered players", why);
            set_buffs_why(why);
        }
        return;
    }
    if (!g_buff_attach || (!closing && ++g_buff_idle < kBuffIdle)) return;
    const KilnResult rc = g_ab->native_detach(g_buff_attach);
    if (rc == KILN_OK || rc == KILN_ERR_NOT_FOUND) g_buff_attach = 0, g_buff_idle = 0;  // else kept: the next Pre tries again
}

// Holds on players no longer in the world end (kiln.players' LEFT is the usual path; this is the backstop).
void end_gone() {
    if (!g_world || !g_world->exists) return;
    uint32_t players[kMaxPlayer + 1];
    const uint32_t n = std::min<uint32_t>(g_holds.bits().list(players, kMaxPlayer + 1), kMaxPlayer + 1);
    for (uint32_t i = 0; i < n; ++i)
        if (!g_world->exists(players[i])) {
            const uint32_t ended = g_holds.release_player(players[i]);
            c_ended.fetch_add(ended);
            LOGI("player %u is gone from the server world: %u shelter hold(s) end", players[i], ended);
        }
}

void KILN_CALL on_player(const KilnPlayerEvent* ev, void*) {
    if (!ev || ev->kind != KILN_PLAYER_LEFT) return;
    const uint32_t ended = g_holds.release_player(ev->player.entity);
    if (!ended) return;
    c_ended.fetch_add(ended);
    LOGI("player %u left: %u shelter hold(s) end", ev->player.entity, ended);
}

// ---- the table ----
KilnResult KILN_CALL t_hold(KilnOwner owner, KilnEntity player, uint64_t* hold) {
    if (!hold || !player_id(player)) return KILN_ERR_INVALID_ARGUMENT;
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206: early; the final check is add's, under its lock
    if (!g_hits) return KILN_ERR_UNAVAILABLE;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    const uintptr_t w = server_world();
    if (!w || !(g_world && g_world->exists ? g_world->exists(player) : component(w, kFactionHash, player) != nullptr))
        return KILN_ERR_NOT_FOUND;
    switch (g_holds.add(owner, player, hold)) {
        case Holds::Add::Ok:
            if (!g_buff_world.load()) g_buff_world.store(w, std::memory_order_release);
            sync_buffs();  // attached now, before the next step (inside a native call: at the next Pre)
            return KILN_OK;
        case Holds::Add::Full: return KILN_ERR_BUFFER_TOO_SMALL;
        case Holds::Add::Retired: return KILN_ERR_REVOKED;  // bugs-1206: revoked while this hold was on its way
        default: return KILN_ERR_INVALID_ARGUMENT;
    }
}
KilnResult KILN_CALL t_release(uint64_t hold) {
    g_holds.release(hold);
    return KILN_OK;
}
uint32_t KILN_CALL t_release_owner(KilnOwner owner) {
    const uint32_t n = g_holds.release_owner(owner);
    c_ended.fetch_add(n);
    return n;
}
uint32_t KILN_CALL t_sheltered(KilnEntity e) { return g_holds.bits().test(e) ? 1u : 0u; }
uint32_t KILN_CALL t_list(KilnEntity* out, uint32_t capacity) { return g_holds.bits().list(out, out ? capacity : 0); }
KilnResult KILN_CALL t_status(KilnShelterStatus* out) {
    if (!out || out->size < sizeof(KilnShelterStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    *out = KilnShelterStatus{};
    out->size = size;
    out->hits = g_hits ? 1u : 0u;
    out->aggro = g_aggro.load() > 0 ? 1u : 0u;
    out->players = g_holds.bits().count();
    out->holds = static_cast<uint32_t>(g_holds.holds());
    out->dropped_hits = c_hits.load(), out->cleared_slots = c_slots.load(), out->dropped_targets = c_targets.load();
    out->kept_targets = c_kept.load(), out->ended = c_ended.load(), out->dropped_buffs = c_buffs.load();
    std::string detail;
    if (!g_hits) detail = row_text(false, 0, "", "", g_off);
    else {
        std::lock_guard l(g_detail_mu);
        out->buffs = g_buffs_why.empty() ? 1u : 0u;
        if (g_aggro.load() <= 0) detail = g_detail;
        if (!g_buffs_why.empty()) detail += (detail.empty() ? "buffs: " : "; buffs: ") + g_buffs_why;
    }
    std::snprintf(out->detail, sizeof out->detail, "%s", detail.c_str());
    return KILN_OK;
}
// bugs-1206 (services/owner_retire.h): a revoked owner's holds end as on release_owner, and its later hold answers
// KILN_ERR_REVOKED, in one hold of the holds' lock (any thread, never waits): a hold racing the revoke is refused or ended.
void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    c_ended.fetch_add(g_holds.retire_owner(owner));
}
const KilnCombatShelterApi kTable = {{sizeof(KilnCombatShelterApi), KILN_COMBAT_SHELTER_VERSION},
                                     &t_hold, &t_release, &t_release_owner, &t_sheltered, &t_list, &t_status};

}  // namespace

namespace kc::shelter {

void boot(const KilnApi* api, KilnOwner owner, bool hits) {
    g_api = api;
    g_owner = owner;
    g_hits = hits;
    g_caps = static_cast<const KilnCapsApi*>(api->service(ks(KILN_CAPS_SERVICE), 1));
    report_row();
    if (!kiln::retire::attach(api, owner, &owner_retiring)) LOGW("kiln.hooks has no owner cleanup: a revoked owner's holds stay");
    api->register_service(owner, ks(KILN_COMBAT_SHELTER_SERVICE), &kTable);
}

void on_ready() {
    g_world = static_cast<const KilnWorldApi*>(g_api->service(ks(KILN_WORLD_SERVICE), 1));
    if (g_world && (g_world->header.size < sizeof(KilnWorldApi) || !g_world->find || !g_world->exists)) g_world = nullptr;
    if (!target_api()) LOGW("kiln.internal.world.aitarget is not here: no enemy's aggro is cleared (hits and buffs still are)");
    g_types = static_cast<const KilnTypesApi*>(g_api->service(ks(KILN_TYPES_SERVICE), 1));
    if (g_types && g_types->header.size < offsetof(KilnTypesApi, type_field) + sizeof(void*)) g_types = nullptr;
    // the factions every rule compares (combat.cpp read them from kiln.types before this, since 0.2.0-dev.32.16): without
    // one, no rule could tell an enemy from the players' side, so the shelter takes no hold (the row says which)
    if (g_hits && !factions_known()) {
        g_hits = false;
        g_off = factions_missing(game_factions());
        LOGW("off: %s: no shelter hold is taken", g_off.c_str());
        report_row();
    }
    // buffs: the sigdb feature with the layout the attachment reads by, kiln.abilities' attachments, and the reflected
    // ImpactHierarchy root
    {
        const bool feature = g_api->feature(ks("combat.shelter.buffs"));
        int64_t target_arg = -1, var_offset = -1, ctx_data = -1, ctx_iter = -1, applied = -1;
        uintptr_t iter_self = 0;
        const bool layout = feature && g_api->constant(ks("combat/shelter.target_arg"), &target_arg) == KILN_OK &&
                            g_api->constant(ks("combat/shelter.var_offset"), &var_offset) == KILN_OK &&
                            g_api->constant(ks("combat/shelter.ctx_data"), &ctx_data) == KILN_OK &&
                            g_api->constant(ks("combat/shelter.ctx_iter"), &ctx_iter) == KILN_OK &&
                            g_api->constant(ks("combat/shelter.applied"), &applied) == KILN_OK &&
                            g_api->symbol(ks("combat/shelter.IterSelf"), &iter_self) == KILN_OK && iter_self &&
                            target_arg == 4 * kBuffArgTarget && var_offset == kVarOffset && ctx_data == 0x10 &&
                            ctx_iter > 0 && ctx_iter < 0x100 && applied == 1;
        g_ab = static_cast<const KilnAbilitiesApi*>(g_api->service(ks(KILN_ABILITIES_SERVICE), 1));
        if (g_ab && (g_ab->header.size < offsetof(KilnAbilitiesApi, native_attach_state) + sizeof(void*) || !g_ab->native_attach ||
                     !g_ab->native_detach))
            g_ab = nullptr;
        // kiln.abilities decides its natives hook at its load: without it every native_attach answers UNAVAILABLE, so the
        // row says buffs: false from here on, not only after the first hold's refused attachment
        bool natives = false;
        if (g_ab && g_ab->native_counters) {
            KilnNativeCounters nc{};
            nc.size = sizeof nc;
            natives = g_ab->native_counters(&nc) == KILN_OK && (nc.flags & KILN_NATIVE_COUNTERS_NATIVES) != 0;
        }
        int64_t root = -1;
        const KilnType* hier = g_types && g_types->type_by_name ? g_types->type_by_name(ks("keen::ecs::ImpactHierarchy")) : nullptr;
        const bool types = hier && field(hier, "rootImpactId", &root) && root >= 0 && root + 4 <= size_of(hier);
        const std::string why = buffs_why(feature, layout, g_ab != nullptr && natives, types);
        if (why.empty()) {
            g_iter_self = reinterpret_cast<IterSelfFn>(iter_self);
            g_ctx_iter = ctx_iter;
            g_hier_root = root;
            g_buffs_ok = true;
            set_buffs_why("");
            LOGI("buffs: ready (applyBuff's target args[1], source IterSelf %p of NativeCtx+0x%llx, ImpactHierarchy.rootImpactId "
                 "+0x%llx): attached while anyone is sheltered", reinterpret_cast<void*>(iter_self),
                 static_cast<unsigned long long>(ctx_iter), static_cast<unsigned long long>(root));
        } else {
            LOGW("buffs off: %s; enemies' buffs (poison, fire, acid, frost) still land on sheltered players", why.c_str());
            set_buffs_why(why);
        }
    }
    g_npcai = static_cast<const KilnNpcAiApi*>(g_api->service(ks(KILN_NPCAI_SERVICE), KILN_NPCAI_VERSION));
    if (g_npcai && (g_npcai->header.size < sizeof(KilnNpcAiApi) || !g_npcai->status)) g_npcai = nullptr;
    const auto* players = static_cast<const KilnPlayersApi*>(g_api->service(ks(KILN_PLAYERS_SERVICE), 1));
    KilnHandle h = 0;
    if (!players || players->subscribe(g_owner, &on_player, nullptr, &h) != KILN_OK)
        LOGW("kiln.players is not here: a player's shelter holds end when the scan finds them gone, not at their leave");
    if (!g_world) {
        // without kiln.world no scan runs: no aggro clear, no backstop for a player who left
        {
            std::lock_guard l(g_detail_mu);
            g_detail = "kiln.world is not here";
            g_aggro.store(0);
        }
        report_row();
    }
}

bool any() { return g_holds.bits().count() != 0; }

bool drops_hit(uintptr_t world, const uint8_t* hit, int32_t change) {
    const Bits& b = g_holds.bits();
    if (!b.count() || change > 0) return false;
    uint32_t t = 0, rt = 0, rs = 0, s = 0;
    if (!read_u32(hit + H.target, &t)) return false;  // the captured entity fields (HitFields; combat.hits needs them)
    read_u32(hit + H.root_target, &rt);
    read_u32(hit + H.root_source, &rs);
    read_u32(hit + H.source, &s);
    HitFacts f;
    f.target = rt ? rt : t, f.part = t, f.attacker = rs, f.source = s, f.change = change;
    if (!needs_faction(f, b)) return false;
    if (const void* fc = component(world, kFactionHash, who(f))) f.faction_known = read_u8(fc, &f.faction);
    // a trap's or the environment's faction: a creature only with an enemy's brain (a trap, a fog barrel: the hit lands)
    if (needs_brain(f, b)) f.brain = component(world, kAggroHash, who(f)) != nullptr;
    if (!drops(f, b)) return false;
    if (c_hits.fetch_add(1, std::memory_order_relaxed) == 0)
        LOGI("a hit of %u (faction %u%s) on sheltered player %u did not land", who(f), f.faction, f.brain ? ", an enemy's brain" : "",
             on_sheltered(f, b));
    return true;
}

void pre(uintptr_t world) {
    if (!world) return;
    g_buff_world.store(world, std::memory_order_release);
    sync_buffs();  // every Pre: attached while anyone is sheltered, let go when no one has been for a while
    if (!g_world) return;
    hand_over_ended();  // every Pre, before a scan takes its snapshot: the binder knows every claim that ended
    const uint64_t n = g_pres++;
    if (n % kScanEvery != 0) return;
    refresh_aggro();
    if (!g_holds.bits().count()) return;
    end_gone();
    if (g_aggro.load() > 0 && g_holds.bits().count()) scan(world);
}

void world_reset() {
    const uint32_t n = g_holds.clear();
    g_holds.take_ended();  // the binder drops the old world's claims with the world (no hand-over into the next one)
    c_ended.fetch_add(n);
    g_pres = 0;
    g_buff_world.store(0, std::memory_order_release);
    sync_buffs(true);  // the world's thread, its jobs drained: no applyBuff call is in flight
    if (n) LOGI("server world closed: %u shelter hold(s) end", n);
}

}  // namespace kc::shelter
