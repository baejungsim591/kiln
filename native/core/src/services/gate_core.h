// SPDX-License-Identifier: MIT
// The Gate's core (kiln.gate v1, abi/services/kiln_gate.h; kiln.internal.gate v1, ../gate_internal.h): owners and
// generations, the field resolver, the per-world MPSC queue and the turn, ONCE/hold/action/raw kinds, holds and
// cadences, the journal, removal (revert, keep, drifted, parked, reload grace), transactions, budgets, the raw tier's
// plumbing, results, notices and the report. Portable C++20 with no Windows dependency: the core runs it in kiln-core.dll
// (gate_service.cpp hands it the core's owner registry, threads, clock and fault guard as an Env), the host tests run it
// against fakes (tests/gate_core_test.cpp, gate_queue_tsan_test.cpp, gate_raw_test.cpp, gate_perf_test.cpp).
//
// Locks (normative order, docs/kiln/services/gate.md "Threads"): World::qmu (queue, a leaf: nothing is called under it)
// < World::tmx (the turn: held by the one thread running a world's turn or hold point, never while waiting on another
// Gate lock except the leaves below) < World::jmu (cells, holds and journal as readers see them; held only for short
// copies and updates, never across a binder call) ; the global leaves omu (owners), kmu (kinds, shared), rmu (results),
// hmu (hold handles), smu (subscriptions), xmu (transactions), emu (event counters), vmu (pending revokes). No Gate lock
// is held across a notice subscriber call. A turn may hold tmx across a binder call.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../gate_internal.h"
#include "gate_host.h"

namespace kiln::gate {

// What the core gives the Gate (production: gate_service.cpp; tests: fakes). Every member is set.
struct Env {
    // the owner's core id ("mod:bigstacks", "native:x", "service:kiln-items", "emf:big_stacks"); "" when not alive
    std::string (*owner_id)(void* user, KilnOwner owner) = nullptr;
    KilnOwner (*owner_create)(void* user, std::string_view id) = nullptr;
    void (*owner_revoke)(void* user, KilnOwner owner) = nullptr;
    // a live owner with exactly this core id (the newest), 0: none. bugs-1206: how the Gate finds a mod's new instance
    // that never called it (a Greeneye generation that took over quietly). Null: only owners the Gate has met count.
    KilnOwner (*owner_named)(void* user, std::string_view id) = nullptr;
    bool (*on_world_thread)(void* user, uint32_t world_kind) = nullptr;
    uint32_t (*side)(void* user) = nullptr;           // KILN_SIDE_* of the process
    bool (*has_world)(void* user, uint32_t world_kind) = nullptr;  // a world of that kind runs in this process
    uint64_t (*now_us)(void* user) = nullptr;         // a monotonic clock
    void (*log)(void* user, int level, const char* text) = nullptr;
    // runs fn(ctx) under the core's fault guard; false: it faulted
    bool (*guard)(void* user, void (*fn)(void*), void* ctx) = nullptr;
    void* user = nullptr;
};

// Bounds and budgets (DESIGN 1.5-1.7, 4.1, 9.1). Tests shrink them.
struct Config {
    uint32_t per_owner_turn = 4096;     // entries per owner per turn (enqueue bound)
    uint32_t per_world_queue = 65536;   // entries waiting per world
    uint32_t turn_budget_us[KILN_WORLD_KINDS] = {1000, 500, 500};  // server, prediction, client
    uint32_t hold_budget_us = 500;      // all hold checks of a world per step
    uint32_t holds_per_owner = 1024, holds_per_world = 16384;
    uint32_t txns_per_owner = 64;       // open transactions per owner (a transaction's writes: per_owner_turn at most)
    size_t journal_records = 262144;    // per world
    size_t journal_bytes = 64u << 20;   // per world (approximate)
    uint32_t frame_reads = 20000;       // per owner per step
    bool frame_hard = false;            // Q4 (owner 11-27): soft by default, the operator makes it strict
    uint64_t result_keep_us = 600ull * 1000 * 1000;
    size_t results_max = 131072;        // finished results kept at most (the oldest go first)
    uint32_t reload_grace_turns = 1;    // turns after a new owner of the same mod appeared
    bool holds = true;                  // the operator's kill switch (kiln.json "gate": {"holds": false})
    uint32_t max_json = 64u << 10;      // list/action JSON per entry
};

using Value = KilnContentValue;

struct CellKey {
    uint32_t field = 0, kind = 0;
    uint64_t a = 0, b = 0;
    bool operator==(const CellKey& o) const { return field == o.field && kind == o.kind && a == o.a && b == o.b; }
};
struct CellKeyHash {
    size_t operator()(const CellKey& k) const noexcept {
        uint64_t h = 1469598103934665603ull ^ k.field;
        h = (h ^ k.kind) * 1099511628211ull;
        h = (h ^ k.a) * 1099511628211ull;
        h = (h ^ (k.a >> 32)) * 1099511628211ull;
        h = (h ^ k.b) * 1099511628211ull;
        return static_cast<size_t>(h ^ (h >> 29));
    }
};

class Gate {
public:
    explicit Gate(const Env& env, const Config& cfg = Config());
    ~Gate();
    Gate(const Gate&) = delete;
    Gate& operator=(const Gate&) = delete;

