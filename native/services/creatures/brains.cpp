// SPDX-License-Identifier: MIT
// gate: binder creatureState (villager brains, from 31.33: owners' layers of a villager's enemy-brain switch, written in kiln.world's stage on enemy01 like layers.cpp's owner layers)
// kiln.creatures: villager brains (since 0.2.0-dev.31.33; Kiln.Creatures' VillagerCombat; contract in kiln_creatures.h,
// "villager brains"; evidence docs/re/villager-combat.md §1.2, §4.3).
//
// A villager with a combat body (kiln.content's villagerCombat blocks) carries two brains: the game's villager worker
// (npc_active_behavior) and the enemy brain of his body (enemy01). Both write Actor, ActorInput, the path walker and the
// locomotion, so one may act on a step. His worker is kiln.routines' to skip (a hold with KILN_ROUTINES_HOLD_SKIP_WORKER);
// his enemy brain is gated here, off unless an owner turned it on:
//  - a Before stage on the game's enemy01 program in the server world (kiln.world's program wraps). In a slice of an
//    archetype with DynamicActiveNpcState (villagers) it writes DynamicEnemy01BehaviorState.enabled of each entity to his
//    brain's value before enemy01's update reads it (the per-entity function skips the rest at 0: npc-internals.md 3.5),
//    marking the write. So a villager who appears (created, loaded) has his brain off from his first enemy01 update.
//    Slices of other archetypes are left alone; a slice whose archetype kiln.world cannot tell gates the villagers Kiln
//    found by the scan below.
//  - until the stage is active (the first world: kiln.world knows the world's programs from its first Pre on, so the
//    stage is asked for in that Pre and applied in a later one), every Pre writes the switch of every villager with a
//    body the scan found (kiln.world's index of DynamicActiveNpcState, at each Pre while the stage is waiting or pending,
//    every 25 steps once kiln.world refused it, every 250 once it runs).
// A brain is on while any owner wants it on and no AI switch layer (ai_switch off, rules.cpp) holds the creature off. An
// owner's "on" counts from the next Pre: an order comes from managed code, after every native Pre of its step, so
// kiln.routines has published that step's holds and the worker skip asked with the order starts at the next Pre too (both
// brains would move him for the rest of the step otherwise). An "off" is written at once (a step with neither is safe).
// Nothing runs in a start without villager combat bodies (kiln.content's row villagers.combat.body).
// A stage that cannot reach the switch fails closed (Pre writes again): since 0.2.0-dev.32.3 (LL #52) at once when kiln.world
// says enemy01 has no slot view (game_wrap_info's detail of an ACTIVE stage), with kiln.world's reason, else at the first
// villager slice that misses.
// kiln.log (since 0.2.0-dev.32.3, LL #52): "villagers.combat: brain gate <state> (<world side>): <why>" whenever the state
// or its reason changes, and "brain gate not armed" once when a world starts without bodies.
//
// Threads: villager_brain and brains_pre on the tick thread (no slice runs: the published list can be swapped); the stage
// on the slice's thread, reading the list through one atomic load. Lists a slice may still hold are freed two
// publications later (a slice of the step before a Pre has returned by the next Pre's end).
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "internal.h"
#include "../owner_retire.h"
#include "services/kiln_caps.h"
#include "services/kiln_world.h"

