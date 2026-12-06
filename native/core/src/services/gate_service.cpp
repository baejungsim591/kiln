// SPDX-License-Identifier: MIT
// kiln.gate v1 (abi/services/kiln_gate.h) and the Kiln-internal kiln.internal.gate v1 (../gate_internal.h): the in-core
// service around the Gate's core (gate_core.cpp). It hands the core the owner registry (owners, revoke observers), the
// world threads, the process side, the clock, kiln.log and the fault guard, publishes the two tables, runs each world's
// turn from tick.cpp (after the world's last Pre subscriber, before its sim step) and follows the worlds' lifecycle.
// Operator settings: kiln.json "gate": {"holds": false, "frameBudget": {"reads": n, "hard": true},
// "turnBudgetUs": n, "holdBudgetUs": n}.
// gate: binder core (no game memory here: binders, the raw back-end and the frame back-end touch it)
#include <chrono>
#include <cstring>
#include <memory>
#include <string>

#include "../common.h"
#include "../guard.h"
#include "../log.h"
#include "../registry.h"
#include "../tick.h"
#include "../worldinfo.h"
#include "gate_core.h"
#include "gate_host.h"
#include "../image.h"
#include "nlohmann/json.hpp"
#include "service.h"

namespace kiln::gate {
namespace {

Gate* g_gate = nullptr;
KilnOwner g_owner = 0;
KilnHandle g_retiring = 0;
KilnHandle g_world_sub = 0;

// ---- the core, as the Gate's Env ----
std::string env_owner_id(void*, KilnOwner o) { return o && reg::owner_alive(o) ? reg::owner_name(o) : std::string(); }
KilnOwner env_owner_create(void*, std::string_view id) { return reg::owner_create(id); }
void env_owner_revoke(void*, KilnOwner o) { reg::owner_revoke(o); }
KilnOwner env_owner_named(void*, std::string_view id) { return reg::owner_find(id); }
bool env_on_world_thread(void*, uint32_t kind) { return tick::on_world_thread(kind); }
uint32_t env_side(void*) { return image().side; }
bool env_has_world(void*, uint32_t kind) { return worldinfo::world(kind) != 0; }
uint64_t env_now_us(void*) {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
void env_log(void*, int level, const char* text) { log::writef(level, "kiln", "%s", text); }
bool env_guard(void*, void (*fn)(void*), void* ctx) {
    unsigned long code = 0;
    return guard::task(fn, ctx, &code);
}

void KILN_CALL on_retiring(KilnOwner retiring, void*) {
    if (g_gate) g_gate->owner_revoked(retiring);
}
void KILN_CALL on_world(const KilnWorldEvent* e, void*) {
    if (!g_gate || !e) return;
    if (e->event == KILN_WORLD_STARTED) g_gate->world_started(e->kind, e->session);
    else if (e->event == KILN_WORLD_STOPPING) g_gate->world_stopping(e->kind);
}

// kiln.json "gate" (optional)
void read_config(Config& c) {
    std::string text;
    if (!read_file(paths().kiln / L"kiln.json", &text)) return;
    try {
        const auto j = nlohmann::json::parse(jsonc_to_json(text));
        if (!j.is_object() || !j.contains("gate") || !j["gate"].is_object()) return;
        const auto& g = j["gate"];
        if (g.contains("holds") && g["holds"].is_boolean()) c.holds = g["holds"].get<bool>();
        if (g.contains("frameBudget") && g["frameBudget"].is_object()) {
            const auto& f = g["frameBudget"];
            if (f.contains("reads") && f["reads"].is_number_unsigned()) c.frame_reads = f["reads"].get<uint32_t>();
            if (f.contains("hard") && f["hard"].is_boolean()) c.frame_hard = f["hard"].get<bool>();
        }
        if (g.contains("turnBudgetUs") && g["turnBudgetUs"].is_number_unsigned())
            c.turn_budget_us[KILN_WORLD_SERVER] = g["turnBudgetUs"].get<uint32_t>();
        if (g.contains("holdBudgetUs") && g["holdBudgetUs"].is_number_unsigned()) c.hold_budget_us = g["holdBudgetUs"].get<uint32_t>();
        KLOG_I("gate: kiln.json: holds %s, frame budget %u reads (%s), turn budget %u us, hold budget %u us",
               c.holds ? "on" : "OFF", c.frame_reads, c.frame_hard ? "strict" : "soft", c.turn_budget_us[0], c.hold_budget_us);
    } catch (const std::exception& e) {
        KLOG_W("gate: kiln.json \"gate\" not read: %s", e.what());
    }
}

// ---- kiln.gate v1 ----
#define G(expr) (g_gate ? (expr) : KILN_ERR_UNAVAILABLE)
KilnResult KILN_CALL t_status(KilnGateStatus* out) { return G(g_gate->status(out)); }
KilnResult KILN_CALL t_resolve(KilnStr ref, KilnGateField* out, KilnGateKey* key) { return G(g_gate->resolve(ref, out, key)); }
KilnResult KILN_CALL t_read(KilnOwner o, uint32_t f, const KilnGateKey* k, KilnContentValue* out) { return G(g_gate->read(o, f, k, out)); }
KilnResult KILN_CALL t_read_json(KilnOwner o, KilnStr ref, char* b, size_t c, size_t* l) { return G(g_gate->read_json(o, ref, b, c, l)); }
KilnResult KILN_CALL t_write(KilnOwner o, const KilnGateWrite* w, uint64_t* t) { return G(g_gate->write(o, w, t)); }
KilnResult KILN_CALL t_hold(KilnOwner o, const KilnGateHold* h, KilnHandle* out, uint64_t* t) { return G(g_gate->hold(o, h, out, t)); }
KilnResult KILN_CALL t_release(KilnOwner o, KilnHandle h, uint32_t r) { return G(g_gate->release(o, h, r)); }
KilnResult KILN_CALL t_set_removal(KilnOwner o, uint32_t f, const KilnGateKey* k, uint32_t r) { return G(g_gate->set_removal(o, f, k, r)); }
KilnResult KILN_CALL t_result(uint64_t t, KilnGateResult* out) { return G(g_gate->result(t, out)); }
KilnResult KILN_CALL t_txn_begin(KilnOwner o, uint64_t* t) { return G(g_gate->txn_begin(o, t)); }
KilnResult KILN_CALL t_txn_commit(KilnOwner o, uint64_t txn, uint64_t* t) { return G(g_gate->txn_commit(o, txn, t)); }
KilnResult KILN_CALL t_txn_abort(KilnOwner o, uint64_t txn) { return G(g_gate->txn_abort(o, txn)); }
KilnResult KILN_CALL t_frame_open(KilnOwner o, uint32_t k, KilnGateFrame* out) { return G(g_gate->frame_open(o, k, out)); }
KilnResult KILN_CALL t_frame_component(KilnGateFrame* f, KilnEntity e, uint32_t h, const void** out, uint32_t* s) {
    return G(g_gate->frame_component(f, e, h, out, s));
}
void KILN_CALL t_frame_close(KilnGateFrame* f) {
    if (g_gate) g_gate->frame_close(f);
}
KilnResult KILN_CALL t_raw_read(KilnOwner o, KilnStr ref, uintptr_t a, void* out, size_t n) { return G(g_gate->raw_read(o, ref, a, out, n)); }
KilnResult KILN_CALL t_event_write(KilnOwner o, const void* ctx, uint32_t f, const KilnContentValue* v) {
    return G(g_gate->event_write(o, ctx, f, v));
}
KilnResult KILN_CALL t_journal_json(KilnStr ref, char* b, size_t c, size_t* l) { return G(g_gate->journal_json(ref, b, c, l)); }
KilnResult KILN_CALL t_report_json(char* b, size_t c, size_t* l) { return G(g_gate->report_json(b, c, l)); }
KilnResult KILN_CALL t_subscribe(KilnOwner o, uint32_t m, KilnGateNoticeFn fn, void* u, KilnHandle* out) {
    return G(g_gate->subscribe(o, m, fn, u, out));
}
KilnResult KILN_CALL t_unsubscribe(KilnHandle h) { return G(g_gate->unsubscribe(h)); }
KilnResult KILN_CALL t_request(KilnOwner o, const KilnGateWrite* w, uint64_t* t) { return G(g_gate->request(o, w, t)); }
KilnResult KILN_CALL t_declare_generation(KilnOwner o, uint32_t g) { return G(g_gate->declare_generation(o, g)); }
KilnResult KILN_CALL t_bind_foreign(KilnOwner h, KilnStr l, KilnStr p, KilnOwner* out) { return G(g_gate->bind_foreign(h, l, p, out)); }

const KilnGateApi kTable = {
    {sizeof(KilnGateApi), KILN_GATE_VERSION},
    &t_status, &t_resolve, &t_read, &t_read_json, &t_write, &t_hold, &t_release, &t_set_removal, &t_result,
    &t_txn_begin, &t_txn_commit, &t_txn_abort, &t_frame_open, &t_frame_component, &t_frame_close, &t_raw_read,
    &t_event_write, &t_journal_json, &t_report_json, &t_subscribe, &t_unsubscribe, &t_request,
    &t_declare_generation, &t_bind_foreign,
};

// ---- kiln.internal.gate v1 ----
KilnResult KILN_CALL i_register_kind(KilnOwner s, const KilnGateKindDesc* d, uint32_t* k, uint32_t* f) { return G(g_gate->register_kind(s, d, k, f)); }
KilnResult KILN_CALL i_unregister_kind(KilnOwner s, uint32_t k) { return G(g_gate->unregister_kind(s, k)); }
KilnResult KILN_CALL i_note(KilnOwner o, uint32_t f, const KilnGateKey* k, const KilnContentValue* b, const KilnContentValue* a,
                            uint32_t kind, KilnStr src) {
    return G(g_gate->note(o, f, k, b, a, kind, src));
}
KilnResult KILN_CALL i_foreign(uint32_t f, const KilnGateKey* k, const KilnContentValue* now, KilnStr who) { return G(g_gate->foreign(f, k, now, who)); }
KilnResult KILN_CALL i_owner_info(KilnOwner o, KilnGateOwnerInfo* out) { return G(g_gate->owner_info(o, out)); }
KilnResult KILN_CALL i_complete(uint64_t t, const KilnGateResult* r) { return G(g_gate->complete(t, r)); }
KilnResult KILN_CALL i_run_holds(uint32_t k, uint64_t step) { return G(g_gate->run_holds(k, step)); }
KilnResult KILN_CALL i_set_mod_order(KilnStr j) { return G(g_gate->set_mod_order(j)); }
KilnResult KILN_CALL i_set_mapping(uint32_t f, uint32_t m, KilnStr r) { return G(g_gate->set_mapping(f, m, r)); }
KilnResult KILN_CALL i_register_raw(KilnOwner s, const KilnGateRawBackend* b) { return G(g_gate->register_raw(s, b)); }
KilnResult KILN_CALL i_register_frame(KilnOwner s, const KilnGateFrameBackend* b) { return G(g_gate->register_frame(s, b)); }
KilnResult KILN_CALL i_mod_reload(KilnStr m, uint32_t p) { return G(g_gate->mod_reload(m, p)); }
KilnResult KILN_CALL i_register_alias(KilnOwner s, uint32_t f, KilnStr t, KilnGateAliasKeyFn m, void* u) {
    return G(g_gate->register_alias(s, f, t, m, u));
}
KilnResult KILN_CALL i_register_claim(KilnOwner s, KilnStr c, uint32_t f, KilnGateAliasKeyFn m, void* u) {
    return G(g_gate->register_claim(s, c, f, m, u));
}
KilnResult KILN_CALL i_frame_charge(KilnOwner o, uint32_t w, uint32_t n) { return G(g_gate->frame_charge(o, w, n)); }
#undef G

const KilnGateInternalApi kInternal = {
    {sizeof(KilnGateInternalApi), KILN_GATE_INTERNAL_VERSION},
    sizeof(KilnGateKindDesc),
    sizeof(KilnGateBindWrite),
    &i_register_kind, &i_unregister_kind, &i_note, &i_foreign, &i_owner_info, &i_complete, &i_run_holds,
    &i_set_mod_order, &i_set_mapping, &i_register_raw, &i_register_frame, &i_mod_reload, &i_register_alias, &i_register_claim,
    &i_frame_charge,  // appended (review of G10; after G8's two, TM3)
};

bool init() {
    if (g_gate) return true;
    Env env;
    env.owner_id = &env_owner_id;
    env.owner_create = &env_owner_create;
    env.owner_revoke = &env_owner_revoke;
    env.owner_named = &env_owner_named;
    env.on_world_thread = &env_on_world_thread;
    env.side = &env_side;
    env.has_world = &env_has_world;
    env.now_us = &env_now_us;
    env.log = &env_log;
    env.guard = &env_guard;
    Config cfg;
    read_config(cfg);
    g_gate = new Gate(env, cfg);  // process lifetime: binders and mods hold its tables until exit
    g_owner = reg::owner_create("kiln.gate");
    if (reg::add_owner_retiring(g_owner, &on_retiring, nullptr, &g_retiring) != KILN_OK)
        KLOG_W("gate: no owner-retiring observer: removed mods' live values are not reverted");
    if (tick::subscribe_world(g_owner, &on_world, nullptr, &g_world_sub) != KILN_OK)
        KLOG_W("gate: no world lifecycle: a stopped world's Gate state is kept until the next world");
    return true;
}

}  // namespace

// ---- gate_host.h ----
void turn(uint32_t world_kind, uint64_t step) {
    if (g_gate) g_gate->turn(world_kind, step);
}
void world_started(uint32_t world_kind, uint64_t session) {
    if (g_gate) g_gate->world_started(world_kind, session);
}
void world_stopping(uint32_t world_kind) {
    if (g_gate) g_gate->world_stopping(world_kind);
}
void session_ending(uint32_t world_kind) {
    if (g_gate) g_gate->session_ending(world_kind);
}
const KilnGateApi* table() { return g_gate ? &kTable : nullptr; }
const KilnGateInternalApi* table_internal() { return g_gate ? &kInternal : nullptr; }

void for_each_record(uint32_t w, bool saved_only, const std::function<void(const Record&)>& fn) {
    if (g_gate) g_gate->for_each_record(w, saved_only, fn);
}
KilnResult persist_key(uint32_t f, const KilnGateKey& k, std::string* out) { return g_gate ? g_gate->persist_key(f, k, out) : KILN_ERR_UNAVAILABLE; }
KilnResult match_key(uint32_t f, std::string_view p, KilnGateKey* out) { return g_gate ? g_gate->match_key(f, p, out) : KILN_ERR_UNAVAILABLE; }
int32_t key_alive(uint32_t f, const KilnGateKey& k) { return g_gate ? g_gate->key_alive(f, k) : 0; }
uint32_t field_by_name(std::string_view r, std::string_view f) { return g_gate ? g_gate->field_by_name(r, f) : 0; }
uint32_t field_by_lock_id(std::string_view r, uint32_t id) { return g_gate ? g_gate->field_by_lock_id(r, id) : 0; }
ModState mod_state(std::string_view mod) { return g_gate ? g_gate->mod_state(mod) : ModState::Absent; }
std::optional<ModState> hosted_state(std::string_view mod) { return g_gate ? g_gate->hosted_state(mod) : std::nullopt; }
KilnResult restore(const Record& r, std::string* why) { return g_gate ? g_gate->restore(r, why) : KILN_ERR_UNAVAILABLE; }
KilnResult park(const Record& r) { return g_gate ? g_gate->park(r) : KILN_ERR_UNAVAILABLE; }
KilnResult remove_absent(const Record& r) { return g_gate ? g_gate->remove_absent(r) : KILN_ERR_UNAVAILABLE; }
std::vector<Record> parked(uint32_t w) { return g_gate ? g_gate->parked(w) : std::vector<Record>(); }
void report_unmatched(std::string_view r, std::string_view k, std::string_view m, std::string_view why) {
    if (g_gate) g_gate->report_unmatched(r, k, m, why);
}
void set_request_sink(RequestSink fn, void* user) {
    if (g_gate) g_gate->set_request_sink(fn, user);
}
void complete_request(uint64_t t, const KilnGateResult& r) {
    if (g_gate) g_gate->complete_request(t, r);
}
KilnResult apply_request(KilnOwner a, const KilnGateWrite& w, std::string_view src, uint64_t* t) {
    return g_gate ? g_gate->apply_request(a, w, src, t) : KILN_ERR_UNAVAILABLE;
}
void for_each_hold(uint32_t w, const std::function<void(const HoldView&)>& fn) {
    if (g_gate) g_gate->for_each_hold(w, fn);
}
uint64_t change_serial(uint32_t w) { return g_gate ? g_gate->change_serial(w) : 0; }
void set_view(uint32_t f, const KilnGateKey& k, const std::vector<HoldView>& h) {
    if (g_gate) g_gate->set_view(f, k, h);
}
KilnResult note_raw(KilnOwner o, const RawNote& n) { return g_gate ? g_gate->note_raw(o, n) : KILN_ERR_UNAVAILABLE; }
KilnResult raw_closed(KilnHandle p, std::string_view outcome) { return g_gate ? g_gate->raw_closed(p, outcome) : KILN_ERR_UNAVAILABLE; }
void note_loader(std::string_view loader, std::string_view detail) { Gate::note_loader(loader, detail); }
void set_away(AwayFn fn) { Gate::set_away(fn); }  // review of G8p
void set_record_keys(RecordKeyFn fn) { Gate::set_record_keys(fn); }
KilnResult rekey(uint32_t w, const KilnGateKey& from, const KilnGateKey& to) { return g_gate ? g_gate->rekey(w, from, to) : KILN_ERR_UNAVAILABLE; }

// Both tables are in-core services: kiln.gate for every view; kiln.internal.gate only through the services' view (the
// core's kiln.internal. name rule in api.cpp keeps it from plugins and managed mods).
KILN_SERVICE(gate, KILN_GATE_SERVICE, KILN_GATE_VERSION, &kTable, &init);
KILN_SERVICE(gate_internal, KILN_GATE_INTERNAL_SERVICE, KILN_GATE_INTERNAL_VERSION, &kInternal, nullptr);

}  // namespace kiln::gate