    // ---- kiln.gate v1 ----
    KilnResult status(KilnGateStatus* out);
    KilnResult resolve(KilnStr ref, KilnGateField* out, KilnGateKey* key_out);
    KilnResult read(KilnOwner owner, uint32_t field, const KilnGateKey* key, Value* out);
    KilnResult read_json(KilnOwner owner, KilnStr ref, char* buf, size_t cap, size_t* out_len);
    KilnResult write(KilnOwner owner, const KilnGateWrite* w, uint64_t* ticket);
    KilnResult hold(KilnOwner owner, const KilnGateHold* h, KilnHandle* out, uint64_t* ticket);
    KilnResult release(KilnOwner owner, KilnHandle hold, uint32_t removal);
    KilnResult set_removal(KilnOwner owner, uint32_t field, const KilnGateKey* key, uint32_t removal);
    KilnResult result(uint64_t ticket, KilnGateResult* out);
    KilnResult txn_begin(KilnOwner owner, uint64_t* txn);
    KilnResult txn_commit(KilnOwner owner, uint64_t txn, uint64_t* ticket);
    KilnResult txn_abort(KilnOwner owner, uint64_t txn);
    KilnResult frame_open(KilnOwner owner, uint32_t world_kind, KilnGateFrame* out);
    KilnResult frame_component(KilnGateFrame* frame, KilnEntity entity, uint32_t component_hash, const void** out,
                               uint32_t* size);
    void frame_close(KilnGateFrame* frame);
    KilnResult raw_read(KilnOwner owner, KilnStr ref, uintptr_t address, void* out, size_t n);
    KilnResult event_write(KilnOwner owner, const void* event_context, uint32_t field, const Value* value);
    KilnResult journal_json(KilnStr ref, char* buf, size_t cap, size_t* out_len);
    KilnResult report_json(char* buf, size_t cap, size_t* out_len);
    KilnResult subscribe(KilnOwner owner, uint32_t mask, KilnGateNoticeFn fn, void* user, KilnHandle* out);
    KilnResult unsubscribe(KilnHandle h);
    KilnResult request(KilnOwner owner, const KilnGateWrite* w, uint64_t* ticket);
    KilnResult declare_generation(KilnOwner owner, uint32_t generation);
    KilnResult bind_foreign(KilnOwner host, KilnStr loader, KilnStr package, KilnOwner* out);

    // ---- kiln.internal.gate v1 ----
    KilnResult register_kind(KilnOwner service, const KilnGateKindDesc* desc, uint32_t* out_kind, uint32_t* out_first);
    KilnResult unregister_kind(KilnOwner service, uint32_t kind);
    KilnResult note(KilnOwner owner, uint32_t field, const KilnGateKey* key, const Value* before, const Value* after,
                    uint32_t kind, KilnStr source);
    KilnResult foreign(uint32_t field, const KilnGateKey* key, const Value* now, KilnStr who);
    KilnResult owner_info(KilnOwner owner, KilnGateOwnerInfo* out);
    KilnResult complete(uint64_t ticket, const KilnGateResult* r);
    KilnResult run_holds(uint32_t kind, uint64_t step);
    KilnResult set_mod_order(KilnStr json);
    KilnResult set_mapping(uint32_t field, uint32_t mapping, KilnStr reason);
    KilnResult register_raw(KilnOwner service, const KilnGateRawBackend* b);
    KilnResult register_frame(KilnOwner service, const KilnGateFrameBackend* b);
    KilnResult mod_reload(KilnStr mod, uint32_t phase);
    KilnResult register_alias(KilnOwner service, uint32_t field, KilnStr target, KilnGateAliasKeyFn map, void* user);  // G8
    KilnResult register_claim(KilnOwner service, KilnStr claimed, uint32_t field, KilnGateAliasKeyFn map, void* user);  // G8
    KilnResult frame_charge(KilnOwner owner, uint32_t world_kind, uint32_t reads);  // review of G10