namespace kcr {

namespace {

constexpr char kBodyRow[] = "villagers.combat.body";  // kiln.content's: this start made villager combat bodies
constexpr char kProgram[] = "enemy01";
constexpr char kBrain[] = "DynamicEnemy01BehaviorState";
constexpr uint64_t kScanStepsFailed = 25, kScanStepsActive = 250;  // waiting or pending: every Pre
constexpr int32_t kPriority = 1000000;  // first among the Befores: the switch is set before any other stage reads it
constexpr char kNoView[] = "no slot view";  // kiln.world's ACTIVE-stage detail when the program has none (since 0.2.0-dev.32.3)

const KilnWorldApi* W = nullptr;
const KilnCapsApi* g_caps = nullptr;
uint32_t h_npc = 0;  // DynamicActiveNpcState

struct List {
    std::vector<KilnEntity> on;      // sorted: brain on
    std::vector<KilnEntity> bodies;  // sorted: the villagers with a body the scan found
};
std::atomic<const List*> g_live{nullptr};
const List* g_retired[2] = {nullptr, nullptr};

struct Want {
    std::vector<KilnOwner> owners;
    uint64_t since = 0;  // the step of the latest "on": it counts once a later Pre ran (g_step > since)
};
std::unordered_map<KilnEntity, Want> g_on;  // tick
std::vector<KilnEntity> g_bodies;           // tick, sorted
bool g_dirty = true;

uint32_t g_state = KILN_VILLAGER_BRAINS_OFF;
int g_armed = -1;  // this world: -1 not decided yet, 0 no bodies, 1 bodies
uint64_t g_last_scan = 0;
bool g_scanned = false;
KilnHandle g_wrap = 0;
int32_t g_list = -1, g_slot = -1;  // DynamicEnemy01BehaviorState in enemy01's descriptor
std::string g_detail = "no villager combat bodies in this start";
std::mutex g_detail_mu;  // status() reads the detail on any thread

std::atomic<uint64_t> s_slices{0}, s_villager_slices{0}, s_unknown{0}, s_stage_writes{0}, s_pre_writes{0};
std::atomic<uint64_t> s_slot_misses{0};  // villagers the stage could not reach (no slot in kiln.world's view)
std::atomic<uint32_t> s_villagers{0}, s_on{0}, s_state{KILN_VILLAGER_BRAINS_OFF};

void detail(std::string text) {
    std::lock_guard lock(g_detail_mu);
    g_detail = std::move(text);
}

const char* state_name(uint32_t st) {
    switch (st) {
        case KILN_VILLAGER_BRAINS_OFF: return "off";
        case KILN_VILLAGER_BRAINS_WAITING: return "waiting";
        case KILN_VILLAGER_BRAINS_PENDING: return "pending";
        case KILN_VILLAGER_BRAINS_ACTIVE: return "active";
        case KILN_VILLAGER_BRAINS_FAILED: return "failed";
        default: return "unknown";
    }
}

// The world side the gate runs on: always the server world, of a dedicated server or of a client hosting it.
const char* side_name() {
    const bool has_side = g_api && g_api->size >= offsetof(KilnApi, side) + sizeof(g_api->side) && g_api->side;
    return !has_side ? "server world" : g_api->side() == KILN_SIDE_CLIENT ? "server world of a self-hosted client" : "server world of a dedicated server";
}

// Since 0.2.0-dev.32.3 (LL #52): kiln.log says why the gate is as it is, one line whenever its state or its reason changes
// (tick: the only writer of g_state and g_detail), never at a Pre that changes neither. Greppable "villagers.combat:".
void tell(uint32_t st, const char* what, const std::string& text) {
    if (st == KILN_VILLAGER_BRAINS_FAILED) KC_W("villagers.combat: brain gate %s (%s): %s", what, side_name(), text.c_str());
    else KC_I("villagers.combat: brain gate %s (%s): %s", what, side_name(), text.c_str());
}

void set_state(uint32_t st, std::string text) {
    if (st != g_state || text != g_detail) tell(st, state_name(st), text);
    g_state = st;
    s_state.store(st, std::memory_order_relaxed);
    detail(std::move(text));
}

bool has(const std::vector<KilnEntity>& v, KilnEntity e) { return std::binary_search(v.begin(), v.end(), e); }

// He has a combat body: a villager (DynamicActiveNpcState) with the enemy brain's per-entity state.
bool is_body(KilnEntity e) { return h_npc && component(e, h_npc) && component(e, H::Dyn); }

bool wanted(const Want& w) { return !w.owners.empty() && w.since < g_step; }

bool brain_on(KilnEntity e) {
    auto it = g_on.find(e);
    return it != g_on.end() && wanted(it->second) && !rules_ai_off(e);
}

// The switch now, written when it differs (tick: no slice runs). True when it wrote.
bool write_switch(KilnEntity e, bool on) {
    const int64_t off = rules_ai_switch_offset();
    if (off < 0) return false;
    uint32_t n = 0;
    auto* d = static_cast<uint8_t*>(component(e, H::Dyn, &n));
    if (!d || static_cast<uint64_t>(off) >= n) return false;
    uint8_t v = 0;
    const uint8_t want = on ? 1 : 0;
    if (!seh_read(d + off, &v, 1) || v == want) return false;
    return seh_write(d + off, &want, 1);
}

// Tick, no slice running: the stage's list from g_on and g_bodies (swapped only when it changed).
void publish() {
    auto next = std::make_unique<List>();
    for (const auto& [e, w] : g_on)
        if (wanted(w) && !rules_ai_off(e)) next->on.push_back(e);
    std::sort(next->on.begin(), next->on.end());
    next->bodies = g_bodies;
    const List* cur = g_live.load(std::memory_order_acquire);
    s_on.store(static_cast<uint32_t>(next->on.size()), std::memory_order_relaxed);
    if (cur && cur->on == next->on && cur->bodies == next->bodies) return;
    const List* old = g_live.exchange(next.release(), std::memory_order_acq_rel);
    delete g_retired[1];
    g_retired[1] = g_retired[0];
    g_retired[0] = old;
}

void forget_all() {
    g_on.clear();
    g_bodies.clear();
    g_scanned = false;
    g_last_scan = 0;
    s_villagers.store(0, std::memory_order_relaxed);
    publish();
}

// ---- the stage (the slice's thread) ----

struct SliceCtx {
    KilnGameSlice* slice;
    const List* list;
    bool villagers;  // the slice's archetype has DynamicActiveNpcState
    int64_t off;
};

uint32_t KILN_CALL each(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto& c = *static_cast<SliceCtx*>(user);
    if (!c.villagers && !(c.list && has(c.list->bodies, e))) return 0;
    const uint8_t want = c.list && has(c.list->on, e) ? 1 : 0;
    uint32_t n = 0;
    uint8_t writable = 0;
    auto* d = static_cast<uint8_t*>(W->game_slice_slot(c.slice, iter, g_list, g_slot, &n, &writable));
    if (!d || !writable || (n && static_cast<uint64_t>(c.off) >= n)) {
        s_slot_misses.fetch_add(1, std::memory_order_relaxed);  // Pre takes it as a failed stage
        return 1;
    }
    if (d[c.off] == want) return 0;
    W->game_slice_mark(c.slice, iter, g_list, g_slot);
    d[c.off] = want;
    s_stage_writes.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

void KILN_CALL stage(KilnGameSlice* slice, void*) {
    if (!slice || slice->world_kind != KILN_WORLD_SERVER || !slice->count) return;
    s_slices.fetch_add(1, std::memory_order_relaxed);
    SliceCtx c{slice, g_live.load(std::memory_order_acquire), false, rules_ai_switch_offset()};
    if (c.off < 0) return;
    uintptr_t layout = 0;
    if (W->game_slice_archetype(slice, &layout) == KILN_OK) {
        c.villagers = W->game_archetype_has(KILN_WORLD_SERVER, layout, h_npc) == 1;
        if (!c.villagers) return;  // enemies: never touched
        s_villager_slices.fetch_add(1, std::memory_order_relaxed);
    } else {
        s_unknown.fetch_add(1, std::memory_order_relaxed);
        if (!c.list || c.list->bodies.empty()) return;
    }
    W->game_slice_iterate(slice, &each, &c);
}

// ---- tick ----

bool wraps_api() {
    return W && W->header.size >= offsetof(KilnWorldApi, game_slice_archetype) + sizeof(void*) && W->game_program_find &&
           W->game_program_list && W->game_program_wrap && W->game_wrap_info && W->game_slice_iterate && W->game_slice_slot &&
           W->game_slice_mark && W->game_slice_archetype && W->game_archetype_has;
}

bool find_slot(int32_t index) {
    for (int32_t l : {int32_t(KILN_GAME_LIST_WRITE), int32_t(KILN_GAME_LIST_WRITE_OPT)}) {
        KilnStr names[64]{};
        const int32_t n = W->game_program_list(KILN_WORLD_SERVER, index, l, names, 64);
        for (int32_t i = 0; i < n && i < 64; ++i)
            if (sv(names[i]) == kBrain || sv(names[i]) == "keen::ecs::DynamicEnemy01BehaviorState") {
                g_list = l;
                g_slot = i;
                return true;
            }
    }
    return false;
}

void ask_for_stage() {
    if (!wraps_api()) {
        set_state(KILN_VILLAGER_BRAINS_FAILED, "kiln.world has no program wraps here (an older kiln.world): Pre writes only");
        return;
    }
    const int32_t index = W->game_program_find(KILN_WORLD_SERVER, kstr(kProgram));
    if (index < 0) {
        set_state(KILN_VILLAGER_BRAINS_WAITING, "waiting for the server world's program directory: Pre writes meanwhile");
        return;
    }
    if (!find_slot(index)) {
        set_state(KILN_VILLAGER_BRAINS_FAILED, "enemy01 does not write DynamicEnemy01BehaviorState on this build: Pre writes only");
        return;
    }
    const KilnResult rc = W->game_program_wrap(g_owner, KILN_WORLD_SERVER, index, KILN_WRAP_BEFORE, kPriority, &stage, nullptr, &g_wrap);
    if (rc != KILN_OK || !g_wrap) {
        g_wrap = 0;
        set_state(KILN_VILLAGER_BRAINS_FAILED, "kiln.world refused the Before stage on enemy01 (" + std::to_string(rc) + "): Pre writes only");
        return;
    }
    set_state(KILN_VILLAGER_BRAINS_PENDING, "the Before stage on enemy01 is asked for (applied in a coming Pre): Pre writes meanwhile");
}

void follow_stage() {
    if (!g_wrap) return;
    KilnGameWrapInfo info{};
    info.size = sizeof info;
    const bool known = W->game_wrap_info(g_wrap, &info) == KILN_OK;
    info.detail[sizeof info.detail - 1] = 0;
    // Since 0.2.0-dev.32.3 (LL #52): an ACTIVE stage's detail is kiln.world's word on why enemy01 has no slot view; then the
    // stage can reach no villager's switch, and the gate says so at once, in kiln.world's words, before a villager slice misses
    const bool no_view = known && info.state == KILN_WRAP_ACTIVE && info.disabled == KILN_WRAP_OK &&
                         std::strncmp(info.detail, kNoView, sizeof kNoView - 1) == 0;
    if (no_view || s_slot_misses.load(std::memory_order_relaxed)) {
        // the stage cannot reach a villager's switch: fail closed (Pre writes again, villagers.combat goes off)
        set_state(KILN_VILLAGER_BRAINS_FAILED,
                  no_view ? std::string("enemy01's Before stage: ") + info.detail + ": Pre writes only"
                          : "the Before stage on enemy01 cannot reach DynamicEnemy01BehaviorState (kiln.world's view of the program "
                            "differs): Pre writes only");
        return;
    }
    if (!known) return;
    if (info.state == KILN_WRAP_ACTIVE && info.disabled == KILN_WRAP_OK) {
        set_state(KILN_VILLAGER_BRAINS_ACTIVE, "the Before stage on enemy01 gates every villager's enemy brain");
    } else if (info.state == KILN_WRAP_PENDING) {
        set_state(KILN_VILLAGER_BRAINS_PENDING, "the Before stage on enemy01 waits for the world's next Pre: Pre writes meanwhile");
    } else {
        info.detail[sizeof info.detail - 1] = 0;
        set_state(KILN_VILLAGER_BRAINS_FAILED, std::string("kiln.world stopped the Before stage on enemy01 (") + info.detail + "): Pre writes only");
        g_wrap = 0;
    }
}

// Empty when kiln.content made villager combat bodies in this start, else why not (its row, in words).
std::string no_bodies_why() {
    if (!g_caps || !g_caps->find) return "kiln.caps is not here to read kiln.content's row villagers.combat.body";
    KilnCapRow row{};
    row.size = sizeof row;
    if (g_caps->find(kstr(kBodyRow), &row) != KILN_OK) return "kiln.content's row villagers.combat.body is not reported";
    if (row.state == KILN_CAP_AVAILABLE) return std::string();
    std::string why = "kiln.content's row villagers.combat.body is off";
    if (row.text.ptr && row.text.len) why += ": " + std::string(row.text.ptr, row.text.len);
    return why;
}

void scan() {
    g_last_scan = g_step;
    g_scanned = true;
    std::vector<KilnEntity> found;
    if (W && W->find && h_npc) {
        uint32_t count = 0;
        std::vector<KilnEntity> all(256);
        KilnResult rc = W->find(h_npc, all.data(), static_cast<uint32_t>(all.size()), &count);
        if (rc == KILN_ERR_BUFFER_TOO_SMALL && count > all.size()) {
            all.resize(count + 64);
            rc = W->find(h_npc, all.data(), static_cast<uint32_t>(all.size()), &count);
        }
        if (rc == KILN_OK)
            for (uint32_t i = 0; i < count && i < all.size(); ++i)
                if (component(all[i], H::Dyn)) found.push_back(all[i]);
    }
    std::sort(found.begin(), found.end());
    if (found != g_bodies) g_dirty = true;
    g_bodies = std::move(found);
    s_villagers.store(static_cast<uint32_t>(g_bodies.size()), std::memory_order_relaxed);
    // owners of brains whose villager is gone
    for (auto it = g_on.begin(); it != g_on.end();) {
        if (!entity_exists(it->first)) {
            it = g_on.erase(it);
            g_dirty = true;
        } else {
            ++it;
        }
    }
}

}  // namespace

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) { brains_world_event(ev); }

void brains_init(const KilnApi* api) {
    W = static_cast<const KilnWorldApi*>(api->service(kstr(KILN_WORLD_SERVICE), 1));
    g_caps = static_cast<const KilnCapsApi*>(api->service(kstr(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    if (W && W->component_hash) h_npc = W->component_hash(kstr("DynamicActiveNpcState"));
    KilnHandle h = 0;
    if (api->size >= offsetof(KilnApi, subscribe_world) + sizeof(api->subscribe_world) && api->subscribe_world)
        api->subscribe_world(g_owner, &on_world, nullptr, &h);
}

void brains_pre() {
    if (!world()) return;
    if (g_armed < 0) {
        const std::string no_bodies = no_bodies_why();
        g_armed = no_bodies.empty() ? 1 : 0;
        if (!g_armed) {
            // not armed in this world (the state is left as it is): said once while the reason stays
            std::string text = "no villager combat bodies in this start (" + no_bodies + ")";
            if (text != g_detail) {
                tell(KILN_VILLAGER_BRAINS_OFF, "not armed", text);  // Info: a start without bodies is no fault
                detail(std::move(text));
            }
        } else if (rules_ai_switch_offset() < 0) {
            g_armed = 0;
            set_state(KILN_VILLAGER_BRAINS_OFF, "the AI switch's field (DynamicEnemy01BehaviorState.enabled) is not known: no gate");
        } else if (g_armed && !h_npc) {
            g_armed = 0;
            set_state(KILN_VILLAGER_BRAINS_OFF, "kiln.world does not name DynamicActiveNpcState: no gate");
        } else if (g_armed && g_state == KILN_VILLAGER_BRAINS_OFF) {
            set_state(KILN_VILLAGER_BRAINS_WAITING, "villager combat bodies in this start: every villager's enemy brain is off until an order");
        }
    }
    if (g_armed != 1) return;
    // the stage once (kiln.world keeps it for the next server world of this process); a refusal is final
    if (!g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) ask_for_stage();
    if (g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) follow_stage();
    const bool active = g_state == KILN_VILLAGER_BRAINS_ACTIVE;
    // Pre looks for villagers at each Pre while the stage waits or is pending (a world's first steps: Pre writes alone, and
    // a villager loaded or made then must not start a step with his brain on), every 25 steps once kiln.world refused the
    // stage (a villager made later may run his brain for those steps: villagers.combat is off then), every 250 once it runs
    const uint64_t every = active ? kScanStepsActive : g_state == KILN_VILLAGER_BRAINS_FAILED ? kScanStepsFailed : 1;
    if (!g_scanned || g_step - g_last_scan >= every) scan();
    // the stage writes the switch before every enemy01 update; until it runs, Pre does (no slice runs now)
    if (!active)
        for (KilnEntity e : g_bodies)
            if (write_switch(e, brain_on(e))) s_pre_writes.fetch_add(1, std::memory_order_relaxed);
    publish();  // swapped only when it changed (an owner, a body, an AI switch layer)
    g_dirty = false;
}

bool brains_switch_for(KilnEntity e) { return g_armed != 1 || !is_body(e) || brain_on(e); }

void brains_release_owner(KilnOwner owner) {
    bool any = false;
    for (auto it = g_on.begin(); it != g_on.end();) {
        auto& o = it->second.owners;
        const size_t before = o.size();
        std::erase(o, owner);
        any |= o.size() != before;
        if (o.empty()) {
            if (before) write_switch(it->first, false);
            it = g_on.erase(it);
        } else {
            ++it;
        }
    }
    if (any && on_tick()) publish();
}

void brains_world_event(const KilnWorldEvent* ev) {
    if (!ev || ev->kind != KILN_WORLD_SERVER) return;
    if (ev->event == KILN_WORLD_STOPPING) {
        forget_all();
        g_armed = -1;
        if (g_state != KILN_VILLAGER_BRAINS_OFF && g_state != KILN_VILLAGER_BRAINS_FAILED)
            // kiln.world keeps the stage and applies it again, by name, in the next server world
            set_state(g_wrap ? KILN_VILLAGER_BRAINS_PENDING : KILN_VILLAGER_BRAINS_WAITING, "the server world stops: no villager is known");
    }
}

KilnResult KILN_CALL villager_brain_api(KilnOwner owner, KilnEntity e, uint32_t on) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!world()) return KILN_ERR_UNAVAILABLE;
    if (!owner || !e) return KILN_ERR_INVALID_ARGUMENT;
    if (on && kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // bugs-1206 (owner_retiring)
    if (!entity_exists(e)) return KILN_ERR_NOT_FOUND;
    if (g_armed < 0) brains_pre();  // a call before the world's first Pre (nothing runs yet): decide now
    if (g_armed != 1 || !is_body(e)) return KILN_ERR_UNAVAILABLE;
    auto& w = g_on[e];
    std::erase(w.owners, owner);
    if (on) {
        // counts from the next Pre (see the top): a brain on already stays on
        if (!wanted(w)) w.since = g_step;
        w.owners.push_back(owner);
    }
    if (w.owners.empty()) g_on.erase(e);
    if (!has(g_bodies, e)) {
        g_bodies.insert(std::lower_bound(g_bodies.begin(), g_bodies.end(), e), e);
        s_villagers.store(static_cast<uint32_t>(g_bodies.size()), std::memory_order_relaxed);
    }
    write_switch(e, brain_on(e));  // an off now (the stage writes the same); an on is the next Pre's
    publish();
    return KILN_OK;
}

KilnResult KILN_CALL villager_brains_status_api(KilnVillagerBrainsStatus* out) {
    if (!out || out->size < 8) return KILN_ERR_INVALID_ARGUMENT;
    KilnVillagerBrainsStatus s{};
    s.size = sizeof s;
    s.state = s_state.load(std::memory_order_relaxed);
    s.villagers = s_villagers.load(std::memory_order_relaxed);
    s.on = s_on.load(std::memory_order_relaxed);
    s.slices = s_slices.load(std::memory_order_relaxed);
    s.villager_slices = s_villager_slices.load(std::memory_order_relaxed);
    s.unknown_slices = s_unknown.load(std::memory_order_relaxed);
    s.stage_writes = s_stage_writes.load(std::memory_order_relaxed);
    s.pre_writes = s_pre_writes.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(g_detail_mu);
        std::snprintf(s.detail, sizeof s.detail, "%s", g_detail.c_str());
    }
    const uint32_t keep = out->size;
    std::memcpy(out, &s, std::min<size_t>(keep, sizeof s));
    out->size = keep;
    return KILN_OK;
}

}  // namespace kcr