    // ---- the core's hooks ----
    void turn(uint32_t world_kind, uint64_t step);
    void world_started(uint32_t world_kind, uint64_t session);
    void world_stopping(uint32_t world_kind);
    // The world's session ends (a server stop: the final save comes, mods unload after their stopping handlers)
    void session_ending(uint32_t world_kind);
    // the core's owner registry revoked an owner (any thread): its live values are removed at the next turns
    void owner_revoked(KilnOwner owner);

    // ---- gate_host.h (G1b) ----
    void for_each_record(uint32_t world_kind, bool saved_only, const std::function<void(const Record&)>& fn);
    KilnResult persist_key(uint32_t field, const KilnGateKey& key, std::string* out);
    KilnResult match_key(uint32_t field, std::string_view persisted, KilnGateKey* out);
    int32_t key_alive(uint32_t field, const KilnGateKey& key);
    uint32_t field_by_name(std::string_view registry, std::string_view field);
    uint32_t field_by_lock_id(std::string_view registry, uint32_t lock_id);
    ModState mod_state(std::string_view mod);
    KilnResult restore(const Record& r, std::string* why);
    KilnResult park(const Record& r);
    KilnResult remove_absent(const Record& r);
    std::vector<Record> parked(uint32_t world_kind);
    void report_unmatched(std::string_view registry, std::string_view key, std::string_view mod, std::string_view why);
    void set_request_sink(RequestSink fn, void* user);
    void complete_request(uint64_t ticket, const KilnGateResult& r);
    KilnResult apply_request(KilnOwner accepting, const KilnGateWrite& w, std::string_view source, uint64_t* ticket);
    void for_each_hold(uint32_t world_kind, const std::function<void(const HoldView&)>& fn);
    uint64_t change_serial(uint32_t world_kind);
    void set_view(uint32_t field, const KilnGateKey& key, const std::vector<HoldView>& holds);

    // ---- gate_host.h (G5a: the Native tier's already-applied raw writes and patches) ----
    KilnResult note_raw(KilnOwner owner, const RawNote& note);
    KilnResult raw_closed(KilnHandle patch, std::string_view outcome);

    // ---- gate_host.h (G5b: the loaders Kiln hosts and the ones it only sees, report_json "loaders") ----
    static void note_loader(std::string_view loader, std::string_view detail);  // kept before a Gate exists too (boot)
    std::optional<ModState> hosted_state(std::string_view mod);
    std::string loaders_json();

    // ---- gate_host.h (review of G8p: items a player carried away) ----
    static void set_away(AwayFn fn);  // process-wide, before a Gate exists too
    static void set_record_keys(RecordKeyFn fn);
    KilnResult rekey(uint32_t world_kind, const KilnGateKey& from, const KilnGateKey& to);

    // ---- tests and tick-stats ----
    Config& config() { return cfg_; }
    struct Stats {
        uint64_t turns = 0, applied = 0, refused = 0, dropped = 0, clamped = 0;
        uint64_t hold_checks = 0, hold_writes = 0, game_changes = 0;
        uint64_t journal_dropped = 0, journal_compacted = 0;
        uint64_t frame_reads = 0, frame_over = 0;
        uint32_t turn_us_last = 0, turn_us_max = 0, holds_us_last = 0, hold_lag_max = 0;
        size_t queued = 0, holds = 0, cells = 0, journal_bytes = 0, results = 0;
        size_t notices = 0;  // finished tickets waiting for the world's next delivery
        size_t orphans = 0;         // rows and holds of revoked owners not settled yet (reverted, kept or adopted)
        uint64_t orphan_scans = 0;  // full passes over them (every turn while one waits for a deadline, else every 32)
        uint64_t raw_looks = 0;     // raw rows looked at to find a noted write's place (INT3: an index, not every open row)
    };
    Stats stats(uint32_t world_kind);

    struct Impl;

private:
    Env env_;
    Config cfg_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace kiln::gate
