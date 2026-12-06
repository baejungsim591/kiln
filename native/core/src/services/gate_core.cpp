// SPDX-License-Identifier: MIT
// The Gate's core: see gate_core.h. No Windows dependency (host-tested); kiln-core.dll compiles it as a service source.
// gate: binder core (the Gate's policy; it never dereferences game memory itself, binders and the raw back-end do)
//
// ---- The frame-read accounting model (one for every path that counts reads; Codex R4-01, R4-05, R4-06) --------------
// The budget B (Config::frame_reads) is per owner, per world, per step: soft (the default: counted, warned once) or strict
// (frame_hard: refused). Both are read per charge (kiln.json sets them once, at start).
// A charge is what one call reads for an owner in a world: a raw read 1, a lease read 1, a ray 1 (kiln.queries charges it
// once it casts it), an entity query the origins it read. It belongs to the step the world was in when it began: a raw
// read's is the step its thread read before it counted (or took its slot), a lease's its own, a query's when it charges.
// The Gate keeps one count C per (owner, world, step) (OwnerRec::frame_reads for the step now, frame_earlier for others):
//  1. C = the reads of the step that answered, + (strict) the raw and shared-count lease reads still in flight. A raw read answers when
//     its copy does; a lease read when the component is found and a query's reads when they are made. A refused or failed read never answers.
//  2. Strict: a charge of n is admitted only when C + n <= B (room first). A refused charge is in no count, so it holds no
//     slot; its n reads count past the budget, once, when it is refused.
//  3. Soft: a read counts once it answered, never before: nothing is reserved and nothing given back. A strict raw read
//     (counted before its copy) that its copy refuses gives back exactly its one read, in its own step, however long the
//     copy took (the step's count is kept while the read is in flight: rule 5).
//  4. Reads past the budget (the owner's frameOver; the world's is the sum of its owners') = the refused reads + for every
//     step max(0, answered - B). Every change of C moves them by what it changes of max(0, C - B) (count_reads,
//     uncount_read, refuse_reads), so a refund never takes back what another call's reads added.
//  5. No window of steps: a read counts in its own step whenever it is settled. A soft raw read waits in its thread's slot
//     (ReadSlot: one per thread, kept for the process, so what a thread that ended read still counts) until the thread's
//     next locked read, the world's next step (Gate::turn sweeps the world's slots: settle_reads) or a report. A thread
//     marks its slot busy (seq_cst) before it reads the world's step, and a step leaves the owner's count only after a turn
//     stored a newer one, so a sweep either sees a read in flight (and keeps that step's count: pinned) or the thread sees
//     the newer step. An earlier step's count goes at the first sweep that finds nothing in flight in it.
// Not held: a lease's share (B - C when it opens) is no reservation. A lease counts its reads when it settles (frame_close,
// or when the share is spent), in its own step; with strict, what other paths counted meanwhile can then take C past B,
// and what passes it counts by rule 4. A lease's share and a strict admission see C as settled so far: a soft raw read
// still in its thread's slot is not in it yet (soft refuses nothing).
#include "gate_core.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>

#include "nlohmann/json.hpp"
#include "services/kiln_registry.h"  // KILN_REGISTRY_TYPE_* (read_json of text fields)

namespace kiln::gate {
namespace {

thread_local int t_in_turn = 0;  // > 0 while this thread runs a Gate turn or hold point (re-entry is refused)

// A captured callback descriptor may outlive its registration. Closing stops new admissions. Retirement
// waits outside the Gate locks for calls that already entered, excluding the retiring thread's own stack.
struct CallbackState {
    static constexpr uint32_t closed = 1u << 31;
    std::atomic<uint32_t> state{0};

    struct Call {
        static inline thread_local Call* current = nullptr;
        CallbackState* owner = nullptr;
        Call* previous = nullptr;
#if defined(__GNUC__) && !defined(__clang__)
        // GCC 16's -O2 dangling-pointer analysis loses the destructor's restore when this TLS stack push is inlined.
        // Keep the RAII scope intact without disabling the warning; production clang-cl keeps its usual inlining.
        __attribute__((noinline))
#endif
        explicit Call(CallbackState& s) {
            uint32_t n = s.state.load();
            while (!(n & closed)) {
                if (s.state.compare_exchange_weak(n, n + 1)) {
                    owner = &s;
                    previous = std::exchange(current, this);
                    break;
                }
            }
        }
        Call(const Call&) = delete;
        ~Call() {
            if (!owner) return;
            current = previous;
            if (owner->state.fetch_sub(1) & closed) owner->state.notify_all();
        }
    };

    bool close() { return !(state.fetch_or(closed) & closed); }
    bool retired() const { return state.load() == closed; }
    void wait() const {
        uint32_t mine = 0;
        for (const Call* c = Call::current; c; c = c->previous) mine += c->owner == this;
        uint32_t n;
        while ((n = state.load()) > closed + mine) state.wait(n);
    }
};

// ---- small helpers ---------------------------------------------------------------------------------------------------

std::string_view sv(KilnStr s) { return s.ptr && s.len ? std::string_view(s.ptr, s.len) : std::string_view(); }
bool readable(KilnStr s) { return s.len == 0 || s.ptr != nullptr; }

// Two list values (a binder's read_json text, or a saved one that went through the gate/ bundle's JSON) are the same list:
// compared as JSON (the bundle writes it in its own form: spacing, number forms); text that is no JSON compares as text
bool same_json(std::string_view a, std::string_view b) {
    if (a == b) return true;
    const nlohmann::json x = nlohmann::json::parse(a, nullptr, false), y = nlohmann::json::parse(b, nullptr, false);
    return !x.is_discarded() && !y.is_discarded() && x == y;
}

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return r;
}

// The kiln.registry text-out rule: NUL-terminated, cut at cap - 1, *out_len = the whole length, BUFFER_TOO_SMALL.
KilnResult copy_out(const std::string& text, char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap) return KILN_ERR_INVALID_ARGUMENT;
    if (out_len) *out_len = text.size();
    if (cap) {
        const size_t n = std::min(text.size(), cap - 1);
        std::memcpy(buf, text.data(), n);
        buf[n] = 0;
    }
    return text.size() + 1 <= cap ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

void set_reason(char (&dst)[160], std::string_view text) {
    const size_t n = std::min(text.size(), sizeof dst - 1);
    std::memcpy(dst, text.data(), n);
    dst[n] = 0;
}

std::string jesc(std::string_view s) {
    std::string r;
    r.reserve(s.size() + 2);
    r += '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': r += "\\\""; break;
        case '\\': r += "\\\\"; break;
        case '\n': r += "\\n"; break;
        case '\r': r += "\\r"; break;
        case '\t': r += "\\t"; break;
        default:
            if (c < 0x20) {
                char b[8];
                std::snprintf(b, sizeof b, "\\u%04x", c);
                r += b;
            } else {
                r += static_cast<char>(c);
            }
        }
    }
    r += '"';
    return r;
}

bool int_like(uint32_t t) { return t == KILN_CV_INT || t == KILN_CV_BOOL; }
bool numeric(uint32_t t) { return t == KILN_CV_INT || t == KILN_CV_BOOL || t == KILN_CV_FLOAT || t == KILN_CV_TIME; }
double as_d(const Value& v) { return int_like(v.type) ? static_cast<double>(v.i) : v.f; }

bool same(const Value& a, const Value& b) {
    if (a.type == KILN_CV_GUID || b.type == KILN_CV_GUID)
        return a.type == b.type && std::memcmp(a.guid, b.guid, sizeof a.guid) == 0;
    if (a.type == KILN_CV_NONE || b.type == KILN_CV_NONE) return a.type == b.type;
    if (int_like(a.type) && int_like(b.type)) return a.i == b.i;
    const double x = as_d(a), y = as_d(b);
    return x == y || (std::isnan(x) && std::isnan(y));
}

Value vint(int64_t i, uint32_t type = KILN_CV_INT) {
    Value v{};
    v.type = type;
    v.i = i;
    v.f = static_cast<double>(i);
    return v;
}
Value vflt(double f) {
    Value v{};
    v.type = KILN_CV_FLOAT;
    v.f = f;
    return v;
}

std::string vtext(const Value& v) {
    char b[64];
    switch (v.type) {
    case KILN_CV_BOOL: return v.i ? "true" : "false";
    case KILN_CV_INT: std::snprintf(b, sizeof b, "%lld", static_cast<long long>(v.i)); return b;
    case KILN_CV_FLOAT:
    case KILN_CV_TIME:
        if (!std::isfinite(v.f)) return "null";
        std::snprintf(b, sizeof b, "%.17g", v.f);
        return b;
    case KILN_CV_GUID: {
        std::string s = "\"";
        for (int k = 0; k < 16; ++k) {
            std::snprintf(b, sizeof b, "%02x", v.guid[k]);
            s += b;
        }
        return s + "\"";
    }
    default: return "null";
    }
}

// The value type a field's registry type stores (KILN_REGISTRY_TYPE_* -> KILN_CV_*).
uint32_t cv_of(uint32_t reg_type) {
    switch (reg_type) {
    case 1: return KILN_CV_INT;    // INT
    case 2: return KILN_CV_FLOAT;  // FLOAT
    case 3: return KILN_CV_BOOL;   // BOOL
    case 4: return KILN_CV_INT;    // ENUM (the schema's index)
    case 5: return KILN_CV_GUID;   // ID
    default: return KILN_CV_NONE;  // LIST and unknown: JSON only
    }
}

// A value as the field's type stores it; false with the reason when it cannot be stored exactly (P3).
bool normalize(const Value& in, uint32_t reg_type, Value* out, std::string* why) {
    const uint32_t t = cv_of(reg_type);
    switch (t) {
    case KILN_CV_INT:
        if (int_like(in.type)) { *out = vint(in.i); return true; }
        if (in.type == KILN_CV_FLOAT || in.type == KILN_CV_TIME) {
            if (std::isfinite(in.f) && std::floor(in.f) == in.f && std::fabs(in.f) < 9.2e18) {
                *out = vint(static_cast<int64_t>(in.f));
                return true;
            }
        }
        *why = "gate:not_exact: the field holds whole numbers";
        return false;
    case KILN_CV_BOOL:
        if ((int_like(in.type) && (in.i == 0 || in.i == 1)) ||
            ((in.type == KILN_CV_FLOAT || in.type == KILN_CV_TIME) && (in.f == 0.0 || in.f == 1.0))) {
            *out = vint(int_like(in.type) ? in.i : static_cast<int64_t>(in.f), KILN_CV_BOOL);
            return true;
        }
        *why = "gate:not_exact: the field holds true or false";
        return false;
    case KILN_CV_FLOAT:
        if (numeric(in.type)) { *out = vflt(as_d(in)); return true; }
        *why = "gate:not_exact: the field holds a number";
        return false;
    case KILN_CV_GUID:
        if (in.type == KILN_CV_GUID) { *out = in; return true; }
        *why = "gate:not_exact: the field holds an id";
        return false;
    default:
        *why = "gate:not_exact: a list field takes list ops (json)";
        return false;
    }
}

// journal row kinds (OwnerRow.kind): KILN_GATE_ONCE and KILN_GATE_ACTION as themselves, and the Gate's own
constexpr uint32_t kRowHold = 101;        // an armed hold of the mod
constexpr uint32_t kRowHoldClosed = 201;  // a hold released or removed
constexpr uint32_t kRowClosed = 301;      // a ONCE row its removal closed (reverted, kept, drifted)
constexpr uint32_t kRowList = 401;        // list ops (reverted on removal through the binder: BIND_REVERT of the list)

constexpr uint64_t kInfTurn = std::numeric_limits<uint64_t>::max();      // restored, waiting for the mod's instance
constexpr uint64_t kReloadTurn = std::numeric_limits<uint64_t>::max() - 1;  // held through a mod_reload BEGIN..END
// review of INT3a: how long a cell trusts the value the game kept for the one a hold asks (CLAMPED, INT3's kept value): within
// this many steps the hold's value is not sent again; after it, it is asked once more, so a bound the game raises later (a level
// cap, a durability maximum) lets the hold through without the field changing first. One ask per cell per 64 steps.
constexpr uint64_t kKeptRetrySteps = 64;

const char* hold_name(uint32_t k) {
    static const char* const n[] = {"", "pin", "min", "max", "range"};
    return k < 5 ? n[k] : "";
}
const char* space_name(uint32_t s) {
    static const char* const n[] = {"", "definitions", "instance", "frame", "event", "raw", "assets", "declared"};
    return s < 8 ? n[s] : "";
}
const char* owner_kind_name(uint32_t k) {
    static const char* const n[] = {"other", "mod", "native", "plugin", "hosted", "service"};
    return k < 6 ? n[k] : "other";
}

bool loader_token(std::string_view s) {
    if (s.empty() || s.size() > 32 || s[0] < 'a' || s[0] > 'z') return false;
    for (const char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}
bool known_loader(std::string_view s) {
    static const char* const k[] = {"emf", "shroudforge", "eml", "set", "shroudtopia", "greeneye",
                                    "enshwick", "flame", "dllmod", "ember", "sfi"};
    for (const char* n : k)
        if (s == n) return true;
    return false;
}

// a tiny JSON reader for set_mod_order's rows: [{"mod": "<id>", "gate": 0|1, "state": "loaded"|"failed"}, ...]
struct Rd {
    std::string_view s;
    size_t i = 0;
    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
    }
    bool eat(char c) {
        ws();
        if (i < s.size() && s[i] == c) { ++i; return true; }
        return false;
    }
    bool str(std::string* out) {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out->clear();
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) {
                const char e = s[i + 1];
                *out += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                i += 2;
            } else {
                *out += s[i++];
            }
        }
        if (i >= s.size()) return false;
        ++i;
        return true;
    }
    bool num(double* out) {
        ws();
        const size_t b = i;
        while (i < s.size() && (std::strchr("+-.eE0123456789", s[i]) != nullptr)) ++i;
        if (b == i) return false;
        *out = std::strtod(std::string(s.substr(b, i - b)).c_str(), nullptr);
        return true;
    }
    bool skip() {  // any value
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string t; return str(&t); }
        if (s[i] == '{' || s[i] == '[') {
            const char open = s[i], close = open == '{' ? '}' : ']';
            int depth = 0;
            while (i < s.size()) {
                if (s[i] == '"') { std::string t; if (!str(&t)) return false; continue; }
                if (s[i] == open) ++depth;
                else if (s[i] == close && --depth == 0) { ++i; return true; }
                ++i;
            }
            return false;
        }
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
        return true;
    }
};

// A thread's raw_read batch (Codex R4-05): one per thread that ever read, made at its first read and kept for the process
// (a thread that ends leaves it, and what it holds is still settled: kiln-core has no thread-local destructors), listed for
// the Gates' sweeps. Its key (the Gate, owner, world and step of the batch) is written by its own thread only, under the
// Gate's owner lock and the slot's own; a sweep reads it under both. `reads`: reads of the batch that answered and are
// not counted yet; `busy`: the thread is in a read, between the step it read and the count it makes (the model's pin).
struct ReadSlot {
    std::mutex m;  // the key's
    uint64_t gate = 0, step = 0, revokes = 0;
    KilnOwner owner = 0;
    uint32_t world = 0;
    uint32_t batch = 0;  // reads begun in this batch (its thread's own count: a batch is at most kReadBatch reads)
    std::atomic<uint64_t> reads{0};
    std::atomic<uint32_t> busy{0};
    ReadSlot* next = nullptr;
};
std::atomic<ReadSlot*> g_read_slots{nullptr};
thread_local ReadSlot* t_read_slot = nullptr;  // a pointer: nothing to destroy at thread exit
ReadSlot* read_slot() {
    if (ReadSlot* s = t_read_slot) return s;
    auto* s = new (std::nothrow) ReadSlot();
    if (!s) return nullptr;
    s->next = g_read_slots.load(std::memory_order_relaxed);
    while (!g_read_slots.compare_exchange_weak(s->next, s, std::memory_order_release, std::memory_order_relaxed)) {
    }
    return t_read_slot = s;
}

// Kiln.Saves' word on an item key its binder says names nothing now (gate_host.h set_away; review of G8p)
std::atomic<AwayFn> g_away{nullptr};
// ... and its live key of an item named by its record, i:<record id> (gate_host.h set_record_keys)
std::atomic<RecordKeyFn> g_record_keys{nullptr};

}  // namespace

// ---- the core's state ------------------------------------------------------------------------------------------------

struct Gate::Impl {
    Env& env;
    Config& cfg;
    Impl(Env& e, Config& c) : env(e), cfg(c) {}
    // this Gate among the process's (raw_read's per-thread batches name the Gate they count for), and its revokes so far
    // (a batch begun before a revoke settles before its next read, so a revoked owner's read is REVOKED as before)
    static inline std::atomic<uint64_t> next_id{0};
    const uint64_t id = ++next_id;
    std::atomic<uint64_t> revokes{0};

    // ---- kinds and fields ----
    struct FieldInfo {
        std::string name;
        KilnGateFieldDesc desc{};
        std::string reason;
        uint32_t kind = 0;    // index into kinds
        uint32_t index = 0;   // kind-local
    };
    struct Kind {
        KilnGateKindDesc desc{};
        std::string registry;
        KilnOwner service = 0;
        uint32_t first = 0;   // handle of field 0
        uint32_t count = 0;
        bool alive = true;
        bool failed = false;
        bool builtin_raw = false;
        CallbackState calls{};
    };
    std::shared_mutex kmu;
    std::vector<std::unique_ptr<Kind>> kinds;            // id = index + 1
    std::deque<FieldInfo> fields;                         // handle = index + 1 (a deque: references stay valid)
    std::unordered_map<std::string, uint32_t> kind_by_name;
    KilnGateRawBackend raw{};
    bool have_raw = false;
    KilnGateFrameBackend frame{};
    bool have_frame = false;
    std::atomic<const KilnGateFrameBackend*> frame_cached{nullptr};  // frame_component's lock-free view (stable storage)
    std::deque<KilnGateFrameBackend> frame_store;                    // every registration's copy, kept for the process
    uint32_t raw_kind = 0;   // the built-in raw kind's id
    uint32_t raw_field = 0;  // its one field ("bytes")

    // ---- interned ids (definitions keys, asset ids) ----
    std::mutex imu;
    std::unordered_map<std::string, uint64_t> intern_ids;
    std::vector<std::string> interned;  // number = index + 1

    uint64_t intern(std::string_view s) {
        std::lock_guard l(imu);
        auto it = intern_ids.find(std::string(s));
        if (it != intern_ids.end()) return it->second;
        interned.emplace_back(s);
        const uint64_t n = interned.size();
        intern_ids.emplace(std::string(s), n);
        return n;
    }
    std::string interned_text(uint64_t n) {
        std::lock_guard l(imu);
        return n && n <= interned.size() ? interned[n - 1] : std::string();
    }

    // ---- owners ----
    struct OwnerRec {
        KilnOwner id = 0;
        std::string core_id, mod, label;
        uint32_t kind = KILN_GATE_OWNER_OTHER;
        int declared = -1;
        KilnOwner host = 0;
        bool revoked = false;
        std::vector<KilnOwner> subs;
        uint32_t holds = 0;
        uint64_t frame_reads[KILN_WORLD_KINDS] = {};
        uint64_t frame_step[KILN_WORLD_KINDS] = {};
        uint64_t frame_total = 0, frame_over = 0;
        bool frame_warned[KILN_WORLD_KINDS] = {};
        // the owner's earlier steps something may still count into (the accounting model at the top of this file): a step
        // left since its world's last sweep (a thread's batch of it not settled yet), and one a thread's read is in flight
        // in (pinned by the last sweep: a copy that stalls across many steps counts or gives back in its own step,
        // Codex R4-05). No window of steps: they were the last 8 with reads, and a step older than those lost what
        // settled into it later
        struct EarlierStep {
            uint64_t step = 0, reads = 0;
            uint32_t world = 0;
        };
        std::vector<EarlierStep> frame_earlier;
        uint64_t seen_turn = 0;  // the server turn it was first seen in (reload grace)
    };
    std::mutex omu;
    std::unordered_map<KilnOwner, OwnerRec> owners;
    // (under omu) an owner's read count of world w moves to `step`, the world's step now: every path that counts a read
    // calls it. The step it leaves is kept with its count if it had reads, until its world's next sweep (settle_reads)
    // finds nothing in flight in it; one with none is dropped (what still settles into it finds it again, at 0)
    void frame_at(OwnerRec& o, uint32_t w, uint64_t step) {
        if (o.frame_step[w] == step) return;
        if (o.frame_reads[w]) o.frame_earlier.push_back(OwnerRec::EarlierStep{o.frame_step[w], o.frame_reads[w], w}), any_earlier = true;
        o.frame_step[w] = step, o.frame_reads[w] = 0;
    }
    // (under omu) the owner's read count of step `at` of world w: its step now or a kept earlier one, made (at 0) when it
    // went with none (the pointer is good until the owner's earlier steps change)
    uint64_t& step_count(OwnerRec& o, uint32_t w, uint64_t at) {
        if (o.frame_step[w] == at) return o.frame_reads[w];
        for (OwnerRec::EarlierStep& e : o.frame_earlier)
            if (e.world == w && e.step == at) return e.reads;
        any_earlier = true;
        return o.frame_earlier.emplace_back(OwnerRec::EarlierStep{at, 0, w}).reads;
    }
    bool any_earlier = false;  // (under omu) an owner may have earlier steps: the sweep looks at the owners only then
    // One count rule for every path that counts reads (leases, raw reads, query charges; Codex R4-06): a step's reads past
    // the budget are max(0, count - budget), so each change of a count moves the owner's and the world's overage by what it
    // changes of that, never by a step of one per call. The world's frameReads/frameOver are the sums of its owners'.
    static uint64_t past(uint64_t n, uint64_t budget) { return n > budget ? n - budget : 0; }
    // (under omu) `reads` more in the count `n` of an owner's step of world w
    void count_reads(OwnerRec& o, uint32_t w, uint64_t& n, uint64_t reads) {
        const uint64_t over = past(n + reads, cfg.frame_reads) - past(n, cfg.frame_reads);
        n += reads;
        o.frame_total += reads, o.frame_over += over;
        worlds[w].frame_reads += reads, worlds[w].frame_over += over;
    }
    // (under omu) one read counted in `n` before its copy, given back because the copy refused it: exactly what it added to
    // the count and to the reads past the budget, never what another call's reads added
    void uncount_read(OwnerRec& o, uint32_t w, uint64_t& n) {
        if (!n) return;
        const uint64_t over = past(n, cfg.frame_reads) - past(n - 1, cfg.frame_reads);
        --n;
        o.frame_total -= std::min<uint64_t>(o.frame_total, 1), o.frame_over -= std::min(o.frame_over, over);
        World& W = worlds[w];
        W.frame_reads -= std::min<uint64_t>(W.frame_reads, 1), W.frame_over -= std::min<uint64_t>(W.frame_over, over);
    }
    // (under omu) a strict charge of `reads` refused for the room left: in no count (it holds no slot), counted past the
    // budget only
    void refuse_reads(OwnerRec& o, uint32_t w, uint64_t reads) {
        o.frame_over += reads;
        worlds[w].frame_over += reads;
    }
    // (under omu) what slot s holds of this Gate's reads, counted in its batch's step (another Gate's are left to it)
    void settle_slot(ReadSlot& s) {
        if (s.gate != id) return;
        const uint64_t n = s.reads.exchange(0, std::memory_order_acq_rel);
        if (!n) return;
        auto it = owners.find(s.owner);
        if (it != owners.end()) count_reads(it->second, s.world, step_count(it->second, s.world, s.step), n);
    }
    // (under omu) the sweep: every thread's batch of the worlds in `worlds_mask` counted in its step, then their earlier
    // steps dropped but those a thread's read is in flight in (pinned). Each read's thread marks itself busy (seq_cst)
    // before it reads the world's step, and a step leaves the owner's count (frame_at) only after a turn stored a newer one,
    // so a sweep that finds a thread idle has its count already (its last read cleared busy after counting: release) or the
    // thread saw the newer step and counts there (Dekker on busy and the world's step: Codex R4-05)
    void settle_reads(uint32_t worlds_mask) {
        std::vector<std::tuple<KilnOwner, uint32_t, uint64_t>> pins;
        for (ReadSlot* s = g_read_slots.load(std::memory_order_acquire); s; s = s->next) {
            // idle with nothing waiting (most slots: a thread between reads, or one that ended): nothing to count or keep,
            // no lock (busy first, as below)
            if (!s->busy.load() && !s->reads.load(std::memory_order_acquire)) continue;
            std::lock_guard k(s->m);
            if (s->gate != id || !(worlds_mask & (1u << s->world))) continue;
            const bool busy = s->busy.load() != 0;  // before its reads are taken
            settle_slot(*s);
            if (busy) pins.emplace_back(s->owner, s->world, s->step);
        }
        if (!any_earlier) return;
        any_earlier = false;
        for (auto& [oid, o] : owners) {
            std::erase_if(o.frame_earlier, [&, oid = oid](const OwnerRec::EarlierStep& e) {
                if (!(worlds_mask & (1u << e.world))) return false;
                return std::find(pins.begin(), pins.end(), std::make_tuple(oid, e.world, e.step)) == pins.end();
            });
            any_earlier = any_earlier || !o.frame_earlier.empty();
        }
    }
    std::map<std::tuple<KilnOwner, std::string, std::string>, KilnOwner> foreign_owners;
    struct ModRow {
        std::string mod;
        uint32_t gen = 0;
        bool failed = false;
    };
    std::vector<ModRow> order;
    std::unordered_map<std::string, size_t> order_index;
    std::unordered_set<std::string> reloading;
    std::unordered_map<std::string, uint64_t> mod_seen_turn;

    // classify a core id (DESIGN 1.3, 3.3): kind, mod and label
    static void classify(OwnerRec& o) {
        const std::string& id = o.core_id;
        const size_t colon = id.find(':');
        const std::string prefix = colon == std::string::npos ? std::string() : lower(std::string_view(id).substr(0, colon));
        const std::string rest = colon == std::string::npos ? lower(id) : lower(std::string_view(id).substr(colon + 1));
        if (prefix == "mod") {
            o.kind = KILN_GATE_OWNER_MOD, o.mod = rest, o.label = rest;
        } else if (prefix == "native") {
            o.kind = KILN_GATE_OWNER_NATIVE, o.mod = rest, o.label = rest;
        } else if (prefix == "plugin" || prefix == "early") {
            o.kind = KILN_GATE_OWNER_PLUGIN, o.mod = rest, o.label = rest;
        } else if (prefix == "service") {
            std::string n = rest;
            if (n.rfind("kiln-", 0) == 0) n = n.substr(5);
            o.kind = KILN_GATE_OWNER_SERVICE, o.mod = "kiln." + n, o.label = "kiln." + n;
        } else if (!prefix.empty() && known_loader(prefix)) {
            o.kind = KILN_GATE_OWNER_HOSTED, o.mod = prefix + ":" + rest, o.label = o.mod;
        } else if (prefix.empty() && rest.rfind("kiln.", 0) == 0) {
            o.kind = KILN_GATE_OWNER_SERVICE, o.mod = rest, o.label = rest;
        } else {
            o.kind = KILN_GATE_OWNER_OTHER, o.mod = rest, o.label = id.empty() ? std::string("?") : lower(id);
        }
    }

    // the owner's record (made on first use); nullptr: owner 0 or not alive. Caller holds omu.
    OwnerRec* owner_locked(KilnOwner owner) {
        if (!owner) return nullptr;
        auto it = owners.find(owner);
        if (it != owners.end()) return &it->second;
        const std::string id = env.owner_id(env.user, owner);
        if (id.empty()) return nullptr;
        OwnerRec r;
        r.id = owner;
        r.core_id = id;
        classify(r);
        r.seen_turn = server_turn_no.load(std::memory_order_relaxed);
        auto seen = mod_seen_turn.find(r.mod);
        if (seen == mod_seen_turn.end() || seen->second < r.seen_turn) mod_seen_turn[r.mod] = r.seen_turn;
        return &owners.emplace(owner, std::move(r)).first->second;
    }

    uint32_t gen_locked(const OwnerRec& o) const {
        if (o.kind == KILN_GATE_OWNER_HOSTED) return 0;  // always (3.3 row 5)
        if (o.declared >= 0) return static_cast<uint32_t>(o.declared);
        if (o.kind == KILN_GATE_OWNER_SERVICE) return 1;  // Kiln's own instance writes (3.3 row 6)
        auto it = order_index.find(o.mod);
        if (it != order_index.end()) return order[it->second].gen;
        return 0;
    }

    struct OwnerSnap {
        KilnOwner id = 0;
        std::string mod, label;
        uint32_t gen = 0, kind = 0;
        size_t rank = 0;      // order index; unnamed: SIZE_MAX (then by mod id)
        bool revoked = true;
    };
    OwnerSnap snap(KilnOwner owner) {
        std::lock_guard l(omu);
        OwnerSnap s;
        s.id = owner;
        OwnerRec* o = owner_locked(owner);
        if (!o) return s;
        s.mod = o->mod, s.label = o->label, s.gen = gen_locked(*o), s.kind = o->kind, s.revoked = o->revoked;
        auto it = order_index.find(o->mod);
        s.rank = it == order_index.end() ? SIZE_MAX : it->second;
        return s;
    }
    size_t rank_of_mod(const std::string& mod) {
        std::lock_guard l(omu);
        auto it = order_index.find(mod);
        return it == order_index.end() ? SIZE_MAX : it->second;
    }
    // a live owner of a mod (not revoked, still alive in the core), 0: none. bugs-1206: when the Gate knows none, a live
    // core owner under the core id of one of the mod's earlier owners is its new instance too, met here for the first
    // time (a Greeneye generation that took over and never called the Gate: kiln-greeneye makes its owner "greeneye:<id>"
    // before it revokes the one it replaces). Never another mod's owner: the same core id classifies to the same mod.
    KilnOwner live_owner_of(const std::string& mod) {
        std::vector<KilnOwner> cands;
        std::vector<std::string> names;  // the mod's earlier owners' core ids (each once)
        {
            std::lock_guard l(omu);
            for (auto& [id, o] : owners) {
                if (o.mod != mod) continue;
                if (!o.revoked) cands.push_back(id);
                else if (env.owner_named && std::find(names.begin(), names.end(), o.core_id) == names.end())
                    names.push_back(o.core_id);
            }
        }
        for (KilnOwner c : cands)
            if (!env.owner_id(env.user, c).empty()) return c;
        for (const std::string& name : names) {
            const KilnOwner n = env.owner_named(env.user, name);
            if (!n) continue;
            std::lock_guard l(omu);
            const OwnerRec* o = owner_locked(n);  // introduced now (as its first Gate call would)
            if (o && !o->revoked && o->mod == mod) return n;
        }
        return 0;
    }

    // ---- entries ----
    enum class Op : uint8_t { Write, Hold, Release, SetRemoval, Txn, Note, Foreign, RemoveAbsent, Restore, Request,
                              RawNote, RawClosed,  // RawNote/RawClosed: G5a's note_raw / raw_closed
                              Rekey };             // review of G8p: an item a player carried away is back as another entity
    struct Entry {
        Op op = Op::Write;
        uint32_t kind = 0;   // write kind; hold kind; note kind
        uint32_t wop = 0;
        uint32_t removal = 0;
        uint32_t field = 0;
        uint32_t flags = 0;
        uint32_t cadence = 0;
        uint32_t txn_epoch = 0;  // the session in which a transaction member was staged
        KilnOwner owner = 0;
        uint64_t ticket = 0;
        uint64_t seq = 0;
        KilnGateKey key{};
        Value value{}, hi{};
        KilnHandle handle = 0;
        std::string json, source;
        std::shared_ptr<std::vector<Entry>> batch;
        size_t queue_slots() const { return batch ? std::max<size_t>(1, batch->size()) : 1; }
        std::shared_ptr<Record> rec;
        std::shared_ptr<RawNote> rn;  // Op::RawNote (G5a)
        std::string rawref;           // a raw write's ref as the caller named it ("sym:..."; "" for the address form)
        KilnGateKey to{};             // Op::Rekey: the key `key`'s cells move to
    };

    // ---- holds, journal, cells ----
    struct HoldRec {
        KilnHandle handle = 0;
        KilnOwner owner = 0;
        std::string mod, label, source;
        uint32_t gen = 0;
        size_t rank = SIZE_MAX;
        uint64_t seq = 0;
        uint32_t field = 0;
        KilnGateKey key{};
        uint32_t kind = 0;
        Value lo{}, hi{};
        uint32_t cadence = KILN_GATE_CADENCE_STEP;
        uint32_t removal = KILN_GATE_REMOVAL_REVERT;
        uint32_t flags = 0;
        uint64_t ticket = 0;
        bool armed = false, orphan = false, parked = false;
        uint64_t deadline = 0;
        Value before{};
        bool has_before = false;
        uint64_t armed_step = 0;
    };
    struct OwnerRow {
        KilnOwner owner = 0;
        std::string mod, label;
        uint32_t gen = 0;
        uint32_t kind = KILN_GATE_ONCE;
        uint32_t op = 0;
        Value value{}, before{}, after{};
        uint64_t step = 0, wall_us = 0, writes = 0;
        uint64_t last_order = 0;  // application order, including writes that share a step
        uint32_t removal = KILN_GATE_REMOVAL_REVERT;
        uint32_t flags = 0;
        bool orphan = false;
        // INT3 (D11): its mod was removed while the key was away (a character not in game): orphaned with kInfTurn (one of
        // W.waiting), reverted when the key names its thing again (expire_orphans), dropped when it names nothing then
        bool away = false;
        uint64_t deadline = 0;
        std::string source;
        // a list row (kRowList) of a field saved with the world: the list before the owner's first op and after its last
        // (the binder's read_json text, a JSON array; "" when it has none), for the gate/ bundles (G1b)
        std::string before_json, after_json;
    };
    struct EffectPending;
    // Opted-in fields only: what the receipts say about the value beneath the holds (ai.target 3d). Queued applications
    // are checked before their receipts arrive, so a check can read the holds' own reassertion; only a receipt's before
    // shows a game change beneath them. Receipts reconcile in application-revision order.
    struct EffectTruth {
        uint64_t revision = 0;         // the newest application whose receipt reconciled the value beneath
        uint64_t unheld_revision = 0;  // unheld was last set, other than carried over, by this revision (or just before it)
        Value after{}, base{};         // what that application left in the field; the value beneath after it
        bool known = false;
    };
    struct Ev {
        uint64_t step = 0, effect_revision = 0;
        uint32_t kind = 0;
        std::string who;
        Value before{}, after{};
    };
    struct Cell {
        CellKey key;
        KilnGateKey gkey{};
        bool journal = false;
        uint64_t effect_revision = 0;  // opted-in applications only (never a scalar equality test)
        std::weak_ptr<EffectPending> pending_effect;  // only outstanding owned applications retain rollback context
        EffectTruth truth;
        Value base{}, last{};
        bool has_last = false;
        uint64_t since = 0, touched = 0;
        std::vector<OwnerRow> rows;
        std::array<Ev, 8> ring{};
        uint8_t ring_n = 0, ring_pos = 0;
        uint64_t game_count = 0, game_step = 0;
        Value game_last{};
        std::string game_who;
        bool compacted = false;
        std::vector<HoldRec*> holds;
        bool inline_armed = false;
        Value inline_lo{}, inline_hi{};
        uint64_t checked_step = 0;
        bool dirty = false, in_rr = false, recompose = false;
        Value left{};
        bool has_left = false;
        // the value beneath the holds when Kiln last composed the cell (left = the holds over it); held_made: the holds
        // changed it (left is theirs). A hold that goes is recomposed away over unheld, never over its own result
        Value unheld{};
        bool has_unheld = false, held_made = false;
        Value published{};
        bool has_published = false;
        // INT3: the game keeps kept_value when Kiln asks `asked` (its own bounds: a binder's CLAMPED, at once or later through
        // complete()). That value is what Kiln left, never a game change, and nothing is sent again while the holds ask it
        Value asked{}, kept_value{};
        bool has_kept = false;
        uint64_t kept_step = 0;  // review of INT3a: the step the game kept it (asked again kKeptRetrySteps later)
        std::vector<HoldView> view;
        // Nonzero while this PRE STEP cell contributes its last check to the world's lag histogram.
        uint64_t lag_step = 0;
        uint64_t lag(uint64_t step) const { return lag_step && step > lag_step ? step - lag_step : 0; }
        bool has_step_hold() const {
            return std::any_of(holds.begin(), holds.end(), [](const HoldRec* h) {
                return h->armed && !h->parked && h->cadence == KILN_GATE_CADENCE_STEP;
            });
        }
    };
    // Keep the approximate journal charge at its pre-owned-effects value. Application revisions are bookkeeping,
    // not additional journal data; charging them would evict unflagged fields earlier under the same byte budget.
    static constexpr size_t kCellJournalBytes = sizeof(Cell) - sizeof(Cell::effect_revision) - sizeof(Cell::pending_effect) -
                                                sizeof(Cell::truth) -
                                                std::tuple_size_v<decltype(Cell::ring)> * sizeof(Ev::effect_revision);
    struct RawRow {
        uintptr_t address = 0;
        size_t n = 0;
        KilnOwner owner = 0;
        std::string mod, label, source, covered, outcome;
        uint32_t gen = 0, cls = 0, kind = 0, removal = KILN_GATE_REMOVAL_REVERT;
        std::string before, after;  // bytes
        KilnHandle patch = 0;
        uint64_t step = 0;
        bool orphan = false, closed = false;
        uint64_t deadline = 0;
        std::string ref;     // the caller's form ("sym:<name>+0x18:4"); "": the address form (G5a)
        bool noted = false;  // note_raw: applied by the back-end itself, which also says when a patch is restored
        uint64_t writes = 1; // noted writes of one owner to one place coalesced into this row (G5a)
        uint64_t seq = 0;    // INT3: its place in W.raw (rows are appended in seq order; W.raw_at indexes them)
    };
    struct Removed {
        std::string mod, ref, outcome, who;
        uint64_t step = 0;
        uint64_t ticket = 0;  // a revert its binder answers later (PENDING): complete(ticket) gives the outcome (review-gate-g12)
    };
    struct SameTurn {
        std::string ref, winner, loser;
        Value won{}, lost{};
        uint64_t step = 0;
    };

    struct Fin {
        uint64_t ticket = 0;
        uint32_t outcome = 0, flags = 0;
        bool has_before = false, has_after = false;
        Value before{}, after{};
        std::string reason, ref;
    };
    struct W1 {  // one ONCE write of a cell in compose_cell
        Entry* e;
        const OwnerSnap* op;
        Value v{};
        Value below{};  // the value beneath it in the turn's order (the earlier writes' result): its revert target
        bool ok = false;
        const OwnerSnap& o() const { return *op; }
    };
    struct Group {
        std::vector<Entry> entries;
        bool cell = true;
    };
    struct CkLess {
        bool operator()(const CellKey& a, const CellKey& b) const {
            return std::tie(a.field, a.kind, a.a, a.b) < std::tie(b.field, b.kind, b.a, b.b);
        }
    };

    struct World {
        uint32_t kind = 0;
        std::mutex qmu;
        std::vector<Entry> incoming;
        std::unordered_map<KilnOwner, uint32_t> incoming_by_owner;  // bounded submissions in this intake
        std::atomic<size_t> queued{0};
        std::recursive_mutex tmx;
        std::deque<Group> groups;  // queued work not yet run, in order (carried across turns past the budget)
        uint64_t group_base = 0;   // the id of groups.front()
        std::unordered_map<CellKey, uint64_t, CellKeyHash> group_of;  // a cell's open group (its id)
        std::unordered_map<KilnOwner, OwnerSnap> snaps;         // this turn's owner snapshots
        std::mutex pmu;  // published values (any-thread read)
        std::unordered_map<CellKey, Value, CellKeyHash> published;
        std::unordered_map<CellKey, Cell, CellKeyHash> cells;
        std::unordered_map<KilnHandle, std::unique_ptr<HoldRec>> holds;
        std::vector<CellKey> rr;
        size_t rr_pos = 0;
        std::map<uint64_t, size_t> lag_steps;  // last checked step -> number of PRE STEP cells
        std::vector<RawRow> raw;
        // INT3 (review-g5b): the raw rows by start address (seq), so a noted write finds its place's newest open row without
        // looking at every row (~500 noted writes a step were O(n^2)). A closed row's entry goes when it is next looked at,
        // a trimmed row's at its trim; raw_span is the longest row indexed (how far before a place a covering row starts)
        uint64_t raw_seq = 0;
        std::multimap<uintptr_t, uint64_t> raw_at;
        size_t raw_span = 0;
        std::deque<Removed> removed;
        std::deque<SameTurn> same_turn;
        std::vector<Record> parked_records;
        std::vector<std::string> unmatched;
        std::atomic<uint64_t> step{0}, turn_no{0};  // written by the turn, read anywhere
        uint64_t session = 0;
        uint32_t txn_epoch = 0;  // changed with tmx and xmu held, read under either
        bool txn_stopped = false;  // under xmu
        uint64_t turn_wall = 0;  // the clock at the turn's start (journal wall times)
        std::atomic<uint64_t> frame_reads{0}, frame_over{0};  // the world thread's lease counters (status reads them)
        std::atomic<uint64_t> serial{0};
        std::atomic<uint64_t> seq{0};
        // the world's session is ending (a server stop: session_ending): the mods' revokes from now are the session's end,
        // not their removal (D11): their rows and holds wait as they are (kInfTurn) for the final save, which stages them
        std::atomic<bool> ending{false};
        std::vector<KilnOwner> revokes;  // under vmu
        std::vector<uint64_t> finished;  // tickets this turn (notices)
        std::vector<Fin> fins;    // results to store (flush_results)
        std::vector<Entry*> scratch_writes;  // compose_cell's
        std::vector<W1> scratch_ws;
        // A backend can finish on another thread, or inline, before its write returns PENDING.
        std::atomic<uint64_t> binding_ticket{0};
        std::optional<KilnGateResult> early_completion;  // protected by rmu
        bool batching = false;           // inside a turn: results and published values wait for its end
        std::vector<std::pair<CellKey, Value>> pubs;  // published values to store (flush_published)
        size_t journal_cells = 0, journal_bytes = 0, orphans = 0;
        uint64_t row_order = 0;
        uint64_t effect_revision = 0;  // monotonic across cell removal and world reuse
        size_t waiting = 0;  // of the orphans: restored rows waiting for their mod's live owner (kInfTurn)
        Stats stats;
        // the world thread's own hold work (each world's turn runs on its own thread: a hosting client's server world
        // and client world at the same time): CHANGE-cadence cells to re-check, AFTER_PROGRAMS cells per binder kind
        std::vector<CellKey> dirty;
        std::unordered_map<uint32_t, std::set<CellKey, CkLess>> after_programs;  // kind index -> cells
        std::unordered_map<std::string, uint64_t> action_counts;  // "<registry>.<field>\x1f<mod>"
        std::unordered_map<std::string, uint64_t> refusal_counts; // "<mod>\x1f<token>\x1f<space>"
        std::unordered_set<std::string> logged;
    };
    World worlds[KILN_WORLD_KINDS];
    std::atomic<uint64_t> server_turn_no{0};

    // Owned callbacks can finish later with a different actual before/after. Only this application revision may
    // reconcile the cell; causal row orders also prevent a receipt changing a newer write of the same mod.
    struct EffectPending {
        uint64_t session = 0, revision = 0, prior_revision = 0;
        std::shared_ptr<EffectPending> previous;
        std::optional<KilnGateResult> receipt;
        uint32_t event = 0, flags = 0;
        bool private_ticket = false, base_from_receipt = false, journal_base = false;
        bool has_base = false;
        Value base{}, asked{};
        struct Row {
            std::string mod;
            uint64_t order = 0;
            bool before = false, after = false;
            std::optional<OwnerRow> prior;
        };
        std::vector<Row> rows, failed_rows;
        std::vector<KilnHandle> holds;
        std::string terminal;
        // Failed applications undo only their own optimistic scalar publication, never a newer revision.
        Value prior_last{}, prior_left{}, prior_unheld{}, prior_published{};
        bool had_last = false, had_left = false, had_unheld = false, had_published = false, prior_held = false;
        // ai.target 3d: a hold-composed application (no ONCE write in it): its base is the game's value beneath the
        // holds, which only its receipt shows; `base` is what the dispatch assumed. prior_mark: truth.unheld_revision
        // before this dispatch (the value beneath it carried over). Its receipt's result is kept for a rollback's replay.
        bool reconcile = false, folded = false, fold_changed = false;
        uint64_t prior_mark = 0;
        Value fold_base{};
    };

    // ---- results ----
    struct Slot {
        KilnGateResult r{};
        KilnGateKey key{};  // with r.field: the ref a notice prints (made at delivery)
        KilnOwner owner = 0;
        uint64_t created = 0;
        uint32_t reads = 0;
        std::shared_ptr<EffectPending> effect;  // leader only; absent for all existing fields
        std::vector<uint64_t> followers;  // other tickets waiting for this same binder write
        std::string ref;
        uint32_t world = 0;
    };
    std::mutex rmu;
    std::unordered_map<uint64_t, Slot> results;
    std::deque<std::pair<uint64_t, uint64_t>> result_order;  // (ticket, created), in creation order: pruning is FIFO
    // Snapshot aborted members under rmu so delivery survives pruning and callers consuming their cached results.
    std::deque<Slot> txn_drop_notices[KILN_WORLD_KINDS];
    std::atomic<uint64_t> next_ticket{1};
    std::atomic<uint64_t> next_handle{1};

    // ---- hold handles (any-thread checks for release) ----
    struct HoldHandle {
        uint32_t world = 0;
        KilnOwner owner = 0;
        std::string mod;
        uint32_t field = 0;  // the hold's cell: a release queued before its hold armed groups with it (per-field FIFO)
        KilnGateKey key{};
    };
    std::mutex hmu;
    std::unordered_map<KilnHandle, HoldHandle> hold_handles;
    std::unordered_map<std::string, uint32_t> holds_per_mod;
    uint32_t holds_world[KILN_WORLD_KINDS] = {};

    // ---- transactions ----
    struct Txn {
        KilnOwner owner = 0;
        std::vector<Entry> writes;
        std::string refusal;  // first member already refused at the call
        uint32_t refusal_world = KILN_WORLD_SERVER;
        uint32_t staged_worlds = 0;
    };
    std::mutex xmu;
    std::unordered_map<uint64_t, Txn> txns;
    std::atomic<uint32_t> txn_epoch{0};  // advances under xmu, sampled before resolving a member's target

    // ---- subscriptions ----
    struct Sub {
        KilnHandle h = 0;
        KilnOwner owner = 0;
        uint32_t mask = 0;
        KilnGateNoticeFn fn = nullptr;
        void* user = nullptr;
        CallbackState calls{};
    };
    std::mutex smu;
    std::vector<std::shared_ptr<Sub>> subs;

    // ---- events ----
    struct EventAgg {
        uint64_t writes = 0, overridden = 0;
        std::string overridden_by;
        uint64_t last_step = 0;
    };
    std::mutex emu;
    std::map<std::pair<uint32_t, std::string>, EventAgg> events;  // (field, mod) -> counts
    struct EventLast {
        const void* context = nullptr;
        uint64_t dispatch = 0;  // the binder's dispatch serial (KilnGateResult.ticket of a BIND_EVENT answer; 0: none)
        std::string mod;
    };
    std::unordered_map<uint32_t, EventLast> event_last;  // field -> the last write (one cast: same context, same dispatch)

    // ---- revokes ----
    std::mutex vmu;

    // ---- multiplayer ----
    RequestSink request_sink = nullptr;
    void* request_user = nullptr;
    std::mutex nmu;

    // ======================================================================================================== kinds ==

    // field handle -> (kind, field) under kmu (shared); false: no such field
    bool field_of(uint32_t handle, Kind** k, FieldInfo** f) {
        if (!handle || handle > fields.size()) return false;
        FieldInfo& fi = fields[handle - 1];
        if (fi.kind >= kinds.size()) return false;
        *f = &fi;
        *k = kinds[fi.kind].get();
        return true;
    }

    // ---- aliases (lane G8, appended): a field of one kind that is another kind's field under another key ----
    // playerState[c:<character>].attributes.stamina is creatureState[<the character's entity>].attributes.stamina while the
    // character is in game: one cell, one stack (holds compose, the journal and Conflicts list every owner of either ref).
    // The alias's handle and refs are redirected at each call that names a cell (write, hold, read, read_json,
    // journal_json, set_removal; a request is a write); the turn, holds, the journal and the save see the target only.
    struct Alias {
        std::string target_registry, target_field;  // "creatureState", "attributes.stamina"
        KilnGateAliasKeyFn map = nullptr;
        void* user = nullptr;
    };
    std::unordered_map<uint32_t, Alias> aliases;  // the alias field's handle -> its target (kmu)
    // claims (lane G8, appended): "<registry>.<field>" of another kind -> the claiming field (its keys that map are its)
    struct Claim {
        uint32_t field = 0;   // the claiming field's handle
        KilnOwner service = 0;
        KilnGateAliasKeyFn map = nullptr;
        void* user = nullptr;
    };
    std::unordered_map<std::string, Claim> claims;  // (kmu)

    // a claimed key: *field / *key become the claiming field's; true when redirected (claim_service: the claiming owner)
    bool claim_redirect(uint32_t* field, KilnGateKey* key, KilnOwner* claim_service = nullptr) {
        Claim cl;
        Kind* claiming;  // Kind descriptors have stable storage even after removal
        {
            std::shared_lock l(kmu);
            if (claims.empty() || !key || key->kind == KILN_GATE_KEY_NONE) return false;
            Kind* k;
            FieldInfo* f;
            if (!field_of(*field, &k, &f) || !k->alive) return false;
            auto it = claims.find(k->registry + "." + f->name);
            if (it == claims.end()) return false;
            cl = it->second;
            Kind* tk;
            FieldInfo* tf;
            // a claiming kind whose binder faulted (its key map, say) claims nothing: its keys keep their own cells. Nor does a
            // claiming field that is not mapped on this build (unproven, removed: it refuses writes): the claimed field's own
            // cell serves its keys until a proof maps it (set_mapping), then the claim applies
            if (!field_of(cl.field, &tk, &tf) || !tk->alive || tk->failed || tf->desc.mapping != 0 /* KILN_REGISTRY_MAPPED */) return false;
            claiming = tk;
        }
        char text[160] = {};
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!guarded(*claiming, [&] { rc = cl.map(cl.user, key, text, sizeof text, &len); }) || rc != KILN_OK || len >= sizeof text) return false;
        KilnGateKey out{sizeof(KilnGateKey), 0, 0, 0};
        std::string why;
        if (key_of(*claiming, std::string_view(text, len), &out, &why) != KILN_OK) return false;
        out.size = sizeof(KilnGateKey);
        *field = cl.field;
        *key = out;
        if (claim_service) *claim_service = cl.service;
        return true;
    }

    // true: `field` is no alias, or it was redirected to the target's handle and key; false: an alias that has no cell
    // now (why: gate:unmapped, the target kind is not here; gate:no_key, the key names nothing of the target now)
    bool alias_redirect(uint32_t* field, KilnGateKey* key, std::string* why) {
        claim_redirect(field, key);
        Alias a;
        std::string name;
        uint32_t target = 0;
        Kind* source;
        Kind* target_kind = nullptr;
        {
            std::shared_lock l(kmu);
            if (aliases.empty()) return true;
            auto it = aliases.find(*field);
            if (it == aliases.end()) return true;
            Kind* k;
            FieldInfo* f;
            if (!field_of(*field, &k, &f) || !k->alive) {
                *why = "gate:unmapped: no field with handle " + std::to_string(*field);
                return false;
            }
            a = it->second;
            name = k->registry + "." + f->name;
            source = k;
            auto t = kind_by_name.find(a.target_registry);
            if (t != kind_by_name.end() && kinds[t->second]->alive) {
                Kind& tk = *kinds[t->second];
                for (uint32_t i = 0; i < tk.count; ++i)
                    if (fields[tk.first - 1 + i].name == a.target_field) target = tk.first + i;
                target_kind = &tk;
            }
        }
        if (!target) {
            *why = "gate:unmapped: " + name + " is " + a.target_registry + "." + a.target_field + ", which is not in this Kiln";
            return false;
        }
        if (!key || key->kind == KILN_GATE_KEY_NONE) {
            *why = "gate:no_key: " + name + " needs a key";
            return false;
        }
        char text[160] = {};
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!guarded(*source, [&] { rc = a.map(a.user, key, text, sizeof text, &len); })) rc = KILN_ERR_INTERNAL;
        if (rc == KILN_OK && len >= sizeof text) rc = KILN_ERR_INTERNAL;
        if (rc != KILN_OK) {
            *why = "gate:no_key: " + ref_text(*field, *key) + " names no " + a.target_registry + " key now (" +
                   (rc == KILN_ERR_NOT_FOUND ? "not in game" : "the alias's key map failed") + ")";
            return false;
        }
        KilnGateKey out{sizeof(KilnGateKey), 0, 0, 0};
        std::string kwhy;
        if (key_of(*target_kind, std::string_view(text, len), &out, &kwhy) != KILN_OK) {
            *why = "gate:no_key: " + ref_text(*field, *key) + " is " + a.target_registry + "[" + std::string(text, len) +
                   "], which " + a.target_registry + " does not know (" + kwhy + ")";
            return false;
        }
        out.size = sizeof(KilnGateKey);
        *field = target;
        *key = out;
        return true;
    }

    void add_builtin_raw() {
        auto k = std::make_unique<Kind>();
        k->registry = "raw";
        k->desc.size = sizeof(KilnGateKindDesc);
        k->desc.space = KILN_GATE_SPACE_RAW;
        k->desc.key_kind = KILN_GATE_KEY_RAW;
        k->desc.world_kind = KILN_WORLD_SERVER;
        k->desc.side = KILN_SIDE_SERVER;
        k->desc.hold_point = KILN_GATE_POINT_PRE;
        k->builtin_raw = true;
        k->first = static_cast<uint32_t>(fields.size()) + 1;
        k->count = 1;
        FieldInfo fi;
        fi.name = "bytes";
        fi.desc.type = KILN_REGISTRY_TYPE_LIST_BYTES;
        fi.desc.applies = 1;
        fi.desc.mapping = 0;
        fi.desc.min = 1, fi.desc.max = 0;
        fi.kind = static_cast<uint32_t>(kinds.size());
        fi.index = 0;
        fields.push_back(fi);
        raw_field = k->first;
        kind_by_name["raw"] = static_cast<uint32_t>(kinds.size());
        kinds.push_back(std::move(k));
        raw_kind = static_cast<uint32_t>(kinds.size());
    }
    static constexpr uint32_t KILN_REGISTRY_TYPE_LIST_BYTES = 6;

    // the world a raw entry runs in: the server world where one runs in this process, else the client world
    uint32_t raw_world() {
        return env.has_world(env.user, KILN_WORLD_SERVER) || env.side(env.user) == KILN_SIDE_SERVER ? KILN_WORLD_SERVER
                                                                                                   : KILN_WORLD_CLIENT;
    }
    uint32_t world_of(const Kind& k) { return k.builtin_raw ? raw_world() : std::min<uint32_t>(k.desc.world_kind, 2); }

    // ============================================================================================ results + notices ==

    uint64_t new_ticket(KilnOwner owner, uint32_t field, uint32_t world, uint32_t flags = 0, const KilnGateKey* key = nullptr) {
        const uint64_t created = env.now_us(env.user);
        std::lock_guard l(rmu);
        return new_ticket_locked(owner, field, world, flags, key, created);
    }
    uint64_t new_ticket_locked(KilnOwner owner, uint32_t field, uint32_t world, uint32_t flags, const KilnGateKey* key,
                               uint64_t created) {
        const uint64_t t = next_ticket.fetch_add(1, std::memory_order_relaxed);
        Slot s;
        if (key) s.key = *key;
        s.r.size = sizeof(KilnGateResult);
        s.r.outcome = KILN_GATE_QUEUED;
        s.r.ticket = t;
        s.r.field = field;
        s.r.flags = flags;
        s.owner = owner;
        s.created = created;
        s.world = world;
        results.emplace(t, std::move(s));
        result_order.emplace_back(t, created);
        return t;
    }

    // a ticket's result is known: stored, counted, and (when finished) handed to the notices of its world's next delivery
    // a ticket's result is known. Inside a turn the results are stored once at its end (one lock for the turn, flush_results),
    // elsewhere at once; either way counted, and handed to the notices of the world's next delivery
    void finish(uint32_t world, uint64_t ticket, uint32_t outcome, const Value* before, const Value* after,
                std::string_view reason, uint32_t flags_or = 0, std::string ref = std::string()) {
        if (!ticket) return;
        World& W = worlds[world];
        Fin f;
        f.ticket = ticket, f.outcome = outcome, f.flags = flags_or;
        if (before) f.before = *before, f.has_before = true;
        if (after) f.after = *after, f.has_after = true;
        f.reason.assign(reason);
        f.ref = std::move(ref);
        switch (outcome) {
        case KILN_GATE_APPLIED: ++W.stats.applied; break;
        case KILN_GATE_CLAMPED: ++W.stats.clamped; break;
        case KILN_GATE_REFUSED: ++W.stats.refused; break;
        case KILN_GATE_DROPPED: ++W.stats.dropped; break;
        default: break;
        }
        W.finished.push_back(ticket);
        W.fins.push_back(std::move(f));
        if (!W.batching) flush_results(W);
    }
    void flush_results(World& W) {
        if (W.fins.empty()) return;
        {
            std::lock_guard l(rmu);
            for (Fin& f : W.fins) {
                auto it = results.find(f.ticket);
                if (it == results.end()) continue;
                KilnGateResult& r = it->second.r;
                r.outcome = f.outcome;
                r.step = W.step;
                r.flags |= f.flags;
                if (f.has_before) r.before = f.before;
                if (f.has_after) r.after = f.after;
                set_reason(r.reason, f.reason);
                if (!f.ref.empty()) it->second.ref = std::move(f.ref);
            }
        }
        W.fins.clear();
    }

    // results are kept 10 minutes or until read twice (DESIGN 1.5), and at most cfg.results_max finished ones: the oldest
    // go first. Open ones are never dropped: a QUEUED one waits in a queue or a transaction (both bounded); a PENDING one
    // whose binder never answered within the keep time becomes UNCERTAIN (then kept as a finished one). Cost: the expired
    // front of the creation order only.
    void prune_results(World& W, uint64_t now) {
        std::lock_guard l(rmu);
        size_t budget = 4096 + results.size() / 8;  // a bounded amount of work per turn
        while (!result_order.empty() && budget--) {
            const auto [t, created] = result_order.front();
            auto it = results.find(t);
            if (it == results.end()) { result_order.pop_front(); continue; }  // read twice already
            const bool expired = now - created > cfg.result_keep_us;
            const bool over = results.size() > cfg.results_max;
            if (!expired && !over) break;
            bool open = it->second.r.outcome == KILN_GATE_QUEUED || it->second.r.outcome == KILN_GATE_PENDING;
            result_order.pop_front();
            if (it->second.r.outcome == KILN_GATE_PENDING && expired) {
                it->second.r.outcome = KILN_GATE_UNCERTAIN;
                set_reason(it->second.r.reason, "gate:no_binder: the binder never said what became of the write");
                if (it->second.world == W.kind) W.finished.push_back(t);  // its notice (another world's: no notice)
                open = true;  // kept as a finished result from now
            }
            if (open) result_order.emplace_back(t, now);  // still waiting: looked at again later
            else results.erase(it);
        }
    }

    // a finished ticket for the world's next delivery (outside its turn; W.tmx held). A world that does not run in this
    // process never delivers (a joined client's server world, a dedicated server's client world): its list keeps the
    // newest per_world_queue only (the results stay readable through result())
    void notice_later(World& W, uint64_t ticket) {
        W.finished.push_back(ticket);
        if (W.finished.size() > cfg.per_world_queue && !env.has_world(env.user, W.kind))
            W.finished.erase(W.finished.begin(), W.finished.begin() + static_cast<std::ptrdiff_t>(W.finished.size() - cfg.per_world_queue));
    }

    void drop_transaction_writes(const Txn& txn, std::string_view reason) {
        std::lock_guard l(rmu);
        for (const Entry& e : txn.writes) {
            auto it = results.find(e.ticket);
            if (it == results.end()) continue;
            Slot& slot = it->second;
            slot.r.outcome = KILN_GATE_DROPPED;
            set_reason(slot.r.reason, reason);
            auto& notices = txn_drop_notices[slot.world];
            notices.push_back(slot);
            if (notices.size() > cfg.per_world_queue && !env.has_world(env.user, slot.world)) notices.pop_front();
        }
    }

    // Both the world turn lock and the transaction lock are held across the session boundary.
    void end_transaction_session(World& W) {
        W.txn_epoch = txn_epoch.fetch_add(1, std::memory_order_relaxed) + 1;
        const uint32_t world = 1u << W.kind;
        for (auto it = txns.begin(); it != txns.end();) {
            if (it->second.staged_worlds & world) {
                drop_transaction_writes(it->second, "gate:stale_key: the world stopped");
                it = txns.erase(it);
            } else {
                ++it;
            }
        }
    }

    void prune_subs() {
        std::lock_guard l(smu);
        std::erase_if(subs, [](const auto& sub) { return sub->calls.retired(); });
    }

    void deliver(const std::vector<uint64_t>& done, const std::vector<Slot>& dropped) {
        if (done.empty() && dropped.empty()) return;
        std::vector<std::shared_ptr<Sub>> s;
        {
            std::lock_guard l(smu);
            s = subs;
        }
        if (s.empty()) return;
        auto notify = [&](const Slot& slot) {
            const KilnGateResult& r = slot.r;
            std::string formatted;
            std::string_view ref = slot.ref;
            if (ref.empty() && r.field) {
                formatted = ref_text(r.field, slot.key);
                ref = formatted;
            }
            for (const auto& sub : s) {
                if (!(sub->mask & (1u << r.outcome))) continue;
                if (!(sub->mask & KILN_GATE_NOTICE_ALL_OWNERS) && sub->owner != slot.owner) continue;
                {
                    CallbackState::Call call(sub->calls);
                    if (!call.owner) continue;
                    struct Call {
                        const Sub* sub;
                        const KilnGateResult* r;
                        KilnStr ref;
                    } c{sub.get(), &r, KilnStr{ref.data(), ref.size()}};
                    if (!env.guard(env.user, [](void* p) {
                            auto* x = static_cast<Call*>(p);
                            x->sub->fn(x->r, x->ref, x->sub->user);
                        }, &c)) {
                        sub->calls.close();
                        log(KILN_LOG_ERROR, "gate: a notice subscriber faulted and was removed");
                    }
                }
                if (sub->calls.retired()) prune_subs();
            }
        };
        for (const uint64_t t : done) {
            Slot slot;
            {
                std::lock_guard l(rmu);
                auto it = results.find(t);
                if (it == results.end()) continue;
                slot = it->second;
            }
            notify(slot);
        }
        for (const Slot& slot : dropped) notify(slot);
    }

    void log(int level, const std::string& text) { env.log(env.user, level, text.c_str()); }

    // each distinct (owner, token, space) once per world to kiln.log (DESIGN 1.10)
    void note_refusal(World& W, const std::string& mod, std::string_view reason, uint32_t space) {
        const size_t colon2 = reason.find(':', reason.find(':') + 1);
        const std::string token(reason.substr(0, colon2 == std::string_view::npos ? reason.size() : colon2));
        const std::string k = mod + "\x1f" + token + "\x1f" + space_name(space);
        ++W.refusal_counts[k];
        if (W.logged.insert(k).second)
            log(KILN_LOG_WARN, "gate: " + (mod.empty() ? std::string("?") : mod) + ": " + std::string(reason));
    }

    // ============================================================================================ refs and keys ==

    std::string key_text(Kind& k, const KilnGateKey& key) {
        const auto& d = k.desc;
        if (k.builtin_raw) {
            char b[64];
            std::snprintf(b, sizeof b, "addr:0x%llx:%llu", static_cast<unsigned long long>(key.a),
                          static_cast<unsigned long long>(key.b));
            return b;
        }
        if (key.kind == KILN_GATE_KEY_ID || key.kind == KILN_GATE_KEY_ASSET) {
            std::string t = interned_text(key.a);
            if (!t.empty()) return t;
        }
        if (key.kind == KILN_GATE_KEY_WORLD) return "world";
        if (key.kind == KILN_GATE_KEY_EVENT) return "event";
        if (d.format_key) {
            char buf[256];
            size_t len = 0;
            KilnResult rc = KILN_ERR_INTERNAL;
            if (guarded(k, [&] { rc = d.format_key(d.user, &key, buf, sizeof buf, &len); }) && rc == KILN_OK)
                return std::string(buf, std::min(len, sizeof buf - 1));
        }
        char b[80];
        std::snprintf(b, sizeof b, "%u:%llu.%llu", key.kind, static_cast<unsigned long long>(key.a),
                      static_cast<unsigned long long>(key.b));
        return b;
    }
    std::string ref_text(uint32_t field, const KilnGateKey& key) {
        Kind* k;
        FieldInfo* f;
        {
            std::shared_lock l(kmu);
            if (!field_of(field, &k, &f)) return "?";
        }
        if (k->builtin_raw) return "raw[" + key_text(*k, key) + "]";
        return k->registry + "[" + key_text(*k, key) + "]." + f->name;
    }

    // "registry[key].field", "registry.field", "raw[...]"; text parts out
    static bool split_ref(std::string_view ref, std::string_view* reg, std::string_view* key, std::string_view* field,
                          bool* has_key) {
        *has_key = false;
        const size_t lb = ref.find('[');
        if (lb == std::string_view::npos) {
            const size_t dot = ref.find('.');
            if (dot == std::string_view::npos || dot == 0 || dot + 1 >= ref.size()) return false;
            *reg = ref.substr(0, dot), *field = ref.substr(dot + 1);
            return true;
        }
        *reg = ref.substr(0, lb);
        if (reg->empty()) return false;
        if (*reg == "raw") {
            const size_t rb = ref.rfind(']');
            if (rb == std::string_view::npos || rb < lb) return false;
            *key = ref.substr(lb + 1, rb - lb - 1);
            *field = ref.substr(rb + 1);
            if (!field->empty() && *field != ".bytes") return false;
            *field = "bytes";
            *has_key = true;
            return true;
        }
        const size_t rb = ref.find(']', lb);
        if (rb == std::string_view::npos) return false;
        *key = ref.substr(lb + 1, rb - lb - 1);
        *has_key = true;
        if (rb + 1 >= ref.size() || ref[rb + 1] != '.' || rb + 2 >= ref.size()) return false;
        *field = ref.substr(rb + 2);
        return true;
    }

    // "addr:0x...:n" (n decimal or 0x); false when malformed
    static bool parse_addr(std::string_view s, uintptr_t* a, size_t* n) {
        if (s.rfind("addr:", 0) != 0) return false;
        s.remove_prefix(5);
        const size_t c = s.rfind(':');
        if (c == std::string_view::npos || c == 0) return false;
        const std::string as(s.substr(0, c)), ns(s.substr(c + 1));
        char* e = nullptr;
        const unsigned long long av = std::strtoull(as.c_str(), &e, 0);
        if (!e || *e || av == 0) return false;
        const unsigned long long nv = std::strtoull(ns.c_str(), &e, 0);
        if (!e || *e || nv == 0 || nv > 4096) return false;
        *a = static_cast<uintptr_t>(av);
        *n = static_cast<size_t>(nv);
        return true;
    }

    KilnResult raw_key(std::string_view inner, KilnGateKey* key, std::string* why) {
        uintptr_t a = 0;
        size_t n = 0;
        if (inner.rfind("addr:", 0) == 0) {
            if (!parse_addr(inner, &a, &n)) {
                *why = "gate:unmapped: a raw address ref is addr:0x<address>:<bytes> (1..4096 bytes)";
                return KILN_ERR_INVALID_ARGUMENT;
            }
        } else if (inner.rfind("sym:", 0) == 0 || inner.rfind("game:", 0) == 0) {
            KilnGateRawBackend b{};
            {
                std::shared_lock l(kmu);
                if (!have_raw) {
                    *why = "gate:no_binder: the Native tier's back-end is not running";
                    return KILN_ERR_UNAVAILABLE;
                }
                b = raw;
            }
            if (!b.resolve || b.resolve(b.user, KilnStr{inner.data(), inner.size()}, &a, &n) != KILN_OK || !a || !n) {
                *why = "gate:unmapped: " + std::string(inner) + " does not resolve on this game build";
                return KILN_ERR_NOT_FOUND;
            }
        } else {
            *why = "gate:unmapped: a raw ref is raw[addr:...], raw[sym:...] or raw[game:...]";
            return KILN_ERR_INVALID_ARGUMENT;
        }
        key->size = sizeof(KilnGateKey);
        key->kind = KILN_GATE_KEY_RAW;
        key->a = a;
        key->b = n;
        return KILN_OK;
    }

    // G5a: a raw ref's caller-named form for the report ("sym:<name>+0x18:4", "game:<view>/<id>/<path>"); "" for the address
    // form, which the report prints from the address itself
    static std::string raw_ref_named(std::string_view r) {
        if (r.rfind("raw[", 0) == 0 && r.size() > 5 && r.back() == ']') r = r.substr(4, r.size() - 5);
        if (r.rfind("sym:", 0) == 0 || r.rfind("game:", 0) == 0) return std::string(r.substr(0, 512));
        return {};
    }
    static std::string raw_addr_text(uintptr_t a, size_t n) {
        char b[64];
        std::snprintf(b, sizeof b, "addr:0x%llx:%llu", static_cast<unsigned long long>(a), static_cast<unsigned long long>(n));
        return b;
    }
    // a raw row as reports name it: the caller's form, else its address
    static std::string raw_text(const RawRow& r) { return r.ref.empty() ? raw_addr_text(r.address, r.n) : r.ref; }

    // why this process cannot write the field ("" when it can); request_ok: a client may send it as a request
    std::string side_reason(const Kind& k, const FieldInfo& f, bool* request_ok) {
        *request_ok = false;
        const uint32_t side = env.side(env.user);
        const bool client_kind = k.desc.side == KILN_SIDE_CLIENT || (f.desc.flags & KILN_GATE_F_CLIENT_OWNED);
        if (client_kind && side == KILN_SIDE_SERVER) return "gate:client_owned: a client-only value (" + k.registry + ")";
        if (!client_kind && !k.builtin_raw && side == KILN_SIDE_CLIENT && k.desc.world_kind == KILN_WORLD_SERVER &&
            !env.has_world(env.user, KILN_WORLD_SERVER)) {
            *request_ok = true;
            return "gate:server_owned: the server owns " + k.registry + " (a client sends a request)";
        }
        return {};
    }

    std::string mapping_reason(const FieldInfo& f) {
        static const char* const tok[] = {"", "gate:unmapped", "gate:unproven", "gate:removed"};
        if (f.desc.mapping == 0) return {};
        const uint32_t m = f.desc.mapping < 4 ? f.desc.mapping : 1;
        return std::string(tok[m]) + ": " + (f.reason.empty() ? f.name + " is not mapped on this game build" : f.reason);
    }

    KilnResult resolve(KilnStr ref, KilnGateField* out, KilnGateKey* key_out) {
        if (!out || out->size < sizeof(KilnGateField) || !readable(ref) || ref.len == 0) return KILN_ERR_INVALID_ARGUMENT;
        const uint32_t size = out->size;
        std::memset(out, 0, sizeof(KilnGateField));
        out->size = sizeof(KilnGateField);
        (void)size;
        std::string_view reg, key, field;
        bool has_key = false;
        if (!split_ref(sv(ref), &reg, &key, &field, &has_key)) {
            set_reason(out->reason, "gate:unmapped: not a field ref (registry[key].field)");
            return KILN_ERR_INVALID_ARGUMENT;
        }
        uint32_t handle = 0;
        Kind* kind;
        {
            std::shared_lock l(kmu);
            auto it = kind_by_name.find(std::string(reg));
            if (it == kind_by_name.end() || !kinds[it->second]->alive) {
                set_reason(out->reason, "gate:unmapped: no registry " + std::string(reg));
                return KILN_ERR_NOT_FOUND;
            }
            Kind& k = *kinds[it->second];
            for (uint32_t i = 0; i < k.count; ++i)
                if (fields[k.first - 1 + i].name == field) handle = k.first + i;
            if (!handle) {
                set_reason(out->reason, "gate:unmapped: " + std::string(reg) + " has no field " + std::string(field));
                return KILN_ERR_NOT_FOUND;
            }
            kind = &k;
            fill_field(k, fields[handle - 1], handle, out);
        }
        if (has_key && key_out) {
            std::string why;
            const KilnResult rc = key_of(*kind, key, key_out, &why);
            if (rc != KILN_OK) {
                set_reason(out->reason, why);
                return rc;
            }
        } else if (key_out) {
            *key_out = KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_NONE, 0, 0};
        }
        return KILN_OK;
    }

    void fill_field(const Kind& k, const FieldInfo& f, uint32_t handle, KilnGateField* out) {
        out->id = handle;
        out->space = k.desc.space;
        out->type = f.desc.type;
        out->applies = f.desc.applies ? f.desc.applies : 1;
        out->holds = (k.desc.flags & KILN_GATE_KIND_LAYERED) ? 0 : f.desc.holds;
        out->cadence = f.desc.cadence ? f.desc.cadence : static_cast<uint32_t>(KILN_GATE_CADENCE_STEP);
        out->flags = (f.desc.flags & ~(KILN_GATE_FIELD_TRANSACTIONAL | KILN_GATE_FIELD_READ_REPLICA |
                                      KILN_GATE_FIELD_SET_ONLY | KILN_GATE_FIELD_OWNED_EFFECTS)) |
                     ((k.desc.flags & KILN_GATE_KIND_LAYERED) ? KILN_GATE_F_LAYERED : 0) |
                     (k.desc.side == KILN_SIDE_CLIENT ? KILN_GATE_F_CLIENT_OWNED : 0) |
                     (f.desc.save == KILN_GATE_SAVE_WORLD && !(k.desc.flags & KILN_GATE_KIND_NO_SAVE) &&
                              k.desc.space == KILN_GATE_SPACE_INST
                          ? KILN_GATE_F_SAVED
                          : 0);
        out->side = k.desc.side;
        out->mapping = f.desc.mapping;
        out->world_kind = k.desc.world_kind;
        out->key_kind = k.desc.key_kind;
        std::string why = k.failed ? "gate:no_binder: the binder of " + k.registry + " faulted" : mapping_reason(f);
        if (why.empty() && (f.desc.flags & KILN_GATE_F_READ_ONLY)) why = "gate:read_only: " + f.name + " cannot be written";
        if (why.empty()) {
            bool req = false;
            why = side_reason(k, f, &req);
        }
        set_reason(out->reason, why);
    }

    KilnResult key_of(Kind& k, std::string_view text, KilnGateKey* out, std::string* why) {
        *out = KilnGateKey{sizeof(KilnGateKey), k.desc.key_kind, 0, 0};
        if (k.builtin_raw) return raw_key(text, out, why);
        if (k.desc.key_kind == KILN_GATE_KEY_WORLD && (text == "world" || text.empty())) return KILN_OK;
        if (k.desc.key_kind == KILN_GATE_KEY_EVENT) return KILN_OK;
        if (k.desc.resolve_key) {
            KilnResult rc = KILN_ERR_INTERNAL;
            if (!guarded(k, [&] { rc = k.desc.resolve_key(k.desc.user, KilnStr{text.data(), text.size()}, out); })) {
                *why = "gate:no_binder: " + k.registry + " is unavailable";
                return KILN_ERR_UNAVAILABLE;
            }
            // review of G8p: an item by its saved instance record (i:<record id>, GateKey.ItemRecord), which no binder reads:
            // the saves' live key of the item that carries it now (gate_host.h set_record_keys), on the world's thread
            if (rc != KILN_OK && k.desc.key_kind == KILN_GATE_KEY_ITEM && text.rfind("i:", 0) == 0)
                if (const RecordKeyFn fn = g_record_keys.load(std::memory_order_acquire)) {
                    if (!env.on_world_thread(env.user, world_of(k))) {
                        *why = "gate:wrong_thread: an item named by its record (" + std::string(text) + ") is looked up on the " +
                               k.registry + " world's thread only";
                        return KILN_ERR_NOT_FOUND;
                    }
                    KilnGateKey live{sizeof(KilnGateKey), KILN_GATE_KEY_NONE, 0, 0};
                    std::string because;
                    if (fn(k.registry, text, &live, &because) && live.kind == k.desc.key_kind) {
                        *out = KilnGateKey{sizeof(KilnGateKey), live.kind, live.a, live.b};
                        return KILN_OK;
                    }
                    *why = because.empty() ? "gate:no_key: no item carries the record " + std::string(text) : because;
                    return KILN_ERR_NOT_FOUND;
                }
            if (rc != KILN_OK) {
                *why = "gate:no_key: " + k.registry + " has no " + std::string(text);
                return rc == KILN_ERR_INVALID_ARGUMENT ? rc : KILN_ERR_NOT_FOUND;
            }
            out->size = sizeof(KilnGateKey);
            return KILN_OK;
        }
        if (k.desc.key_kind == KILN_GATE_KEY_ID || k.desc.key_kind == KILN_GATE_KEY_ASSET) {
            if (text.empty()) {
                *why = "gate:no_key: an empty id";
                return KILN_ERR_INVALID_ARGUMENT;
            }
            out->a = intern(text);
            return KILN_OK;
        }
        *why = "gate:no_key: " + k.registry + " cannot read the key " + std::string(text);
        return KILN_ERR_INVALID_ARGUMENT;
    }

    // a write's field and key from its handle or text ref; why set on failure (a refusal, not an argument error)
    bool target(uint32_t field_in, KilnStr ref, const KilnGateKey* key_in, uint32_t* field, KilnGateKey* key,
                std::string* why) {
        if (field_in) {
            {
                std::shared_lock l(kmu);
                Kind* k;
                FieldInfo* f;
                if (!field_of(field_in, &k, &f) || !k->alive) {
                    *why = "gate:unmapped: no field with handle " + std::to_string(field_in);
                    return false;
                }
            }
            // the redirect takes kmu itself and calls the binders' key maps under the fault guard (whose fault path takes
            // kmu exclusively): never under this lock (a recursive shared lock, or a self-deadlock at a map's fault)
            *field = field_in;
            *key = key_in ? *key_in : KilnGateKey{sizeof(KilnGateKey), 0, 0, 0};
            key->size = sizeof(KilnGateKey);
            if (alias_redirect(field, key, why)) return true;
            *field = 0;  // an alias with no cell now: no field (the caller refuses with why)
            return false;
        }
        KilnGateField f{};
        f.size = sizeof f;
        const KilnResult rc = resolve(ref, &f, key);
        if (rc != KILN_OK || !f.id) {
            *why = f.reason[0] ? f.reason : "gate:unmapped: not a field ref";
            return false;
        }
        *field = f.id;
        if (alias_redirect(field, key, why)) return true;
        *field = 0;
        return false;
    }

    // ================================================================================================ enqueue ==

    World& world_for_field(uint32_t field) {
        std::shared_lock l(kmu);
        Kind* k;
        FieldInfo* f;
        if (!field_of(field, &k, &f)) return worlds[KILN_WORLD_SERVER];
        return worlds[world_of(*k)];
    }

    // KILN_OK, or BUFFER_TOO_SMALL when a bound is reached (the entry is not taken). `world_bound`: an unbounded entry that
    // still takes room in the world's queue (a legacy note: no per-owner bound), checked and reserved under qmu like a bounded one
    KilnResult push(World& W, Entry&& e, bool bounded, uint64_t* txn_ticket = nullptr, bool world_bound = false) {
        const size_t slots = e.queue_slots();
        const uint64_t created = txn_ticket ? env.now_us(env.user) : 0;
        std::unique_lock results_lock(rmu, std::defer_lock);
        if (txn_ticket) results_lock.lock();  // create a parent ticket only after admission, with qmu still a leaf
        std::lock_guard qlock(W.qmu);
        if (bounded) {
            if (slots > cfg.per_world_queue || W.queued.load(std::memory_order_relaxed) > cfg.per_world_queue - slots ||
                slots > cfg.per_owner_turn)
                return KILN_ERR_BUFFER_TOO_SMALL;
            uint32_t& used = W.incoming_by_owner[e.owner];
            if (used > cfg.per_owner_turn - slots) return KILN_ERR_BUFFER_TOO_SMALL;
            used += static_cast<uint32_t>(slots);
        } else if (world_bound && (slots > cfg.per_world_queue || W.queued.load(std::memory_order_relaxed) > cfg.per_world_queue - slots)) {
            return KILN_ERR_BUFFER_TOO_SMALL;
        }
        if (txn_ticket) *txn_ticket = e.ticket = new_ticket_locked(e.owner, 0, W.kind, KILN_GATE_RESULT_TXN, nullptr, created);
        e.seq = W.seq.fetch_add(1, std::memory_order_relaxed) + 1;
        W.incoming.push_back(std::move(e));
        W.queued.fetch_add(slots, std::memory_order_relaxed);
        return KILN_OK;
    }

    // owner checks every mutating call shares: 0 = ok, else the KilnResult
    KilnResult owner_ok(KilnOwner owner) {
        if (!owner) return KILN_ERR_INVALID_ARGUMENT;
        std::lock_guard l(omu);
        OwnerRec* o = owner_locked(owner);
        if (!o || o->revoked) return KILN_ERR_REVOKED;
        return KILN_OK;
    }

    KilnResult write(KilnOwner owner, const KilnGateWrite* w, uint64_t* ticket, bool as_request, std::string_view src_override) {
        if (!w || w->size < sizeof(KilnGateWrite) || !ticket || !readable(w->ref) || !readable(w->json) ||
            !readable(w->source))
            return KILN_ERR_INVALID_ARGUMENT;
        if (w->kind < KILN_GATE_ONCE || w->kind > KILN_GATE_RAW_PATCH || w->op > KILN_GATE_OP_MUL ||
            w->removal > KILN_GATE_REMOVAL_KEEP || w->json.len > cfg.max_json)
            return KILN_ERR_INVALID_ARGUMENT;
        const uint32_t submission_epoch = w->txn ? txn_epoch.load(std::memory_order_relaxed) : 0;
        if (const KilnResult rc = owner_ok(owner)) return rc;
        *ticket = 0;
        uint32_t field = 0;
        KilnGateKey key{};
        std::string why;
        const bool found = target(w->field, w->ref, &w->key, &field, &key, &why);
        if (!found && (w->kind == KILN_GATE_RAW_WRITE || w->kind == KILN_GATE_RAW_PATCH) && w->field == 0) {
            // a bare "addr:..."/"sym:..." ref for raw writes
            std::string_view r = sv(w->ref);
            if (r.rfind("addr:", 0) == 0 || r.rfind("sym:", 0) == 0 || r.rfind("game:", 0) == 0) {
                why.clear();
                if (raw_key(r, &key, &why) == KILN_OK) field = raw_field;
            }
        }
        const uint32_t wk = field ? world_index(field) : static_cast<uint32_t>(KILN_WORLD_SERVER);
        Entry e;
        e.op = Op::Write;
        e.kind = w->kind, e.wop = w->op, e.removal = w->removal ? w->removal : static_cast<uint32_t>(KILN_GATE_REMOVAL_REVERT);
        e.field = field, e.flags = w->flags, e.owner = owner, e.key = key, e.value = w->value;
        e.json.assign(sv(w->json));
        e.source = src_override.empty() ? std::string(sv(w->source)) : std::string(src_override);
        if (field && field == raw_field && !w->field) e.rawref = raw_ref_named(sv(w->ref));
        // ---- refusals known now: a REFUSED ticket, never an error code ----
        bool request_ok = false;
        uint32_t space = 0;
        if (field) precheck(e, &why, &request_ok, &space);
        else if (why.empty()) why = "gate:unmapped: no such field";
        if (w->txn) {
            std::lock_guard l(xmu);
            auto it = txns.find(w->txn);
            if (it == txns.end() || it->second.owner != owner) return KILN_ERR_NOT_FOUND;
            Txn& txn = it->second;
            const World& W = worlds[wk];
            if (field && (W.txn_stopped || submission_epoch < W.txn_epoch)) {
                drop_transaction_writes(txn, "gate:stale_key: the world stopped");
                txns.erase(it);
                return KILN_ERR_NOT_FOUND;
            }
            if (why.empty()) {
                if (txn.writes.size() >= cfg.per_owner_turn) return KILN_ERR_BUFFER_TOO_SMALL;
                e.ticket = new_ticket(owner, field, wk, 0, &key);
                *ticket = e.ticket;
                e.txn_epoch = W.txn_epoch;
                txn.staged_worlds |= 1u << wk;
                txn.writes.push_back(std::move(e));
                return KILN_OK;
            }
            if (request_ok) why = "gate:txn: a transaction cannot include a request to another world";
            if (txn.refusal.empty()) {
                txn.refusal = why;
                txn.refusal_world = request_ok ? static_cast<uint32_t>(KILN_WORLD_CLIENT) : wk;
            }
        } else if (!why.empty() && request_ok && !as_request) {
            return send_request(owner, *w, field, key, ticket);
        }
        if (!why.empty()) {
            const uint32_t world = request_ok ? static_cast<uint32_t>(KILN_WORLD_CLIENT) : wk;
            *ticket = new_ticket(owner, field, world);
            refuse_now(world, *ticket, owner, why, space, field ? ref_text(field, key) : std::string());
            return KILN_OK;
        }
        // NOW: raw data writes only, on the world's thread
        if ((w->flags & KILN_GATE_NOW) && w->kind == KILN_GATE_RAW_WRITE) {
            if (!env.on_world_thread(env.user, wk)) {
                const uint64_t t = new_ticket(owner, field, wk);
                *ticket = t;
                refuse_now(wk, t, owner, "gate:wrong_thread: a NOW raw write runs on the world's thread", space);
                return KILN_OK;
            }
            e.ticket = new_ticket(owner, field, wk);
            *ticket = e.ticket;
            World& W = worlds[wk];
            std::lock_guard tl(W.tmx);
            ++t_in_turn;
            process_raw(W, e);
            --t_in_turn;
            return KILN_OK;
        }
        // patches apply now (code), on the caller's thread: the back-end holds them
        if (w->kind == KILN_GATE_RAW_PATCH) {
            e.ticket = new_ticket(owner, field, wk);
            *ticket = e.ticket;
            World& W = worlds[wk];
            std::lock_guard tl(W.tmx);
            ++t_in_turn;
            process_raw(W, e);
            --t_in_turn;
            return KILN_OK;
        }
        e.ticket = new_ticket(owner, field, wk, 0, &key);
        const uint64_t t = e.ticket;
        if (const KilnResult rc = push(worlds[wk], std::move(e), true)) {
            std::lock_guard l(rmu);
            results.erase(t);
            return rc;
        }
        *ticket = t;
        return KILN_OK;
    }

    uint32_t world_index(uint32_t field) {
        std::shared_lock l(kmu);
        Kind* k;
        FieldInfo* f;
        if (!field_of(field, &k, &f)) return KILN_WORLD_SERVER;
        return world_of(*k);
    }

    // a ticket refused at the call (no turn): finished now; its notice goes out with the world's next turn
    void refuse_now(uint32_t wk, uint64_t t, KilnOwner owner, std::string_view reason, uint32_t space,
                    std::string ref = std::string()) {
        const OwnerSnap o = snap(owner);
        {
            std::lock_guard l(rmu);
            auto it = results.find(t);
            if (it != results.end()) {
                it->second.r.outcome = KILN_GATE_REFUSED;
                set_reason(it->second.r.reason, reason);
                it->second.ref = std::move(ref);
            }
        }
        World& W = worlds[wk];
        std::lock_guard tl(W.tmx);  // the turn's counters and its notice list are the turn's
        ++W.stats.refused;
        notice_later(W, t);
        note_refusal(W, o.mod, reason, space);
    }

    // checks of a write that need no game memory: mapping, read-only, side, kind vs field, type, range of a SET
    void precheck(const Entry& e, std::string* reason, bool* request_ok, uint32_t* space) {
        std::shared_lock l(kmu);
        Kind* k;
        FieldInfo* f;
        if (!field_of(e.field, &k, &f) || !k->alive) {
            *reason = "gate:unmapped: no such field";
            return;
        }
        *space = k->desc.space;
        if (k->failed) { *reason = "gate:no_binder: the binder of " + k->registry + " faulted"; return; }
        if (!k->builtin_raw) {
            if (std::string m = mapping_reason(*f); !m.empty()) { *reason = m; return; }
        }
        const bool raw_kind_write = e.kind == KILN_GATE_RAW_WRITE || e.kind == KILN_GATE_RAW_PATCH;
        if (k->builtin_raw != raw_kind_write) {
            *reason = raw_kind_write ? "gate:raw_covered:" + k->registry + "." + f->name +
                                           ": a raw write names a raw ref; this field takes ONCE writes"
                                     : "gate:read_only: raw entries take RAW_WRITE or RAW_PATCH";
            return;
        }
        if (k->desc.space == KILN_GATE_SPACE_EVENT) {
            *reason = "gate:wrong_thread: event fields are written from inside the event's dispatch (event_write)";
            return;
        }
        const bool action_field = (f->desc.flags & KILN_GATE_F_ACTION) != 0;
        if (action_field != (e.kind == KILN_GATE_ACTION)) {
            *reason = action_field ? "gate:read_only: " + f->name + " is an action (KILN_GATE_ACTION)"
                                   : "gate:read_only: " + f->name + " is not an action";
            return;
        }
        std::string side = side_reason(*k, *f, request_ok);
        if ((f->desc.flags & KILN_GATE_F_READ_ONLY) && (side.empty() || *request_ok)) {
            *request_ok = false;  // a read-only field cannot become a request
            *reason = "gate:read_only: " + f->name + " cannot be written";
            return;
        }
        if (!side.empty()) { *reason = std::move(side); return; }
        // INT3: an action of a client world asked while none runs (the main menu) is refused now, never queued for the next
        // world (it would run there, in another session: review-gate-g15)
        if (action_field && !k->builtin_raw && world_of(*k) != KILN_WORLD_SERVER && !env.has_world(env.user, world_of(*k))) {
            *reason = "gate:no_world: " + k->registry + "." + f->name + " acts in a game world and none runs now (the main menu); ask again in one";
            return;
        }
        if (k->builtin_raw || action_field) return;
        if (e.key.kind != k->desc.key_kind && !(k->desc.key_kind == KILN_GATE_KEY_WORLD && e.key.kind == KILN_GATE_KEY_NONE)) {
            *reason = "gate:no_key: " + k->registry + " is keyed by key kind " + std::to_string(k->desc.key_kind);
            return;
        }
        if (f->desc.flags & KILN_GATE_F_LIST) {
            if (e.json.empty()) *reason = "gate:not_exact: a list field takes list ops in json";
            return;
        }
        if (k->desc.flags & KILN_GATE_KIND_LAYERED) return;  // the binder's layer semantics decide
        if ((f->desc.flags & KILN_GATE_FIELD_SET_ONLY) && e.wop != KILN_GATE_OP_SET) {
            *reason = "gate:not_exact: " + f->name + " takes SET only";
            return;
        }
        if (e.wop != KILN_GATE_OP_SET) {
            const uint32_t t = cv_of(f->desc.type);
            if (t != KILN_CV_INT && t != KILN_CV_FLOAT) { *reason = "gate:not_exact: add and mul take number fields"; return; }
            if (!numeric(e.value.type)) { *reason = "gate:not_exact: add and mul take a number"; return; }
            return;
        }
        Value v{};
        std::string why;
        if (!normalize(e.value, f->desc.type, &v, &why)) { *reason = why; return; }
        if (f->desc.min <= f->desc.max && numeric(v.type) && (as_d(v) < f->desc.min || as_d(v) > f->desc.max)) {
            *reason = "gate:range: " + f->name + " takes " + vtext(vflt(f->desc.min)) + ".." + vtext(vflt(f->desc.max));
            return;
        }
    }

    KilnResult send_request(KilnOwner owner, const KilnGateWrite& w, uint32_t field, const KilnGateKey& key,
                            uint64_t* ticket) {
        RequestSink fn;
        void* user;
        {
            std::lock_guard l(nmu);
            fn = request_sink, user = request_user;
        }
        const uint32_t wk = KILN_WORLD_CLIENT;
        const uint64_t t = new_ticket(owner, field, wk, KILN_GATE_RESULT_REQUEST);
        *ticket = t;
        const std::string ref = ref_text(field, key);
        if (!fn) {
            refuse_now(wk, t, owner, "gate:server_owned: the server owns this value and no request channel runs", 0, ref);
            return KILN_OK;
        }
        KilnGateWrite copy = w;
        copy.field = field;
        copy.key = key;
        if (fn(owner, copy, ref, t, user) != KILN_OK)
            refuse_now(wk, t, owner, "gate:server_owned: the request could not be sent", 0, ref);
        return KILN_OK;
    }

    KilnResult hold(KilnOwner owner, const KilnGateHold* h, KilnHandle* out, uint64_t* ticket) {
        if (!h || h->size < sizeof(KilnGateHold) || !out || !readable(h->ref) || !readable(h->source)) return KILN_ERR_INVALID_ARGUMENT;
        if (h->kind < KILN_GATE_PIN || h->kind > KILN_GATE_RANGE || h->removal > KILN_GATE_REMOVAL_KEEP ||
            h->cadence > KILN_GATE_CADENCE_INLINE)
            return KILN_ERR_INVALID_ARGUMENT;
        if (const KilnResult rc = owner_ok(owner)) return rc;
        *out = 0;
        if (ticket) *ticket = 0;
        uint32_t field = 0;
        KilnGateKey key{};
        std::string why;
        if (!target(h->field, h->ref, &h->key, &field, &key, &why)) {
            if (ticket) {
                *ticket = new_ticket(owner, 0, KILN_WORLD_SERVER, KILN_GATE_RESULT_HOLD);
                refuse_now(KILN_WORLD_SERVER, *ticket, owner, why, 0);
            }
            return KILN_ERR_NOT_FOUND;
        }
        // checks known now
        std::string reason;
        uint32_t wk = KILN_WORLD_SERVER, space = 0;
        Value lo{}, hi{};
        {
            std::shared_lock l(kmu);
            Kind* k;
            FieldInfo* f;
            field_of(field, &k, &f);
            wk = world_of(*k);
            space = k->desc.space;
            bool req = false;
            if (k->failed) reason = "gate:no_binder: the binder of " + k->registry + " faulted";
            else if ((k->desc.flags & KILN_GATE_KIND_LAYERED) || k->desc.space == KILN_GATE_SPACE_DEF)
                reason = "gate:use_a_layer: a definitions field takes a registry layer, not a hold";
            else if (k->builtin_raw || k->desc.space == KILN_GATE_SPACE_EVENT || (f->desc.flags & KILN_GATE_F_ACTION))
                reason = "gate:no_hold: " + k->registry + " takes no hold";
            else if (std::string m = mapping_reason(*f); !m.empty()) reason = m;
            else if (f->desc.flags & KILN_GATE_F_READ_ONLY) reason = "gate:read_only: " + f->name + " cannot be held";
            else if (!(f->desc.holds & (1u << h->kind)))
                reason = std::string("gate:no_hold: ") + f->name + " takes no " + hold_name(h->kind) + " hold";
            else if (std::string s = side_reason(*k, *f, &req); !s.empty()) reason = s;
            else {
                const uint32_t def = f->desc.cadence ? f->desc.cadence : static_cast<uint32_t>(KILN_GATE_CADENCE_STEP);
                const uint32_t want = h->cadence ? h->cadence : def;
                if (want != def && want != KILN_GATE_CADENCE_STEP)
                    reason = "gate:no_hold: " + f->name + " has no such cadence (STEP, or its own)";
                std::string w2;
                if (reason.empty() && (h->kind == KILN_GATE_PIN || h->kind == KILN_GATE_MIN || h->kind == KILN_GATE_RANGE) &&
                    !normalize(h->lo, f->desc.type, &lo, &w2))
                    reason = w2;
                if (reason.empty() && (h->kind == KILN_GATE_MAX || h->kind == KILN_GATE_RANGE) &&
                    !normalize(h->hi, f->desc.type, &hi, &w2))
                    reason = w2;
                if (reason.empty() && h->kind == KILN_GATE_RANGE && numeric(lo.type) && as_d(lo) > as_d(hi))
                    reason = "gate:range: a range hold needs lo <= hi";
                if (reason.empty() && h->kind != KILN_GATE_PIN && cv_of(f->desc.type) == KILN_CV_GUID)
                    reason = "gate:no_hold: an id field takes a pin only";
                if (reason.empty() && f->desc.min <= f->desc.max) {
                    const auto out_of = [&](const Value& v) { return numeric(v.type) && (as_d(v) < f->desc.min || as_d(v) > f->desc.max); };
                    if (((h->kind == KILN_GATE_PIN || h->kind == KILN_GATE_MIN || h->kind == KILN_GATE_RANGE) && out_of(lo)) ||
                        ((h->kind == KILN_GATE_MAX || h->kind == KILN_GATE_RANGE) && out_of(hi)))
                        reason = "gate:range: " + f->name + " takes " + vtext(vflt(f->desc.min)) + ".." + vtext(vflt(f->desc.max));
                }
            }
            if (reason.empty() && key.kind != k->desc.key_kind &&
                !(k->desc.key_kind == KILN_GATE_KEY_WORLD && key.kind == KILN_GATE_KEY_NONE))
                reason = "gate:no_key: " + k->registry + " is keyed by key kind " + std::to_string(k->desc.key_kind);
        }
        if (!reason.empty()) {
            if (ticket) {
                *ticket = new_ticket(owner, field, wk, KILN_GATE_RESULT_HOLD);
                refuse_now(wk, *ticket, owner, reason, space, ref_text(field, key));
            }
            return reason.rfind("gate:server_owned", 0) == 0 || reason.rfind("gate:client_owned", 0) == 0 ||
                           reason.rfind("gate:use_a_layer", 0) == 0 || reason.rfind("gate:no_hold", 0) == 0 ||
                           reason.rfind("gate:read_only", 0) == 0 || reason.rfind("gate:unmapped", 0) == 0 ||
                           reason.rfind("gate:unproven", 0) == 0 || reason.rfind("gate:removed", 0) == 0 ||
                           reason.rfind("gate:no_binder", 0) == 0
                       ? KILN_ERR_UNAVAILABLE
                       : KILN_ERR_INVALID_ARGUMENT;
        }
        const OwnerSnap o = snap(owner);
        const KilnHandle handle = next_handle.fetch_add(1, std::memory_order_relaxed);
        {
            std::unique_lock l(hmu);
            if (holds_world[wk] >= cfg.holds_per_world || holds_per_mod[o.mod] >= cfg.holds_per_owner) {
                l.unlock();  // refusing the ticket takes the world turn lock; release takes these locks in reverse
                if (ticket) {
                    *ticket = new_ticket(owner, field, wk, KILN_GATE_RESULT_HOLD);
                    refuse_now(wk, *ticket, owner, "gate:hold_limit: too many holds", space);
                }
                return KILN_ERR_BUFFER_TOO_SMALL;
            }
            hold_handles[handle] = HoldHandle{wk, owner, o.mod, field, key};
            ++holds_world[wk];
            ++holds_per_mod[o.mod];
        }
        Entry e;
        e.op = Op::Hold;
        e.kind = h->kind;
        e.field = field;
        e.key = key;
        e.owner = owner;
        e.value = lo;
        e.hi = hi;
        e.removal = h->removal ? h->removal : static_cast<uint32_t>(KILN_GATE_REMOVAL_REVERT);
        e.cadence = h->cadence;
        e.flags = h->flags;
        e.handle = handle;
        e.source.assign(sv(h->source));
        e.ticket = new_ticket(owner, field, wk, KILN_GATE_RESULT_HOLD, &key);
        const uint64_t t = e.ticket;
        if (push(worlds[wk], std::move(e), true) != KILN_OK) {
            std::lock_guard l(hmu);
            hold_handles.erase(handle);
            --holds_world[wk];
            --holds_per_mod[o.mod];
            std::lock_guard l2(rmu);
            results.erase(t);
            return KILN_ERR_BUFFER_TOO_SMALL;
        }
        *out = handle;
        if (ticket) *ticket = t;
        return KILN_OK;
    }

    KilnResult release(KilnOwner owner, KilnHandle h, uint32_t removal) {
        if (!owner || !h || removal > KILN_GATE_REMOVAL_KEEP) return KILN_ERR_INVALID_ARGUMENT;
        if (const KilnResult rc = owner_ok(owner)) return rc;
        const OwnerSnap o = snap(owner);
        uint32_t wk;
        {
            std::lock_guard l(hmu);
            auto it = hold_handles.find(h);
            if (it == hold_handles.end() || it->second.mod != o.mod) return KILN_ERR_NOT_FOUND;
            wk = it->second.world;
        }
        Entry e;
        e.op = Op::Release;
        e.owner = owner;
        e.handle = h;
        e.removal = removal;
        return push(worlds[wk], std::move(e), false);
    }

    KilnResult set_removal(KilnOwner owner, uint32_t field, const KilnGateKey* key, uint32_t removal) {
        if (!owner || !field || !key || removal > KILN_GATE_REMOVAL_KEEP) return KILN_ERR_INVALID_ARGUMENT;
        if (const KilnResult rc = owner_ok(owner)) return rc;
        {
            std::shared_lock l(kmu);
            Kind* k;
            FieldInfo* f;
            if (!field_of(field, &k, &f)) return KILN_ERR_NOT_FOUND;
        }
        KilnGateKey cell = *key;
        std::string why;
        if (!alias_redirect(&field, &cell, &why)) return KILN_ERR_NOT_FOUND;
        Entry e;
        e.op = Op::SetRemoval;
        e.owner = owner;
        e.field = field;
        e.key = cell;
        e.key.size = sizeof(KilnGateKey);
        e.removal = removal ? removal : static_cast<uint32_t>(KILN_GATE_REMOVAL_REVERT);
        return push(world_for_field(field), std::move(e), false);
    }

    // ================================================================================================== the turn ==

    // an owner's snapshot for the rest of this turn (the turn's thread; cleared at each turn's start)
    const OwnerSnap& tsnap(World& W, KilnOwner owner) {
        auto it = W.snaps.find(owner);
        if (it != W.snaps.end()) return it->second;
        return W.snaps.emplace(owner, snap(owner)).first->second;
    }

    // ---- grouping: one group per (field, key) in first-appearance order. Actions, layered, list and raw writes and
    // transactions keep their own place (a transaction is a barrier for the cells it touches: a later write of one of
    // them starts a new group after it). Groups a turn's budget did not reach stay, in order, for the next turn: new
    // entries of their cell join them (per-field FIFO), and nothing already grouped is looked at again.
    void add_to_groups(World& W, Entry&& e) {
        auto own_group = [&](Entry&& x, bool cell) {
            Group g;
            g.cell = cell;
            g.entries.push_back(std::move(x));
            W.groups.push_back(std::move(g));
            return W.group_base + W.groups.size() - 1;
        };
        if (e.op == Op::Txn) {
            for (const Entry& b : *e.batch) W.group_of.erase(cell_of(b.field, b.key));
            own_group(std::move(e), false);
            return;
        }
        if (e.op == Op::RawNote || e.op == Op::RawClosed || e.op == Op::Rekey) {  // G5a: raw rows are no cells; a rekey moves cells
            own_group(std::move(e), false);
            return;
        }
        CellKey ck{};
        bool have_cell = true;
        if (e.op == Op::Release) {
            have_cell = cell_of_hold(W, e.handle, &ck);  // a release finds its hold's cell at the turn
        } else {
            ck = cell_of(e.field, e.key);
            if (e.op == Op::Write) {
                std::shared_lock l(kmu);
                Kind* k;
                FieldInfo* f;
                const bool own = !field_of(e.field, &k, &f) || e.kind != KILN_GATE_ONCE ||
                                 (k->desc.flags & KILN_GATE_KIND_LAYERED) || k->builtin_raw || (f->desc.flags & KILN_GATE_F_LIST);
                if (own) {
                    l.unlock();
                    W.group_of.erase(ck);  // later ONCE writes of the cell come after this one
                    own_group(std::move(e), false);
                    return;
                }
            }
        }
        if (have_cell) {
            auto it = W.group_of.find(ck);
            if (it != W.group_of.end() && it->second >= W.group_base) {
                W.groups[it->second - W.group_base].entries.push_back(std::move(e));
                return;
            }
        }
        const uint64_t id = own_group(std::move(e), true);
        if (have_cell) W.group_of[ck] = id;
    }

    void turn(uint32_t wk, uint64_t step) {
        if (wk >= KILN_WORLD_KINDS) return;
        World& W = worlds[wk];
        std::unique_lock tl(W.tmx);
        ++t_in_turn;
        const uint64_t t0 = env.now_us(env.user);
        W.turn_wall = t0;
        W.batching = true;
        W.step = step;
        {
            // the world's step moved on: every thread's raw_read batch of the steps before counted in its own (Codex R4-05)
            std::lock_guard l(omu);
            settle_reads(1u << wk);
        }
        ++W.turn_no;
        W.snaps.clear();
        if (wk == KILN_WORLD_SERVER) server_turn_no.store(W.turn_no, std::memory_order_relaxed);
        ++W.stats.turns;
        size_t applied0 = W.stats.applied + W.stats.clamped;
        process_revokes(W);
        std::vector<Entry> in;
        {
            std::lock_guard l(W.qmu);
            in.swap(W.incoming);
            W.incoming_by_owner.clear();
        }
        for (Entry& e : in) add_to_groups(W, std::move(e));
        const uint64_t budget = cfg.turn_budget_us[wk];
        size_t done = 0, consumed = 0;
        while (!W.groups.empty()) {
            if (done > 0 && env.now_us(env.user) - t0 > budget) break;
            Group g = std::move(W.groups.front());
            W.groups.pop_front();
            // A transaction occupies its own group. All other entries cost one slot.
            consumed += g.entries.size() - 1 + g.entries.front().queue_slots();
            const uint64_t id = W.group_base++;
            if (g.cell && !g.entries.empty()) {
                CellKey ck{};
                const Entry& f = g.entries.front();
                if (f.op == Op::Release ? cell_of_hold(W, f.handle, &ck) : (ck = cell_of(f.field, f.key), true)) {
                    auto it = W.group_of.find(ck);
                    if (it != W.group_of.end() && it->second == id) W.group_of.erase(it);
                }
            }
            // entries of owners revoked since they were queued are DROPPED
            g.entries.erase(std::remove_if(g.entries.begin(), g.entries.end(), [&](Entry& e) { return dropped_for_revoke(W, e); }),
                            g.entries.end());
            run_group(W, g);
            ++done;
        }
        if (W.groups.empty()) W.group_of.clear();
        W.queued.fetch_sub(consumed, std::memory_order_relaxed);
        const uint64_t t1 = env.now_us(env.user);
        hold_phase(W, step, KILN_GATE_POINT_PRE, 0);
        const uint64_t t2 = env.now_us(env.user);
        expire_orphans(W);
        prune_results(W, t2);
        W.stats.turn_us_last = static_cast<uint32_t>(std::min<uint64_t>(t2 - t0, UINT32_MAX));
        W.stats.turn_us_max = std::max(W.stats.turn_us_max, W.stats.turn_us_last);
        W.stats.holds_us_last = static_cast<uint32_t>(std::min<uint64_t>(t2 - t1, UINT32_MAX));
        last_applied[wk] = W.stats.applied + W.stats.clamped - applied0;
        W.batching = false;
        flush_results(W);
        flush_published(W);
        std::vector<uint64_t> notices;
        notices.swap(W.finished);
        std::vector<Slot> dropped;
        {
            std::lock_guard l(rmu);
            auto& pending = txn_drop_notices[W.kind];
            dropped.assign(std::make_move_iterator(pending.begin()), std::make_move_iterator(pending.end()));
            pending.clear();
        }
        tl.unlock();
        deliver(notices, dropped);
        --t_in_turn;
    }
    uint64_t last_applied[KILN_WORLD_KINDS] = {};

    CellKey cell_of(uint32_t field, const KilnGateKey& key) {
        return CellKey{field, key.kind, key.a, key.b};
    }
    // a hold's cell: an armed hold's, else (its Hold entry still queued) the one hold() or restore() recorded
    bool cell_of_hold(World& W, KilnHandle h, CellKey* out) {
        auto it = W.holds.find(h);
        if (it != W.holds.end()) {
            *out = cell_of(it->second->field, it->second->key);
            return true;
        }
        std::lock_guard l(hmu);
        auto hh = hold_handles.find(h);
        if (hh == hold_handles.end() || !hh->second.field) return false;
        *out = cell_of(hh->second.field, hh->second.key);
        return true;
    }

    bool is_revoked(KilnOwner owner) {
        std::lock_guard l(omu);
        auto it = owners.find(owner);
        return it != owners.end() && it->second.revoked;
    }

    bool dropped_for_revoke(World& W, Entry& e) {
        if (e.op == Op::Note || e.op == Op::Foreign || e.op == Op::RemoveAbsent || e.op == Op::Restore) return false;
        if (e.op == Op::RawNote || e.op == Op::RawClosed) return false;  // the bytes are written already: recorded (G5a)
        if (!e.owner || !tsnap(W, e.owner).revoked) return false;
        if (e.op == Op::Txn)
            for (Entry& b : *e.batch) finish(W.kind, b.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:revoked: its owner was revoked");
        if (e.op == Op::Hold) forget_handle(e.handle);
        finish(W.kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:revoked: its owner was revoked");
        return true;
    }

    void forget_handle(KilnHandle h) {
        std::lock_guard l(hmu);
        auto it = hold_handles.find(h);
        if (it == hold_handles.end()) return;
        if (holds_world[it->second.world]) --holds_world[it->second.world];
        auto m = holds_per_mod.find(it->second.mod);
        if (m != holds_per_mod.end() && m->second) --m->second;
        hold_handles.erase(it);
    }

    void run_group(World& W, Group& g) {
        if (g.entries.empty()) return;
        Entry& first = g.entries.front();
        if (first.op == Op::Txn) return run_txn(W, first);
        if (first.op == Op::RawNote) return note_raw_row(W, first);
        if (first.op == Op::RawClosed) return close_raw_row(W, first);
        if (first.op == Op::Rekey) return rekey_cells(W, first.key, first.to);
        if (first.op == Op::Write && !g.cell) {
            std::shared_lock l(kmu);
            Kind* k;
            FieldInfo* f;
            if (!field_of(first.field, &k, &f)) {
                l.unlock();
                finish(W.kind, first.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:unmapped: no such field");
                return;
            }
            const bool raw_k = k->builtin_raw, layered = (k->desc.flags & KILN_GATE_KIND_LAYERED) != 0;
            const bool list = (f->desc.flags & KILN_GATE_F_LIST) != 0;
            l.unlock();
            if (raw_k) return process_raw(W, first);
            if (first.kind == KILN_GATE_ACTION) return process_action(W, first);
            if (layered) return process_layer(W, first);
            if (list) return process_list(W, first);
        }
        const Entry& e0 = g.entries.front();
        CellKey ck{};
        const bool known = e0.op == Op::Release ? cell_of_hold(W, e0.handle, &ck) : (ck = cell_of(e0.field, e0.key), true);
        compose_cell(W, g.entries, nullptr);
        if (known) drop_if_untouched(W, ck);
    }

    // a cell that keeps nothing (no journal record, no hold, no client view: its writes were refused or dropped, its key
    // names nothing) is not kept: cells and published values grow only with what the journal and the holds bound
    void drop_if_untouched(World& W, const CellKey& ck) {
        auto it = W.cells.find(ck);
        if (it == W.cells.end()) return;
        const Cell& c = it->second;
        if (c.journal || !c.holds.empty() || !c.view.empty() || c.in_rr || c.inline_armed || c.dirty) return;
        {
            std::lock_guard l(W.tmx);
            W.cells.erase(it);
        }
        std::lock_guard l(W.pmu);
        W.published.erase(ck);
    }

    // review of G8p: Kiln.Saves found an item a player carried away again, as another entity (gate_host.h rekey): every cell of
    // `from` moves to `to`. Its holds keep their handles (a mod's release still finds them) and its journal rows their
    // values (a removal compares against what Kiln last wrote, which the character file kept); what Kiln composed was the
    // old entity's, so the moved cell is read afresh at its next check, which this turn's hold phase makes. A cell `to` has
    // already (a mod touched the new ref first) keeps its own holds and rows: the moved ones of other owners join it, the
    // others go (reported).
    void rekey_cells(World& W, const KilnGateKey& from, const KilnGateKey& to) {
        std::vector<CellKey> olds;
        {
            std::lock_guard l(W.tmx);
            for (const auto& [ck, c] : W.cells)
                if (ck.kind == from.kind && ck.a == from.a && ck.b == from.b) olds.push_back(ck);
        }
        for (const CellKey& ok : olds) {
            const CellKey nk{ok.field, to.kind, to.a, to.b};
            const Bind b = bind_of(ok.field);
            std::vector<HoldRec*> dropped;
            {
                std::lock_guard l(W.tmx);
                auto it = W.cells.find(ok);
                if (it == W.cells.end()) continue;
                track_lag(W, it->second, 0);
                Cell moved = std::move(it->second);
                W.cells.erase(it);
                W.group_of.erase(ok);
                if (b.ok)
                    if (auto ap = W.after_programs.find(b.kind_index); ap != W.after_programs.end()) ap->second.erase(ok);
                auto dt = W.cells.find(nk);
                if (dt != W.cells.end()) track_lag(W, dt->second, 0);
                Cell* dst = nullptr;
                if (dt == W.cells.end() || (!dt->second.journal && dt->second.holds.empty())) {
                    if (dt != W.cells.end() && moved.view.empty()) moved.view = std::move(dt->second.view);
                    if (dt != W.cells.end()) W.cells.erase(dt);
                    dst = &W.cells[nk];
                    *dst = std::move(moved);
                    dst->in_rr = dst->dirty = false;  // the old key's places in rr and dirty name nothing now
                } else {
                    dst = &dt->second;
                    for (HoldRec* h : moved.holds) {
                        const bool taken = std::any_of(dst->holds.begin(), dst->holds.end(), [&](const HoldRec* x) { return x->mod == h->mod; });
                        if (taken) dropped.push_back(h);
                        else dst->holds.push_back(h);
                    }
                    for (OwnerRow& r : moved.rows) {
                        const bool taken = std::any_of(dst->rows.begin(), dst->rows.end(), [&](const OwnerRow& x) { return x.mod == r.mod && x.kind == r.kind; });
                        if (!taken) {
                            dst->rows.push_back(std::move(r));
                            continue;
                        }
                        if (r.orphan && W.orphans) --W.orphans;
                        if (r.orphan && r.deadline == kInfTurn && W.waiting) --W.waiting;
                    }
                    if (moved.journal && dst->journal) {
                        if (W.journal_cells) --W.journal_cells;
                        W.journal_bytes -= std::min(W.journal_bytes, kCellJournalBytes);
                    } else if (moved.journal) {
                        dst->journal = true;
                        dst->base = moved.base, dst->last = moved.last, dst->has_last = moved.has_last;
                        dst->since = moved.since, dst->touched = moved.touched;
                        dst->game_count = moved.game_count, dst->game_step = moved.game_step, dst->game_last = moved.game_last;
                        dst->game_who = moved.game_who;
                    }
                }
                dst->key = nk;
                dst->gkey = KilnGateKey{sizeof(KilnGateKey), to.kind, to.a, to.b};
                for (HoldRec* h : dst->holds) h->key = dst->gkey;
                dst->has_left = dst->has_unheld = dst->held_made = dst->has_published = dst->has_kept = false;
                dst->truth = EffectTruth{};
                dst->inline_armed = false;
                dst->checked_step = 0;
                dst->recompose = true;
                bool step = false;
                for (HoldRec* h : dst->holds) step |= h->armed && !h->parked && h->cadence == KILN_GATE_CADENCE_STEP;
                if (step && b.ok && b.hold_point == KILN_GATE_POINT_PRE && !dst->in_rr) {
                    dst->in_rr = true;
                    W.rr.push_back(nk);
                } else if (!step) {
                    dst->in_rr = false;
                }
                if (step && b.ok && b.hold_point == KILN_GATE_POINT_AFTER_PROGRAMS) W.after_programs[b.kind_index].insert(nk);
                if (!dst->holds.empty()) {  // checked at this turn's hold phase
                    dst->dirty = true;
                    W.dirty.push_back(nk);
                }
            }
            {
                std::lock_guard pl(W.pmu);
                W.published.erase(ok);
            }
            {
                std::lock_guard hl(hmu);
                if (auto c = W.cells.find(nk); c != W.cells.end())
                    for (HoldRec* h : c->second.holds)
                        if (auto hh = hold_handles.find(h->handle); hh != hold_handles.end()) hh->second.key = h->key;
            }
            for (HoldRec* h : dropped) {
                const std::string ref = b.ok ? b.reg() + "[" + key_text_bind(b, to) + "]." + b.nm() : "?";
                removed_row(W, h->mod, ref, "dropped: its mod holds the item's new key already", {});
                if (h->orphan && W.orphans) --W.orphans;
                if (h->ticket) finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_DROPPED, nullptr, nullptr, "gate:no_hold: replaced");
                const KilnHandle handle = h->handle;
                {
                    std::lock_guard l(W.tmx);
                    W.holds.erase(handle);
                }
                forget_handle(handle);
            }
        }
        if (!olds.empty()) W.serial.fetch_add(1, std::memory_order_relaxed);
    }

    // a binder call under the fault guard; false: it faulted (the kind is marked failed)
    template <class F>
    bool guarded(Kind& kind, F&& fn) {
        CallbackState::Call call(kind.calls);
        if (!call.owner) return false;
        struct Ctx {
            F* fn;
        } c{&fn};
        const bool ok = env.guard(env.user, [](void* p) { (*static_cast<Ctx*>(p)->fn)(); }, &c);
        if (!ok) {
            std::unique_lock l(kmu);
            if (!kind.failed) {
                kind.failed = true;
                l.unlock();
                log(KILN_LOG_ERROR, "gate: the binder of " + kind.registry + " faulted; its fields refuse (gate:no_binder)");
            }
        }
        return ok;
    }

    struct Bind {  // what a binder call needs, taken under kmu (names point into the kind's and field's own storage)
        KilnGateKindDesc desc{};
        uint32_t kind_index = 0, local = 0, type = 0, flags = 0, hold_point = 0, space = 0;
        double min = 1, max = 0;
        Kind* kind = nullptr;
        const std::string* name_p = nullptr;
        bool ok = false, failed = false, raw = false;
        uint32_t holds_mask = 0, cadence = 0;
        const std::string& reg() const { static const std::string none = "?"; return kind ? kind->registry : none; }
        const std::string& nm() const { static const std::string none = "?"; return name_p ? *name_p : none; }
    };
    Bind bind_of(uint32_t field) {
        Bind b;
        std::shared_lock l(kmu);
        Kind* k;
        FieldInfo* f;
        if (!field_of(field, &k, &f) || !k->alive) return b;
        b.desc = k->desc, b.kind_index = f->kind, b.local = f->index, b.type = f->desc.type, b.flags = f->desc.flags;
        b.hold_point = k->desc.hold_point, b.space = k->desc.space, b.min = f->desc.min, b.max = f->desc.max;
        b.kind = k, b.name_p = &f->name, b.ok = true, b.failed = k->failed, b.raw = k->builtin_raw;
        b.holds_mask = f->desc.holds, b.cadence = f->desc.cadence ? f->desc.cadence : static_cast<uint32_t>(KILN_GATE_CADENCE_STEP);
        return b;
    }
    // a cell's text ref, made only when something prints it (a refusal's reason, a report row)
    struct LazyRef {
        Impl* g;
        const Bind* b;
        const KilnGateKey* k;
        mutable std::string s;
        const std::string& operator()() const {
            if (s.empty()) s = b->ok ? b->reg() + "[" + g->key_text(*b->kind, *k) + "]." + b->nm() : "?";
            return s;
        }
    };

    int32_t alive(const Bind& b, const KilnGateKey& key) {
        if (!b.desc.key_alive) return 1;
        int32_t r = 1;
        if (!guarded(*b.kind, [&] { r = b.desc.key_alive(b.desc.user, &key); })) return 0;
        // review of G8p: an item whose entity went with its player is away while Kiln.Saves keeps its record waiting for the
        // character (gate_host.h set_away): its holds stay armed and saved, and move to the item's new key when it is back
        // (asked on the world's thread only: Kiln.Saves' item data is that thread's)
        if (r == KILN_GATE_KEY_GONE && b.desc.key_kind == KILN_GATE_KEY_ITEM)
            if (const AwayFn fn = g_away.load(std::memory_order_acquire);
                fn && env.on_world_thread(env.user, std::min<uint32_t>(b.desc.world_kind, 2)) && fn(b.reg(), key) == KILN_GATE_KEY_AWAY)
                r = KILN_GATE_KEY_AWAY;
        return r;
    }
    KilnResult bread(const Bind& b, const KilnGateKey& key, Value* out, bool replica = false) {
        const auto read = replica ? b.desc.read_replica : b.desc.read;
        if (!read) return KILN_ERR_UNAVAILABLE;
        KilnResult rc = KILN_ERR_INTERNAL;
        *out = Value{};
        if (!guarded(*b.kind, [&] { rc = read(b.desc.user, &key, b.local, out); })) return KILN_ERR_INTERNAL;
        return rc;
    }
    // a list field's value through the binder's read_json (a JSON array, at most 64 KiB); false: none (no read_json, a refusal,
    // a fault, more than 64 KiB, not an array)
    bool bread_json(const Bind& b, const KilnGateKey& key, std::string* out) {
        out->clear();
        if (!b.desc.read_json) return false;
        std::string text(64 * 1024, '\0');
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!guarded(*b.kind, [&] { rc = b.desc.read_json(b.desc.user, &key, b.local, text.data(), text.size(), &len); })) return false;
        if (rc != KILN_OK || len >= text.size()) return false;
        text.resize(len);
        const size_t at = text.find_first_not_of(" \t\r\n");
        if (at == std::string::npos || text[at] != '[') return false;
        *out = std::move(text);
        return true;
    }
    // the field is saved with the world (an instance field of a kind that saves, not a session field)
    bool saved_field(const Bind& b, uint32_t field) {
        if (b.space != KILN_GATE_SPACE_INST || (b.desc.flags & KILN_GATE_KIND_NO_SAVE)) return false;
        std::shared_lock l(kmu);
        return field && field <= fields.size() && fields[field - 1].desc.save != KILN_GATE_SAVE_SESSION;
    }
    static void set_json(World& W, std::string& slot, std::string v) {
        W.journal_bytes -= std::min(W.journal_bytes, slot.size());
        W.journal_bytes += v.size();
        slot = std::move(v);
    }

    // write through the binder: out's outcome APPLIED / REFUSED / PENDING (a missing write member refuses)
    void bwrite(World& W, const Bind& b, const KilnGateKey& key, KilnGateBindWrite& w, KilnGateResult* out,
                const Value& before) {
        std::memset(out, 0, sizeof *out);
        out->size = sizeof *out;
        out->ticket = w.ticket;
        out->step = W.step;
        out->before = before;
        out->after = w.value;
        out->outcome = KILN_GATE_REFUSED;
        set_reason(out->reason, "gate:no_binder: " + b.reg() + " cannot be written");
        if (!b.desc.write) return;
        w.size = sizeof w;
        w.field = b.local;
        w.step = W.step;
        KilnResult rc = KILN_ERR_INTERNAL;
        out->outcome = KILN_GATE_APPLIED;
        out->reason[0] = 0;
        if (!guarded(*b.kind, [&] { rc = b.desc.write(b.desc.user, &key, &w, out); })) {
            out->outcome = KILN_GATE_REFUSED;
            set_reason(out->reason, "gate:no_binder: the binder of " + b.reg() + " faulted");
            return;
        }
        if (rc != KILN_OK && out->outcome == KILN_GATE_APPLIED) {
            out->outcome = KILN_GATE_REFUSED;
            if (!out->reason[0]) set_reason(out->reason, "gate:no_key: the binder refused the write");
        }
    }

    static bool owns_effects(const Bind& b) { return (b.flags & KILN_GATE_FIELD_OWNED_EFFECTS) != 0; }

    // Called only from the owning turn (or world-stop hook). The hold array is complete, including equal claims.
    std::shared_ptr<EffectPending> beffect(World& W, Cell& c, const Bind& b, KilnGateBindWrite& w,
                                         KilnGateResult* out, const Value& expected, uint32_t event, uint32_t flags,
                                         KilnHandle claim = 0, std::string_view mod = {}) {
        std::vector<KilnGateEffectHold> claims;
        for (const HoldRec* h : active_holds(c))
            claims.push_back({h->handle, h->owner, h->gen, h->removal, h->lo, h->hi,
                              KilnStr{h->mod.data(), h->mod.size()}, KilnStr{h->source.data(), h->source.size()}});
        KilnGateBindEffect effect{sizeof(KilnGateBindEffect), event, flags, static_cast<uint32_t>(claims.size()),
                                 W.session, claim, KilnStr{mod.data(), mod.size()}, expected, claims.data()};
        std::shared_ptr<EffectPending> p;
        const uint64_t prior_revision = std::exchange(c.effect_revision, ++W.effect_revision);
        if (!(flags & KILN_GATE_EFFECT_F_NO_MEMORY)) {
            p = std::make_shared<EffectPending>();
            p->session = W.session, p->revision = c.effect_revision, p->event = event, p->flags = flags;
            p->prior_revision = prior_revision, p->previous = c.pending_effect.lock();
            c.pending_effect = p;
            p->asked = w.value;
            p->private_ticket = w.ticket == 0;
            p->journal_base = !c.journal || (!c.has_last && c.rows.size() == c.holds.size());
            p->prior_last = c.last, p->prior_left = c.left, p->prior_unheld = c.unheld, p->prior_published = c.published;
            p->had_last = c.has_last, p->had_left = c.has_left, p->had_unheld = c.has_unheld;
            p->had_published = c.has_published, p->prior_held = c.held_made;
            p->prior_mark = c.truth.unheld_revision;
            for (const auto& h : claims) p->holds.push_back(h.handle);
            if (!w.ticket) w.ticket = new_ticket(w.owner, c.key.field, W.kind, 0, &c.gkey);
            pend(W, w.ticket, expected, w.value, 0);
            {
                std::lock_guard l(rmu);
                results.at(w.ticket).effect = p;
                W.binding_ticket.store(w.ticket, std::memory_order_release);
            }
        } else c.pending_effect.reset();
        *out = KilnGateResult{};
        out->size = sizeof *out, out->ticket = w.ticket, out->field = c.key.field, out->step = W.step;
        out->before = expected;
        out->after = (flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) ? w.value : expected;
        out->outcome = KILN_GATE_APPLIED;
        w.size = sizeof w, w.field = b.local, w.op = KILN_GATE_OP_SET, w.step = W.step;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!b.desc.owned_effect || !guarded(*b.kind, [&] {
                rc = b.desc.owned_effect(b.desc.user, &c.gkey, &w, &effect, out);
            })) {
            out->outcome = KILN_GATE_REFUSED;
            set_reason(out->reason, "gate:no_binder: the binder of " + b.reg() + " faulted");
        } else if (rc != KILN_OK && out->outcome == KILN_GATE_APPLIED) {
            out->outcome = KILN_GATE_REFUSED;
            if (!out->reason[0]) set_reason(out->reason, "gate:no_key: the binder refused the owned effect");
        }
        return p;
    }

    void effect_undo_rows(World& W, Cell& c, const std::vector<EffectPending::Row>& rows) {
        for (const auto& row : rows) {
            auto it = std::find_if(c.rows.begin(), c.rows.end(), [&](const OwnerRow& x) {
                return x.mod == row.mod && x.kind == KILN_GATE_ONCE && x.last_order == row.order;
            });
            if (it == c.rows.end()) continue;
            if (row.prior) {
                // The write's values roll back, not a revoke/reload that happened while it was pending.
                OwnerRow prior = *row.prior;
                prior.owner = it->owner, prior.orphan = it->orphan, prior.away = it->away, prior.deadline = it->deadline;
                *it = std::move(prior);
            } else {
                if (it->orphan && W.orphans) --W.orphans;
                if (it->orphan && it->deadline == kInfTurn && W.waiting) --W.waiting;
                W.journal_bytes -= std::min(W.journal_bytes, sizeof(OwnerRow) + it->mod.size() + it->label.size());
                c.rows.erase(it);
            }
        }
    }

    // ai.target 3d: the value beneath the holds from a successful receipt, reconciled in application-revision order (false:
    // a later revision's receipt already reconciled it; this one is superseded). For a hold-composed application the game
    // changed the value beneath the holds exactly when the receipt's before differs from what Kiln's previous application
    // left: that before is the value beneath now. Otherwise it carries over from the receipts, never from what a queued
    // check assumed. Other applications establish their own base, as their dispatch decided.
    bool effect_base(Cell& c, EffectPending& p, const KilnGateResult& r) {
        if (p.folded) return true;  // a rollback replays a receipt already reconciled
        if (p.revision <= c.truth.revision) return false;
        const bool scalar = (p.flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) != 0;
        Value base = scalar && same(p.base, p.asked) ? r.after : p.base;
        bool changed = false;
        if (p.reconcile && r.before.type != KILN_CV_NONE) {
            // without an earlier receipt: the dispatch's own view (it saw the game's value, or a hold's first application)
            changed = c.truth.known ? !same(r.before, c.truth.after) : p.base_from_receipt;
            if (changed) base = r.before;
            else if (c.truth.known) {
                base = c.truth.revision >= p.prior_mark ? c.truth.base : p.had_unheld ? p.prior_unheld : p.base;
                if (scalar && same(base, p.asked)) base = r.after;
            }
        }
        p.folded = true, p.fold_changed = changed, p.fold_base = base;
        c.truth.revision = p.revision, c.truth.after = r.after, c.truth.base = base, c.truth.known = true;
        return true;
    }
    // the holds this application carried keep the game's value beneath them as their before
    static void effect_holds_before(Cell& c, const EffectPending& p, const KilnGateResult& r) {
        for (HoldRec* h : c.holds)
            if (std::find(p.holds.begin(), p.holds.end(), h->handle) != p.holds.end())
                h->before = r.before, h->has_before = true;
    }

    void effect_receipt(World& W, Cell& c, EffectPending& p, const KilnGateResult& r) {
        p.receipt = r;
        const bool applied = r.outcome == KILN_GATE_APPLIED || r.outcome == KILN_GATE_CLAMPED;
        if (p.event == KILN_GATE_EFFECT_APPLY) {
            // Failed overlapping applications must not restore one another's speculative state. Fold failed
            // predecessors into this rollback context, without ever publishing their older receipts over a newer ask.
            while (p.previous && p.previous->receipt && p.previous->event == KILN_GATE_EFFECT_APPLY &&
                   p.previous->receipt->outcome != KILN_GATE_APPLIED && p.previous->receipt->outcome != KILN_GATE_CLAMPED) {
                const auto prior = p.previous;
                p.prior_revision = prior->prior_revision;
                p.prior_last = prior->prior_last, p.had_last = prior->had_last;
                p.prior_left = prior->prior_left, p.had_left = prior->had_left;
                p.prior_unheld = prior->prior_unheld, p.had_unheld = prior->had_unheld, p.prior_held = prior->prior_held;
                p.prior_published = prior->prior_published, p.had_published = prior->had_published;
                p.prior_mark = prior->prior_mark;
                p.journal_base |= prior->journal_base;
                auto merge_failed = [&](const EffectPending::Row& row) {
                    auto it = std::find_if(p.rows.begin(), p.rows.end(), [&](const EffectPending::Row& x) {
                        return x.mod == row.mod;
                    });
                    if (it != p.rows.end() && it->prior && it->prior->last_order == row.order) {
                        it->prior = row.prior, it->before = row.before;
                    } else {
                        auto failed = std::find_if(p.failed_rows.begin(), p.failed_rows.end(), [&](const EffectPending::Row& x) {
                            return x.mod == row.mod;
                        });
                        if (failed == p.failed_rows.end()) p.failed_rows.push_back(row);
                        else if (row.order > failed->order) *failed = row;
                    }
                };
                for (const auto& row : prior->rows) merge_failed(row);
                for (const auto& row : prior->failed_rows) merge_failed(row);
                p.previous = prior->previous;
            }
        }
        if (applied) p.previous.reset();  // a committed application is its own rollback boundary
        if (p.session != W.session) return;
        if (p.revision != c.effect_revision) {
            // A superseded application's receipt never touches the newest revision's published value, last, asked or
            // pending state. What it shows of the value beneath the holds still counts, in revision order: the base a
            // newer queued application carried over was only assumed (ai.target 3d).
            if (applied && p.has_base && r.after.type != KILN_CV_NONE && effect_base(c, p, r)) {
                if (p.fold_changed) effect_holds_before(c, p, r);
                if (c.truth.unheld_revision <= p.revision) {  // nothing newer set the value beneath since
                    c.unheld = p.fold_base, c.has_unheld = true;
                    c.held_made = c.has_left && !same(c.left, c.unheld);
                    W.serial.fetch_add(1, std::memory_order_relaxed);
                }
            }
            return;
        }
        c.pending_effect.reset();
        effect_undo_rows(W, c, p.failed_rows);
        if (!applied) {
            if (p.event != KILN_GATE_EFFECT_APPLY) return;  // pending cleanup never published success
            c.effect_revision = p.prior_revision, c.pending_effect = p.previous;
            c.last = p.prior_last, c.has_last = p.had_last;
            c.left = p.prior_left, c.has_left = p.had_left;
            c.unheld = p.prior_unheld, c.has_unheld = p.had_unheld, c.held_made = p.prior_held;
            c.truth.unheld_revision = p.prior_mark;
            c.published = p.prior_published, c.has_published = p.had_published;
            effect_undo_rows(W, c, p.rows);
            if (c.has_published) publish(W, c, c.published);
            else {
                std::lock_guard l(W.pmu);
                W.published.erase(c.key);
                std::erase_if(W.pubs, [&](const auto& pub) { return pub.first == c.key; });
            }
            if (p.previous && p.previous->receipt) effect_receipt(W, c, *p.previous, *p.previous->receipt);
            return;
        }
        if (r.after.type == KILN_CV_NONE) return;
        if ((p.flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) && !same(p.asked, r.after))
            c.asked = p.asked, c.kept_value = r.after, c.has_kept = true, c.kept_step = W.step;
        if (p.journal_base && r.before.type != KILN_CV_NONE) c.base = r.before;
        for (const auto& row : p.rows)
            for (OwnerRow& x : c.rows) {
                if (x.mod != row.mod || x.kind != KILN_GATE_ONCE || x.last_order != row.order) continue;
                if (row.before && r.before.type != KILN_CV_NONE) x.before = r.before;
                if (row.after) x.after = r.after;
            }
        Ev* first = nullptr;
        Ev* last = nullptr;
        for (size_t i = 0; i < c.ring_n; ++i) {
            Ev& e = c.ring[(c.ring_pos + c.ring.size() - c.ring_n + i) % c.ring.size()];
            if (e.effect_revision != p.revision) continue;
            if (!first) first = &e;
            last = &e;
        }
        if (first && r.before.type != KILN_CV_NONE) first->before = r.before;
        if (last) last->after = r.after;
        if (p.has_base) {
            if (effect_base(c, p, r)) {
                c.unheld = p.fold_base;
                if (p.fold_changed) effect_holds_before(c, p, r);
            } else {  // (not reached: no receipt of a later revision precedes the newest one)
                c.unheld = (p.flags & KILN_GATE_EFFECT_F_WRITE_SCALAR) && same(p.base, p.asked) ? r.after : p.base;
            }
            c.has_unheld = true;
        }
        c.last = r.after, c.has_last = true, c.left = r.after, c.has_left = true;
        c.held_made = c.has_unheld && !same(r.after, c.unheld);
        c.published = r.after, c.has_published = true;
        publish(W, c, r.after);
        W.serial.fetch_add(1, std::memory_order_relaxed);
    }

    // Publish the context before releasing an early/other-thread completion. For synchronous work the same receipt
    // reconciliation runs here. Public tickets are finished by compose_cell; private tickets have no public caller.
    void effect_ready(World& W, Cell& c, KilnGateBindWrite& w, const KilnGateResult& r,
                      const std::shared_ptr<EffectPending>& p) {
        if (!p) return;
        std::optional<KilnGateResult> early;
        {
            std::lock_guard l(rmu);
            W.binding_ticket.store(0, std::memory_order_release);
            if (W.early_completion && W.early_completion->ticket == w.ticket)
                early = std::exchange(W.early_completion, std::nullopt);
            if (r.outcome != KILN_GATE_PENDING) {
                auto it = results.find(w.ticket);
                if (it != results.end()) {
                    it->second.effect.reset();
                    if (p->private_ticket) results.erase(it);
                }
            }
        }
        if (r.outcome != KILN_GATE_PENDING) effect_receipt(W, c, *p, r);
        else if (early) complete(w.ticket, &*early);
    }

    void invalidate_effects(World& W, Cell& c) {
        std::vector<uint64_t> dropped;
        {
            std::lock_guard l(rmu);
            for (auto& [ticket, slot] : results) {
                if (slot.world != W.kind || !slot.effect || slot.r.field != c.key.field ||
                    !(cell_of(slot.r.field, slot.key) == c.key)) continue;
                dropped.push_back(ticket);
                dropped.insert(dropped.end(), slot.followers.begin(), slot.followers.end());
                slot.effect.reset();
                slot.followers.clear();
                slot.r.outcome = KILN_GATE_DROPPED;
            }
        }
        for (uint64_t ticket : dropped)
            finish(W.kind, ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:stale_key: owned effects invalidated");
    }

    void effect_invalidate(World& W, Cell& c, const Bind& b, uint32_t event) {
        invalidate_effects(W, c);
        KilnGateBindWrite w{};
        w.bind = KILN_GATE_BIND_HOLD;
        KilnGateResult r{};
        beffect(W, c, b, w, &r, Value{}, event, KILN_GATE_EFFECT_F_NO_MEMORY);
        c.truth = EffectTruth{};
    }

    // the value a binder's write left: the one asked, or the one the game kept (CLAMPED with its after)
    static Value kept(const KilnGateResult& r, const Value& asked) {
        return r.outcome == KILN_GATE_CLAMPED && r.after.type != KILN_CV_NONE ? r.after : asked;
    }

    Cell& cell(World& W, const CellKey& ck, const KilnGateKey& key) {
        auto it = W.cells.find(ck);
        if (it != W.cells.end()) return it->second;
        std::lock_guard l(W.tmx);
        Cell& c = W.cells[ck];
        c.key = ck;
        c.gkey = key;
        return c;
    }

    // ---- holds over a value ----
    static bool lt(const Value& a, const Value& b) {
        return int_like(a.type) && int_like(b.type) ? a.i < b.i : as_d(a) < as_d(b);
    }
    static Value clamp1(const Value& v, const HoldRec& h) {
        switch (h.kind) {
        case KILN_GATE_PIN: return h.lo;
        case KILN_GATE_MIN: return lt(v, h.lo) ? h.lo : v;
        case KILN_GATE_MAX: return lt(h.hi, v) ? h.hi : v;
        case KILN_GATE_RANGE: return lt(v, h.lo) ? h.lo : lt(h.hi, v) ? h.hi : v;
        }
        return v;
    }
    // the cell's active holds in load order (gen-0 before gen-1, then rank, then hold order)
    std::vector<HoldRec*> active_holds(Cell& c, bool inline_only = false, bool skip_inline = false) {
        std::vector<HoldRec*> hs;
        for (HoldRec* h : c.holds)
            if (h->armed && !h->parked && (!inline_only || h->cadence == KILN_GATE_CADENCE_INLINE) &&
                (!skip_inline || h->cadence != KILN_GATE_CADENCE_INLINE))
                hs.push_back(h);
        std::stable_sort(hs.begin(), hs.end(), [](const HoldRec* a, const HoldRec* b) {
            if (a->gen != b->gen) return a->gen < b->gen;
            if (a->gen == 0) return a->seq < b->seq;
            if (a->rank != b->rank) return a->rank < b->rank;
            if (a->rank == SIZE_MAX && a->mod != b->mod) return a->mod < b->mod;
            return a->seq < b->seq;
        });
        return hs;
    }
    Value apply_holds(Cell& c, const Value& v, HoldRec** changer) {
        Value r = v;
        if (!cfg.holds || c.holds.empty()) return r;
        for (HoldRec* h : active_holds(c)) {
            const Value n = clamp1(r, *h);
            if (!same(n, r) && changer) *changer = h;
            r = n;
        }
        return r;
    }

    void ring_push(Cell& c, uint64_t step, uint32_t kind, const std::string& who, const Value& before, const Value& after,
                   uint64_t effect_revision = 0) {
        Ev& e = c.ring[c.ring_pos];
        e.step = step, e.kind = kind, e.who = who, e.before = before, e.after = after, e.effect_revision = effect_revision;
        c.ring_pos = static_cast<uint8_t>((c.ring_pos + 1) % c.ring.size());
        if (c.ring_n < c.ring.size()) ++c.ring_n;
    }

    // a journal record for (field, key) exists from the first touch of a mod on (D10)
    void journal_touch(World& W, Cell& c, const Value& before) {
        if (c.journal) return;
        std::lock_guard l(W.tmx);
        c.journal = true;
        c.base = before;
        c.since = W.step;
        ++W.journal_cells;
        W.journal_bytes += kCellJournalBytes;
        if (W.journal_cells > cfg.journal_records || W.journal_bytes > cfg.journal_bytes) compact(W, &c);
    }

    // the journal is over its bounds: compact closed records (no hold, the field no longer the mods'), then drop the
    // oldest of those (counted); records with holds are never dropped (the hold limit bounds them). One pass makes room
    // for an eighth of the bounds: a pass per new record once the journal is full would cost O(n log n) per record
    // (seconds per step on a busy server)
    void compact(World& W, Cell* keep) {
        std::vector<Cell*> closed;
        for (auto& [k, c] : W.cells)
            if (&c != keep && c.journal && c.holds.empty() && (c.game_step >= c.touched || c.rows.empty())) closed.push_back(&c);
        for (Cell* c : closed) {
            if (c->compacted) continue;
            c->compacted = true;
            c->ring_n = 0, c->ring_pos = 0;
            for (Ev& e : c->ring) e.who.clear();
            ++W.stats.journal_compacted;
        }
        if (W.journal_cells <= cfg.journal_records && W.journal_bytes <= cfg.journal_bytes) return;
        const size_t lo_records = cfg.journal_records - cfg.journal_records / 8;
        const size_t lo_bytes = cfg.journal_bytes - cfg.journal_bytes / 8;
        std::vector<Cell*> cand;
        for (auto& [k, c] : W.cells)
            if (&c != keep && c.journal && c.holds.empty() &&
                std::none_of(c.rows.begin(), c.rows.end(), [](const OwnerRow& r) { return r.away; }))  // INT3: a removal waiting for its key
                cand.push_back(&c);
        std::sort(cand.begin(), cand.end(), [](const Cell* a, const Cell* b) {
            const bool ac = a->game_step >= a->touched, bc = b->game_step >= b->touched;
            if (ac != bc) return ac;  // closed ones first
            return a->touched < b->touched;
        });
        for (Cell* c : cand) {
            if (W.journal_cells <= lo_records && W.journal_bytes <= lo_bytes) break;
            for (const OwnerRow& r : c->rows) {
                if (r.orphan && W.orphans) --W.orphans;
                if (r.orphan && r.deadline == kInfTurn && W.waiting) --W.waiting;
            }
            W.journal_bytes -= std::min(W.journal_bytes, journal_cost(*c));  // what journal_touch and row_of_locked added
            --W.journal_cells;
            ++W.stats.journal_dropped;
            const CellKey ck = c->key;
            W.cells.erase(ck);
            std::lock_guard pl(W.pmu);
            W.published.erase(ck);
        }
    }

    // ---- one cell: control entries, then ONCE writes in the normative order, then holds, then one write ----
    // A transaction keeps an undo value only when the binder actually changed the field.
    bool compose_cell(World& W, std::vector<Entry>& es, Value* txn_undo, std::string* txn_reason = nullptr) {
        const Entry& e0 = es.front();
        uint32_t field = e0.field;
        KilnGateKey key = e0.key;
        if (e0.op == Op::Release) {  // its hold names the cell
            auto it = W.holds.find(e0.handle);
            if (it == W.holds.end()) {
                for (Entry& e : es) if (e.op == Op::Release) forget_handle(e.handle);
                return true;
            }
            field = it->second->field, key = it->second->key;
        }
        const Bind b = bind_of(field);
        const CellKey ck = cell_of(field, key);
        if (!b.ok || b.failed) {
            const std::string why = !b.ok ? "gate:unmapped: no such field" : "gate:no_binder: the binder of " + b.reg() + " faulted";
            for (Entry& e : es) {
                if ((e.op == Op::Hold || e.op == Op::Restore) && e.handle) forget_handle(e.handle);  // a restored hold's too
                finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, why);
            }
            if (txn_reason) *txn_reason = why;
            return false;
        }
        Cell& c = cell(W, ck, key);
        const LazyRef ref{this, &b, &key, {}};
        bool holds_changed = false;
        std::vector<Entry*>& writes = W.scratch_writes;
        writes.clear();
        std::unordered_map<std::string_view, const Entry*> removal_changes;
        for (size_t i = 0; i < es.size(); ++i) {
            Entry& e = es[i];
            switch (e.op) {
            case Op::Write: writes.push_back(&e); break;
            case Op::Hold: holds_changed |= arm_hold(W, c, b, e); break;
            case Op::Release: holds_changed |= release_hold(W, c, b, e, ref()); break;
            case Op::SetRemoval:
                set_removal_cell(W, c, e);
                if (!writes.empty()) removal_changes[tsnap(W, e.owner).mod] = &e;
                break;
            case Op::Note: note_cell(W, c, e); break;
            case Op::Foreign: foreign_cell(W, c, e); break;
            case Op::RemoveAbsent: {
                // Saved scalar writes arrive oldest first. Unwind adjacent absent owners newest first
                // while each saved base leads to the preceding write. The binder still checks each value.
                size_t end = i + 1;
                if (!e.rec->hold && !(b.flags & KILN_GATE_F_LIST)) {
                    while (end < es.size() && es[end].op == Op::RemoveAbsent && !es[end].rec->hold &&
                           same(es[end].rec->base, es[end - 1].rec->last)) ++end;
                }
                for (size_t j = end; j > i; --j) remove_absent_cell(W, c, b, es[j - 1], ref());
                i = end - 1;
                break;
            }
            case Op::Restore:
                holds_changed |= restore_cell(W, c, b, e);
                restore_value(W, c, b, e, ref());
                break;
            default: break;
            }
        }
        // ONCE writes are journaled after composition. A policy chosen later in the queue also applies to those writes.
        if (!removal_changes.empty()) {
            for (Entry* w : writes) {
                const auto it = removal_changes.find(tsnap(W, w->owner).mod);
                if (it != removal_changes.end() && it->second->seq > w->seq) w->removal = it->second->removal;
            }
        }
        if (writes.empty() && !holds_changed && !c.recompose) return true;
        c.recompose = false;
        // END_HOLD already issued the opted-in cleanup, with its own completion. Do not supersede it with an empty APPLY.
        if (owns_effects(b) && writes.empty() && c.holds.empty()) return true;
        if (const int32_t a = alive(b, key); a != KILN_GATE_KEY_ALIVE) {
            const bool away = a == KILN_GATE_KEY_AWAY;  // not here now, back later under this key: its holds stay
            const std::string why = away ? "gate:stale_key: " + ref() + " is not here now" : "gate:stale_key: " + ref() + " names nothing now";
            for (Entry* w : writes) finish(W.kind, w->ticket, KILN_GATE_DROPPED, nullptr, nullptr, why);
            for (HoldRec* h : c.holds)
                if (h->ticket)
                    finish(W.kind, std::exchange(h->ticket, 0), away ? KILN_GATE_PENDING : KILN_GATE_DROPPED, nullptr, nullptr,
                           away ? "gate:away: " + ref() + " is not here now; the hold applies when it is back" : why);
            if (txn_reason) *txn_reason = "gate:stale_key: " + ref() + " names nothing now";
            return writes.empty();
        }
        Value current{};
        if (const KilnResult rrc = bread(b, key, &current); rrc != KILN_OK) {
            // the read before the write failed (a live key without this value, e.g. a creature without Mana): refused with the
            // reason, never a silent drop; the holds' first application is answered the same (the holds stay armed)
            const std::string why = rrc == KILN_ERR_UNAVAILABLE ? "gate:unmapped: " + ref() + " cannot be read on this build"
                                    : rrc == KILN_ERR_INTERNAL  ? "gate:no_binder: the binder of " + b.reg() + " faulted reading " + ref()
                                    : "gate:no_key: " + ref() + " has no such value now (the binder's read answered " + std::to_string(rrc) + ")";
            for (Entry* w : writes) {
                finish(W.kind, w->ticket, KILN_GATE_REFUSED, nullptr, nullptr, why);
                note_refusal(W, tsnap(W, w->owner).mod, why, b.space);
            }
            for (HoldRec* h : c.holds) if (h->ticket) finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_REFUSED, nullptr, nullptr, why);
            if (txn_reason) *txn_reason = why;
            return writes.empty();
        }
        if (c.has_left && !same(current, c.left) && !c.holds.empty()) game_change(W, c, current, "game");
        // ONCE writes: generation 0 in submission order, then generation 1 in load order (DESIGN 1.5)
        std::vector<W1>& ws = W.scratch_ws;  // compose_cell is never re-entered (binders only queue): scratch storage
        ws.clear();
        for (Entry* w : writes) ws.push_back(W1{w, &tsnap(W, w->owner)});
        if (ws.size() > 1) std::stable_sort(ws.begin(), ws.end(), [](const W1& a, const W1& x) {
            if (a.o().gen != x.o().gen) return a.o().gen < x.o().gen;
            if (a.o().gen == 0) return a.e->seq < x.e->seq;
            if (a.o().rank != x.o().rank) return a.o().rank < x.o().rank;
            if (a.o().rank == SIZE_MAX && a.o().mod != x.o().mod) return a.o().mod < x.o().mod;
            return a.e->seq < x.e->seq;
        });
        // the holds compose over the value beneath them: the ONCE writes' result, or, when only the holds changed and the
        // field still holds what Kiln left, the value beneath the holds then (never the holds' own result: a hold that
        // went must not leave its clamp behind)
        const bool beneath = cfg.holds && c.has_left && c.has_unheld && same(current, c.left);
        Value v = current;
        const W1* last_write = nullptr;
        std::vector<std::pair<std::string, Value>> absolutes;
        for (W1& x : ws) {
            Value nv{};
            std::string why;
            if (!op_value(b, v, *x.e, &nv, &why)) {
                finish(W.kind, x.e->ticket, KILN_GATE_REFUSED, &current, &current, why, 0);
                note_refusal(W, x.o().mod, why, b.space);
                if (txn_reason) { *txn_reason = why; return false; }
                continue;
            }
            x.below = v;
            v = nv;
            x.v = nv;
            x.ok = true;
            last_write = &x;
            if (x.e->wop == KILN_GATE_OP_SET && ws.size() > 1) absolutes.emplace_back(x.o().label, nv);
        }
        uint64_t bind_ticket = last_write ? last_write->e->ticket : 0;
        const bool owned = owns_effects(b);
        if (owned && !bind_ticket)
            for (HoldRec* h : active_holds(c)) if (h->ticket) { bind_ticket = h->ticket; break; }
        if (!last_write && beneath) v = c.unheld;
        HoldRec* changer = nullptr;
        const Value hv = apply_holds(c, v, &changer);
        bool wrote = false;
        KilnGateResult br{};
        KilnGateBindWrite effect_write{};
        std::shared_ptr<EffectPending> effect;
        if (!same(hv, current) || (owned && (last_write || !active_holds(c).empty()))) {
            KilnGateBindWrite bw{};
            // only the holds changed the value (a hold armed, released or restored): the binder gets a hold's write, as at
            // a hold check (Q3: a min hold of health never undoes a death; a ONCE write of a mod may revive)
            bw.bind = last_write ? KILN_GATE_BIND_ONCE : KILN_GATE_BIND_HOLD;
            bw.value = hv;
            bw.hi = hv;
            if (last_write) {
                const Entry& e = *last_write->e;
                bw.ticket = bind_ticket, bw.owner = e.owner, bw.generation = last_write->o().gen, bw.flags = e.flags & ~KILN_GATE_BIND_F_TXN;
                bw.source = KilnStr{e.source.data(), e.source.size()};
            }
            if (changer) bw.owner = changer->owner, bw.generation = changer->gen;
            if (owned) {
                bw.ticket = bind_ticket;
                if (last_write) bw.removal = last_write->e->removal;
                else {
                    const auto hs = active_holds(c);
                    if (!hs.empty()) {
                        const HoldRec& h = *hs.back();
                        bw.owner = h.owner, bw.generation = h.gen, bw.removal = h.removal, bw.flags = h.flags;
                        bw.source = KilnStr{h.source.data(), h.source.size()};
                    }
                }
            }
            if (txn_undo) bw.flags |= KILN_GATE_BIND_F_TXN;
            // Only ordinary writes can accept an early completion. A transactional binder must finish in bwrite.
            if (owned) {
                const std::string cause = last_write ? last_write->o().mod : snap_mod(bw.owner);
                effect = beffect(W, c, b, bw, &br, current, KILN_GATE_EFFECT_APPLY,
                                 same(hv, current) ? 0 : KILN_GATE_EFFECT_F_WRITE_SCALAR, 0, cause);
                effect_write = bw;
                bind_ticket = bw.ticket;
                effect->has_base = true, effect->base = v;
                effect->base_from_receipt = !last_write && !beneath;
                effect->reconcile = !last_write && !effect->holds.empty();
            } else {
                W.binding_ticket.store(txn_undo ? 0 : bind_ticket, std::memory_order_release);
                bwrite(W, b, key, bw, &br, current);
                if (br.outcome != KILN_GATE_PENDING) W.binding_ticket.store(0, std::memory_order_release);
            }
            if (br.outcome == KILN_GATE_REFUSED) {
                if (owned) effect_ready(W, c, effect_write, br, effect);
                const std::string why = br.reason[0] ? br.reason : "gate:no_key: the binder refused the write";
                for (W1& x : ws) if (x.ok) finish(W.kind, x.e->ticket, KILN_GATE_REFUSED, &current, &current, why, 0);
                for (HoldRec* h : c.holds) if (h->ticket) finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_REFUSED, &current, &current, why, 0);
                if (txn_reason) *txn_reason = why;
                return false;
            }
            if (txn_reason && br.outcome != KILN_GATE_APPLIED && br.outcome != KILN_GATE_CLAMPED) {
                *txn_reason = "gate:txn: the binder did not finish its transactional write synchronously";
                if (owned) {
                    // The transaction is rolling back. Retire this context and discard any early completion, rather
                    // than leaving binding_ticket able to accept a later receipt for the refused member.
                    KilnGateResult refused = br;
                    refused.outcome = KILN_GATE_REFUSED;
                    effect_ready(W, c, effect_write, refused, effect);
                }
                return false;
            }
            wrote = true;
            if (txn_undo && (!same(br.after, current) || br.before.type != current.type || !same(br.before, current)))
                *txn_undo = br.before;
        }
        const bool pending = wrote && br.outcome == KILN_GATE_PENDING;
        // the binder's CLAMPED (the game kept another value: its bounds) is what the field holds now: the results, the journal
        // and the next compare see that value, never the one asked
        const bool bclamped = wrote && br.outcome == KILN_GATE_CLAMPED && br.after.type != KILN_CV_NONE;
        const Value out = owned && wrote && !pending ? br.after : bclamped ? br.after : hv;
        const Value receipt_before = owned && wrote && !pending ? br.before : current;
        if (bclamped) c.asked = hv, c.kept_value = br.after, c.has_kept = true, c.kept_step = W.step;
        // journal rows (D10: only where a mod is)
        const bool any = last_write || !c.holds.empty();
        if (any) {
            journal_touch(W, c, current);
            std::lock_guard l(W.tmx);
            for (W1& x : ws) {
                if (!x.ok) continue;
                std::optional<OwnerRow> prior;
                if (effect) {
                    for (const auto& row : c.rows)
                        if (row.mod == x.o().mod && row.kind == KILN_GATE_ONCE) { prior = row; break; }
                }
                OwnerRow& r = row_of_locked(W, c, x.o(), KILN_GATE_ONCE);
                if (effect) {
                    auto row = std::find_if(effect->rows.begin(), effect->rows.end(), [&](const EffectPending::Row& p) {
                        return p.mod == x.o().mod;
                    });
                    if (row == effect->rows.end()) {
                        effect->rows.push_back({x.o().mod, r.last_order, !prior && same(x.below, current), &x == last_write, prior});
                    } else row->order = r.last_order, row->after = &x == last_write;
                }
                // the value beneath this owner's first write: same-turn writes journal as if one came after the other
                if (r.writes == 0 || r.orphan) r.before = x.below;
                r.after = &x == last_write ? out : x.v;
                r.flags = x.e->flags;
                r.value = x.e->value, r.op = x.e->wop, r.step = W.step, r.wall_us = W.turn_wall;
                r.removal = x.e->removal, r.source = x.e->source, r.owner = x.e->owner;
                if (r.orphan) { r.orphan = false; if (W.orphans) --W.orphans; }
                ++r.writes;
                ring_push(c, W.step, KILN_GATE_ONCE, x.o().label, x.below, r.after, effect ? effect->revision : 0);
            }
            c.last = out, c.has_last = true, c.touched = W.step;
            c.published = out, c.has_published = true;
        }
        if (any || c.journal) publish(W, c, out);  // only what the journal or a hold keeps (nothing for untouched values)
        c.left = out, c.has_left = true;
        // beneath the holds: the ONCE writes' value, or, when no hold changed it and the game clamped it, what the game kept
        c.unheld = bclamped && same(hv, v) ? out : v, c.has_unheld = true, c.held_made = !same(hv, v);
        // ai.target 3d: only holds composed over the value beneath them carry it over; anything else set it here
        if (owned && !(beneath && !last_write && (!effect || effect->reconcile)))
            c.truth.unheld_revision = effect ? effect->revision : W.effect_revision + 1;
        checked(W, c, W.step);
        // same-turn lines: two or more absolute writes of different owners
        if (absolutes.size() >= 2) {
            std::lock_guard l(W.tmx);
            for (size_t k = 0; k + 1 < absolutes.size(); ++k)
                if (absolutes[k].first != absolutes.back().first) {
                    W.same_turn.push_back(SameTurn{ref(), absolutes.back().first, absolutes[k].first, absolutes.back().second,
                                                   absolutes[k].second, W.step.load()});
                    if (W.same_turn.size() > 256) W.same_turn.pop_front();
                }
        }
        // results
        const uint32_t multi = std::count_if(ws.begin(), ws.end(), [](const W1& x) { return x.ok; }) > 1 ? KILN_GATE_RESULT_SAME_TURN : 0;
        for (W1& x : ws) {
            if (!x.ok) continue;
            if (pending) {
                pend(W, x.e->ticket, current, hv, multi, bind_ticket);
            } else if (changer && !same(hv, v)) {
                finish(W.kind, x.e->ticket, KILN_GATE_CLAMPED, &receipt_before, &out,
                       "gate:range: held by " + changer->label + " (" + hold_name(changer->kind) + ")", multi);
            } else if (bclamped) {
                finish(W.kind, x.e->ticket, KILN_GATE_CLAMPED, &receipt_before, &out, br.reason[0] ? br.reason : "gate:range: the game kept another value", multi);
            } else {
                finish(W.kind, x.e->ticket, KILN_GATE_APPLIED, &receipt_before, owned ? &out : &hv, "", multi);
            }
        }
        for (HoldRec* h : c.holds)
            if (h->ticket) {
                if (pending) pend(W, std::exchange(h->ticket, 0), current, hv, KILN_GATE_RESULT_HOLD, bind_ticket);
                else if (bclamped) finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_CLAMPED, &receipt_before, &out, br.reason[0] ? br.reason : "gate:range: the game kept another value", 0);
                else finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_APPLIED, &receipt_before, owned ? &out : &hv, "", 0);
            }
        if (effect) effect_ready(W, c, effect_write, br, effect);
        if (!owned && pending && bind_ticket) {
            std::optional<KilnGateResult> early;
            {
                std::lock_guard l(rmu);
                W.binding_ticket.store(0, std::memory_order_release);
                if (W.early_completion && W.early_completion->ticket == bind_ticket)
                    early = std::exchange(W.early_completion, std::nullopt);
            }
            if (early) complete(bind_ticket, &*early);
        }
        if (holds_changed) {
            sync_inline(W, c, b, key);
            W.serial.fetch_add(1, std::memory_order_relaxed);
        }
        return true;
    }

    std::string key_text_bind(const Bind& b, const KilnGateKey& key) { return b.kind ? key_text(*b.kind, key) : "?"; }

    // what a journal record counts against the journal's byte bound (journal_touch and row_of_locked add it up)
    static size_t journal_cost(const Cell& c) {
        if (!c.journal) return 0;
        size_t n = kCellJournalBytes;
        for (const OwnerRow& r : c.rows) n += sizeof(OwnerRow) + r.mod.size() + r.label.size() + r.before_json.size() + r.after_json.size();
        return n;
    }

    OwnerRow& row_of_locked(World& W, Cell& c, const OwnerSnap& o, uint32_t kind) {
        const uint64_t order = ++W.row_order;
        for (OwnerRow& r : c.rows) {
            if (r.mod != o.mod || r.kind != kind) continue;
            r.last_order = order;
            return r;
        }
        OwnerRow r;
        r.last_order = order;
        r.owner = o.id, r.mod = o.mod, r.label = o.label, r.gen = o.gen, r.kind = kind;
        c.rows.push_back(std::move(r));
        W.journal_bytes += sizeof(OwnerRow) + o.mod.size() + o.label.size();
        return c.rows.back();
    }

    // complete() told the value the game kept for one a PENDING write asked (INT3): the cell's own (under W.tmx)
    void kept_later(World& W, uint32_t field, const KilnGateKey& key, const Value& asked, const Value& kept_v) {
        auto it = W.cells.find(cell_of(field, key));
        if (it == W.cells.end()) return;
        Cell& c = it->second;
        c.asked = asked, c.kept_value = kept_v, c.has_kept = true, c.kept_step = W.step;
        if (c.has_left && same(c.left, asked)) {
            c.left = kept_v;
            if (c.has_unheld) c.held_made = !same(kept_v, c.unheld);
        }
        if (c.has_last && same(c.last, asked)) c.last = kept_v;
        for (OwnerRow& row : c.rows)
            if (row.kind == KILN_GATE_ONCE && same(row.after, asked)) row.after = kept_v;
        if (c.has_published && same(c.published, asked)) {
            c.published = kept_v;
            publish(W, c, kept_v);
        }
        W.serial.fetch_add(1, std::memory_order_relaxed);
    }

    // PENDING: the binder writes later (an ECS tracked write) and calls complete()
    void pend(World& W, uint64_t ticket, const Value& before, const Value& after, uint32_t flags, uint64_t bind_ticket = 0) {
        std::lock_guard l(rmu);
        auto it = results.find(ticket);
        if (it == results.end()) return;
        it->second.r.outcome = KILN_GATE_PENDING;
        it->second.r.step = W.step;
        it->second.r.before = before;
        it->second.r.after = after;
        it->second.r.flags |= flags;
        if (bind_ticket && bind_ticket != ticket) {
            auto leader = results.find(bind_ticket);
            if (leader != results.end()) leader->second.followers.push_back(ticket);
        }
    }

    KilnResult complete(uint64_t ticket, const KilnGateResult* r);

    // a relative or absolute op on the value beneath, in the field's type
    bool op_value(const Bind& b, const Value& v, const Entry& e, Value* out, std::string* why) {
        if (b.flags & KILN_GATE_F_LIST) { *why = "gate:not_exact: list ops go to the binder"; return false; }
        if ((b.flags & KILN_GATE_FIELD_SET_ONLY) && e.wop != KILN_GATE_OP_SET) {
            *why = "gate:not_exact: " + b.nm() + " takes SET only";
            return false;
        }
        Value x{};
        if (e.wop == KILN_GATE_OP_SET) {
            if (!normalize(e.value, b.type, &x, why)) return false;
        } else {
            const uint32_t t = cv_of(b.type);
            if ((t != KILN_CV_INT && t != KILN_CV_FLOAT) || !numeric(e.value.type)) {
                *why = "gate:not_exact: add and mul take number fields";
                return false;
            }
            const double base = as_d(v), arg = as_d(e.value);
            const double r = e.wop == KILN_GATE_OP_ADD ? base + arg : base * arg;
            if (!std::isfinite(r)) { *why = "gate:range: the result is not a finite number"; return false; }
            if (t == KILN_CV_INT) {
                if (std::fabs(r) >= 9.2e18) { *why = "gate:range: the result does not fit"; return false; }
                x = vint(static_cast<int64_t>(std::llround(r)));  // whole-number fields round a relative result
            } else {
                x = vflt(r);
            }
        }
        if (b.min <= b.max && numeric(x.type) && (as_d(x) < b.min || as_d(x) > b.max)) {
            *why = "gate:range: " + b.nm() + " takes " + vtext(vflt(b.min)) + ".." + vtext(vflt(b.max));
            return false;
        }
        *out = x;
        return true;
    }

    void publish(World& W, const Cell& c, const Value& v) {
        if (W.batching) {
            W.pubs.emplace_back(c.key, v);
            return;
        }
        std::lock_guard l(W.pmu);
        W.published[c.key] = v;
    }
    void flush_published(World& W) {
        if (W.pubs.empty()) return;
        std::lock_guard l(W.pmu);
        for (auto& [k, v] : W.pubs) W.published[k] = v;
        W.pubs.clear();
    }

    void game_change(World& W, Cell& c, const Value& now, std::string_view who) {
        if (!c.journal && c.holds.empty()) return;  // D10: nothing for untouched values
        std::lock_guard l(W.tmx);
        ++c.game_count;
        c.game_last = now;
        c.game_step = W.step;
        c.game_who.assign(who);
        ++W.stats.game_changes;
    }

    // ---- holds: arm, release, inline sync, the hold phase ----
    static HoldRec* hold_for_mod(const Cell& c, const std::string& mod) {
        for (HoldRec* h : c.holds)
            if (h->mod == mod) return h;
        return nullptr;
    }

    bool arm_hold(World& W, Cell& c, const Bind& b, Entry& e) {
        const OwnerSnap& o = tsnap(W, e.owner);
        if (o.revoked) {
            forget_handle(e.handle);
            finish(W.kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:revoked: its owner was revoked");
            return false;
        }
        // one hold per mod per (field, key): a second one replaces it (also an orphan of the same mod: a reload)
        HoldRec* old = hold_for_mod(c, o.mod);
        auto rec = std::make_unique<HoldRec>();
        HoldRec& h = *rec;
        h.handle = e.handle, h.owner = e.owner, h.mod = o.mod, h.label = o.label, h.source = e.source, h.gen = o.gen;
        h.rank = o.rank, h.seq = e.seq, h.field = e.field, h.key = e.key, h.kind = e.kind, h.lo = e.value;
        h.hi = e.hi.type ? e.hi : e.value;
        if (h.kind == KILN_GATE_PIN) h.hi = h.lo;
        h.cadence = e.cadence ? e.cadence : b.cadence;
        h.removal = e.removal, h.flags = e.flags, h.ticket = e.ticket, h.armed = true, h.armed_step = W.step;
        Value cur{};
        if (bread(b, e.key, &cur) == KILN_OK) h.before = cur, h.has_before = true;
        std::optional<HoldRec> replaced;
        if (old) {
            if (owns_effects(b)) replaced = *old;
            h.before = old->before, h.has_before = old->has_before;
            remove_hold_rec(W, c, old, /*forget*/ true);
        }
        {
            std::lock_guard l(W.tmx);
            c.holds.push_back(&h);
            W.holds.emplace(h.handle, std::move(rec));
        }
        journal_touch(W, c, h.has_before ? h.before : cur);
        {
            std::lock_guard l(W.tmx);
            OwnerRow& r = row_of_locked(W, c, o, kRowHold);
            r.value = h.lo, r.step = W.step, r.removal = h.removal, r.source = h.source, r.owner = h.owner;
            if (r.orphan) { r.orphan = false; if (W.orphans) --W.orphans; }
            ++r.writes;
            ring_push(c, W.step, kRowHold, o.label, cur, h.lo);
        }
        if ((h.cadence == KILN_GATE_CADENCE_STEP && b.hold_point == KILN_GATE_POINT_PRE) && !c.in_rr) {
            c.in_rr = true;
            W.rr.push_back(c.key);
        }
        if (h.cadence == KILN_GATE_CADENCE_STEP && b.hold_point == KILN_GATE_POINT_AFTER_PROGRAMS) {
            W.after_programs[b.kind_index].insert(c.key);
        }
        if (replaced) {
            KilnGateBindWrite w{};
            w.bind = KILN_GATE_BIND_HOLD, w.value = cur, w.hi = cur;
            w.owner = replaced->owner, w.generation = replaced->gen, w.removal = replaced->removal;
            w.source = KilnStr{replaced->source.data(), replaced->source.size()};
            KilnGateResult r{};
            auto p = beffect(W, c, b, w, &r, cur, KILN_GATE_EFFECT_REPLACE_HOLD, 0, replaced->handle, replaced->mod);
            effect_ready(W, c, w, r, p);
        }
        c.recompose = true;
        return true;
    }

    void remove_hold_rec(World& W, Cell& c, HoldRec* h, bool forget, const char* why = "gate:no_hold: replaced") {
        if (h->orphan && W.orphans) --W.orphans;
        const KilnHandle handle = h->handle;
        if (h->ticket) finish(W.kind, std::exchange(h->ticket, 0), KILN_GATE_DROPPED, nullptr, nullptr, why);
        {
            std::lock_guard l(W.tmx);
            c.holds.erase(std::remove(c.holds.begin(), c.holds.end(), h), c.holds.end());
            W.holds.erase(handle);
            if (c.lag_step && !c.has_step_hold()) track_lag(W, c, 0);
        }
        if (forget) forget_handle(handle);
        W.serial.fetch_add(1, std::memory_order_relaxed);
    }

    bool release_hold(World& W, Cell& c, const Bind& b, Entry& e, const std::string& ref) {
        auto it = W.holds.find(e.handle);
        if (it == W.holds.end()) { forget_handle(e.handle); return false; }
        HoldRec* h = it->second.get();
        const uint32_t how = e.removal ? e.removal : h->removal;
        end_hold(W, c, b, h, how, ref, "released");
        return true;
    }

    // All opted-in terminal paths dispatch, even when only non-scalar effects need cleanup. A queued cleanup's
    // report retains its requested meaning until the actual receipt; accepting work is not a successful revert.
    void effect_cleanup(World& W, Cell& c, const Bind& b, KilnGateBindWrite& w, const Value& cur,
                        const Value& base, bool has_base, uint32_t event, uint32_t flags, KilnHandle claim,
                        const std::string& mod, const std::string& ref, const std::string& terminal,
                        const std::string& who = {}, bool hold_base = false, bool carried = false) {
        KilnGateResult r{};
        auto p = beffect(W, c, b, w, &r, cur, event, flags, claim, mod);
        if (p) {
            p->terminal = terminal, p->has_base = has_base, p->base = base;
            // ai.target 3d: the value beneath holds that stay is the game's (its receipt shows it); other cleanups decide it
            p->reconcile = hold_base && has_base && !p->holds.empty();
            if (has_base && !(p->reconcile && carried)) c.truth.unheld_revision = p->revision;
        }
        if (r.outcome == KILN_GATE_PENDING) removed_row(W, mod, ref, "pending", who, w.ticket);
        else if (r.outcome == KILN_GATE_APPLIED || r.outcome == KILN_GATE_CLAMPED)
            removed_row(W, mod, ref, terminal, who);
        else {
            const std::string reason = r.reason;
            removed_row(W, mod, ref, reason.rfind("gate:drifted", 0) == 0 ? "drifted" : "kept: " + reason, who);
        }
        effect_ready(W, c, w, r, p);
    }

    void end_owned_hold(World& W, Cell& c, const Bind& b, const HoldRec& h, uint32_t how,
                        const std::string& ref, const char* why) {
        Value cur{};
        const bool live = alive(b, c.gkey) == KILN_GATE_KEY_ALIVE && bread(b, c.gkey, &cur) == KILN_OK;
        const bool beneath = live && c.has_left && same(cur, c.left) && c.has_unheld;
        Value base = beneath ? c.unheld : cur;
        std::string outcome;
        if (how == KILN_GATE_REMOVAL_KEEP) {
            outcome = "kept";
            base = cur;
            // KEEP changes the logical value beneath remaining holds immediately, as on the unflagged path.
            // A newer APPLY must inherit it even while the physical cleanup still awaits its receipt.
            if (beneath) c.unheld = cur, c.has_unheld = true, c.held_made = false;
        } else if (!c.holds.empty()) outcome = "released";
        else if (!live) outcome = "dropped";
        else if (!c.has_left || same(cur, c.left)) outcome = "reverted";
        else outcome = "drifted";
        Value target = cur;
        if (live && cfg.holds && !c.holds.empty()) target = apply_holds(c, base, nullptr);
        else if (live && how != KILN_GATE_REMOVAL_KEEP && beneath && c.held_made) target = base;
        KilnGateBindWrite w{};
        w.bind = KILN_GATE_BIND_REVERT, w.value = target, w.hi = target;
        w.owner = h.owner, w.generation = h.gen, w.removal = how, w.flags = h.flags;
        w.source = KilnStr{h.source.data(), h.source.size()};
        const uint32_t flags = !live ? KILN_GATE_EFFECT_F_NO_MEMORY
                                    : !same(target, cur) ? KILN_GATE_EFFECT_F_WRITE_SCALAR : 0;
        if (!live) invalidate_effects(W, c);
        effect_cleanup(W, c, b, w, cur, base, live, KILN_GATE_EFFECT_END_HOLD, flags, h.handle,
                       h.mod, ref, std::string(why) + ": " + outcome, outcome == "drifted" ? c.game_who : std::string(),
                       how != KILN_GATE_REMOVAL_KEEP, beneath);
    }

    // a hold goes (release or removal): the value beneath the holds comes back (compare-before-write: only while the field
    // still holds what Kiln left), or, KEEP, the value stays as plain game data
    void end_hold(World& W, Cell& c, const Bind& b, HoldRec* h, uint32_t how, const std::string& ref, const char* why) {
        const std::string mod = h->mod, label = h->label;
        const KilnOwner owner = h->owner;
        const uint32_t gen = h->gen;
        const bool removed = h->orphan;  // its mod's removal (expire_orphans), not a release
        std::optional<HoldRec> departing;
        if (owns_effects(b)) departing = *h;
        remove_hold_rec(W, c, h, true, "gate:no_hold: released before it applied");
        {
            std::lock_guard l(W.tmx);
            for (OwnerRow& r : c.rows)
                if (r.mod == mod && r.kind == kRowHold) r.kind = kRowHoldClosed;  // a closed hold row
        }
        if (departing) {
            end_owned_hold(W, c, b, *departing, how, ref, why);
            return;
        }
        std::string outcome = "kept";
        Value cur{};
        const bool live = alive(b, c.gkey) == 1 && bread(b, c.gkey, &cur) == KILN_OK;
        if (how == KILN_GATE_REMOVAL_KEEP) {
            outcome = "kept";
            // the kept value is plain game data from now on: the holds that stay compose over it
            if (live && c.has_left && same(cur, c.left)) c.unheld = cur, c.has_unheld = true, c.held_made = false;
            if (!c.holds.empty() && cfg.holds) check_cell(W, c, b, W.step);
        } else if (!c.holds.empty()) {
            outcome = "released";  // the holds that stay decide the value, recomposed over the value beneath them now
            if (cfg.holds) check_cell(W, c, b, W.step);
            else c.recompose = true;
        } else if (!live && removed && alive(b, c.gkey) == KILN_GATE_KEY_AWAY && c.has_left && c.has_unheld && c.held_made) {
            // INT3 (D11): the last hold of a field whose key is away made its value: what it left waits as a removed ONCE
            // row (before: the value beneath it), reverted when the key is back (wait_away)
            {
                std::lock_guard l(W.tmx);
                OwnerRow row;
                row.owner = owner, row.mod = mod, row.label = label, row.gen = gen, row.kind = KILN_GATE_ONCE;
                row.before = c.unheld, row.after = c.left, row.step = W.step, row.wall_us = W.turn_wall, row.source = mod;
                row.last_order = ++W.row_order;
                c.rows.push_back(std::move(row));
                W.journal_bytes += sizeof(OwnerRow) + mod.size() + label.size();
                c.held_made = false;
            }
            wait_away(W, c.rows.back(), ref);
            sync_inline(W, c, b, c.gkey);
            return;
        } else if (!live && removed && alive(b, c.gkey) == KILN_GATE_KEY_AWAY) {
            outcome = "reverted";  // away, but nothing of the hold is in the field (it never changed the value)
        } else if (!live) {
            outcome = "dropped";
        } else if (!c.has_left) {
            outcome = "reverted";  // released before it applied: nothing of it is in the field
        } else if (same(cur, c.left)) {
            // the holds made the value: put back the one beneath them (a write they clamped, the game's last change
            // they undid, the value before the hold); a value no hold changed (another mod's write) stays
            if (c.held_made && c.has_unheld && !same(c.unheld, cur)) {
                KilnGateBindWrite bw{};
                bw.bind = KILN_GATE_BIND_REVERT;
                bw.value = c.unheld, bw.hi = c.unheld;
                KilnGateResult r{};
                bwrite(W, b, c.gkey, bw, &r, cur);
                outcome = r.outcome == KILN_GATE_REFUSED ? "drifted" : "reverted";
                if (r.outcome != KILN_GATE_REFUSED) {
                    const Value k = kept(r, c.unheld);
                    std::lock_guard l(W.tmx);
                    c.left = k, c.last = k, c.held_made = false;
                    c.published = k, c.has_published = true;
                    publish(W, c, k);
                }
            } else {
                outcome = "reverted";
            }
        } else {
            outcome = "drifted";
        }
        removed_row(W, mod, ref, std::string(why) + ": " + outcome, outcome == "drifted" ? c.game_who : std::string());
        sync_inline(W, c, b, c.gkey);
    }

    // inline cadence: the binder enforces the composed interval of the cell's inline holds
    void sync_inline(World& W, Cell& c, const Bind& b, const KilnGateKey& key) {
        std::vector<HoldRec*> hs = active_holds(c, true);
        if (hs.empty()) {
            if (c.inline_armed) {
                KilnGateBindWrite bw{};
                bw.bind = KILN_GATE_BIND_DISARM;
                KilnGateResult r{};
                bwrite(W, b, key, bw, &r, Value{});
                c.inline_armed = false;
            }
            return;
        }
        // the clamps compose into one interval [L, H] (monotone clamps): apply the chain to the bounds
        const uint32_t t = cv_of(b.type);
        Value L = t == KILN_CV_FLOAT ? vflt(-std::numeric_limits<double>::infinity()) : vint(INT64_MIN, t == KILN_CV_BOOL ? KILN_CV_BOOL : KILN_CV_INT);
        Value H = t == KILN_CV_FLOAT ? vflt(std::numeric_limits<double>::infinity()) : vint(INT64_MAX, t == KILN_CV_BOOL ? KILN_CV_BOOL : KILN_CV_INT);
        if (t == KILN_CV_GUID) L = H = hs.back()->lo;
        else
            for (HoldRec* h : hs) L = clamp1(L, *h), H = clamp1(H, *h);
        if (c.inline_armed && same(L, c.inline_lo) && same(H, c.inline_hi)) return;
        KilnGateBindWrite bw{};
        bw.bind = KILN_GATE_BIND_ARM;
        bw.value = L, bw.hi = H;
        bw.hold_kind = same(L, H) ? KILN_GATE_PIN : KILN_GATE_RANGE;
        bw.owner = hs.back()->owner, bw.generation = hs.back()->gen;
        KilnGateResult r{};
        bwrite(W, b, key, bw, &r, Value{});
        c.inline_armed = r.outcome != KILN_GATE_REFUSED;
        c.inline_lo = L, c.inline_hi = H;
    }

    static void track_lag(World& W, Cell& c, uint64_t step) {
        if (step == c.lag_step) return;
        if (c.lag_step) {
            auto old = W.lag_steps.find(c.lag_step);
            if (!--old->second) W.lag_steps.erase(old);
        }
        if (step) ++W.lag_steps[step];
        c.lag_step = step;
    }

    static void checked(World& W, Cell& c, uint64_t step) {
        c.checked_step = step;
        if (c.in_rr) track_lag(W, c, c.has_step_hold() ? step : 0);
    }

    // re-apply a cell's step holds (the PRE hold point, a CHANGE, or an AFTER_PROGRAMS point)
    void check_cell(World& W, Cell& c, const Bind& b, uint64_t step) {
        ++W.stats.hold_checks;
        checked(W, c, step);
        c.dirty = false;
        const int32_t a = alive(b, c.gkey);
        if (a == KILN_GATE_KEY_AWAY) return;  // not here now (a character not in game): its holds stay armed, checked when back
        if (a != KILN_GATE_KEY_ALIVE) {
            // the thing is gone: its holds go (dropped, reported), nothing to revert
            if (owns_effects(b)) effect_invalidate(W, c, b, KILN_GATE_EFFECT_KEY_GONE);
            std::vector<HoldRec*> hs = c.holds;
            for (HoldRec* h : hs) {
                removed_row(W, h->mod, b.reg() + "[" + key_text_bind(b, c.gkey) + "]." + b.nm(), "dropped: the key names nothing now", {});
                remove_hold_rec(W, c, h, true);
            }
            return;
        }
        Value cur{};
        if (bread(b, c.gkey, &cur) != KILN_OK) return;
        // INT3: Kiln asked a value the game keeps as another (CLAMPED, also told later through complete()): that one is
        // what Kiln left, not a game change
        if (c.has_kept && c.has_left && same(c.left, c.asked) && same(cur, c.kept_value)) c.left = cur;
        const bool beneath = c.has_left && c.has_unheld && same(cur, c.left);
        if (c.has_left && !same(cur, c.left)) game_change(W, c, cur, "game");
        // the holds over the value beneath them: the game's new value when it changed the field, else the one they
        // composed over last time (the same result while the holds are the same: clamps are idempotent)
        const Value base = beneath ? c.unheld : cur;
        const Value hv = apply_holds(c, base, nullptr);
        Value now = hv;
        const bool kept_now = !same(hv, cur) && c.has_kept && same(hv, c.asked) && same(cur, c.kept_value);
        if (owns_effects(b)) {
            const bool scalar = !same(hv, cur) && !(kept_now && step - c.kept_step < kKeptRetrySteps);
            KilnGateBindWrite w{};
            w.bind = KILN_GATE_BIND_HOLD, w.value = hv, w.hi = hv;
            const auto hs = active_holds(c);
            if (!hs.empty()) {
                const HoldRec& h = *hs.back();
                w.owner = h.owner, w.generation = h.gen, w.removal = h.removal, w.flags = h.flags;
                w.source = KilnStr{h.source.data(), h.source.size()};
            }
            KilnGateResult r{};
            auto p = beffect(W, c, b, w, &r, cur, KILN_GATE_EFFECT_APPLY,
                            scalar ? KILN_GATE_EFFECT_F_WRITE_SCALAR : 0, 0, snap_mod(w.owner));
            p->has_base = true, p->base = base, p->base_from_receipt = !beneath;
            p->reconcile = !p->holds.empty();
            if (r.outcome == KILN_GATE_APPLIED || r.outcome == KILN_GATE_CLAMPED || r.outcome == KILN_GATE_PENDING) {
                if (scalar) ++W.stats.hold_writes;
                now = r.outcome == KILN_GATE_PENDING ? (scalar ? hv : cur) : r.after;
                if (r.outcome == KILN_GATE_CLAMPED) c.asked = hv, c.kept_value = r.after, c.has_kept = true, c.kept_step = step;
            } else now = cur;
            c.left = now, c.has_left = true;
            c.unheld = base, c.has_unheld = true, c.held_made = !same(now, base);
            if (!beneath || !p->reconcile) c.truth.unheld_revision = p->revision;  // it saw the game's value: assumed until the receipt
            c.published = now, c.has_published = true;
            publish(W, c, now);
            effect_ready(W, c, w, r, p);
            return;
        }
        if (kept_now && step - c.kept_step < kKeptRetrySteps) {
            now = cur;  // the game keeps this for the value the holds ask: nothing to send again (asked again later: kKeptRetrySteps)
        } else if (!same(hv, cur)) {
            // the ask again of a kept value starts the next kKeptRetrySteps whatever the binder answers (a PENDING one answers
            // no CLAMPED: it would ask at every check again)
            if (kept_now) c.kept_step = step;
            KilnGateBindWrite bw{};
            bw.bind = KILN_GATE_BIND_HOLD;
            bw.value = hv, bw.hi = hv;
            const std::vector<HoldRec*> hs = active_holds(c);
            if (!hs.empty()) bw.owner = hs.back()->owner, bw.generation = hs.back()->gen;
            KilnGateResult r{};
            bwrite(W, b, c.gkey, bw, &r, cur);
            if (r.outcome != KILN_GATE_REFUSED) {
                ++W.stats.hold_writes;
                now = kept(r, hv);  // the game kept another value (CLAMPED): that one, so the next check sees no game change
                if (r.outcome == KILN_GATE_CLAMPED && r.after.type != KILN_CV_NONE) c.asked = hv, c.kept_value = r.after, c.has_kept = true, c.kept_step = step;
                std::lock_guard l(W.tmx);
                c.last = now, c.has_last = true;
            } else {
                now = cur;
            }
        }
        c.left = now, c.has_left = true;
        c.unheld = base, c.has_unheld = true, c.held_made = !same(now, base);
        c.published = now, c.has_published = true;
        publish(W, c, now);
    }

    void hold_phase(World& W, uint64_t step, uint32_t point, uint32_t only_kind) {
        if (!cfg.holds) return;
        const uint64_t t0 = env.now_us(env.user);
        // CHANGE: cells a binder reported written
        std::vector<CellKey> changed;
        changed.swap(W.dirty);
        for (const CellKey& ck : changed) {
            auto c = W.cells.find(ck);
            if (c != W.cells.end() && c->second.dirty) {
                const Bind b = bind_of(c->second.key.field);
                if (b.ok && !b.failed) check_cell(W, c->second, b, step);
            }
        }
        if (point != KILN_GATE_POINT_PRE) return;
        // STEP at PRE: round-robin within the budget, lag reported for cells not reached
        const size_t n = W.rr.size();
        size_t done = 0;
        for (; done < n && !W.rr.empty(); ++done) {
            if (done > 0 && env.now_us(env.user) - t0 > cfg.hold_budget_us) break;
            if (W.rr_pos >= W.rr.size()) W.rr_pos = 0;
            const CellKey ck = W.rr[W.rr_pos];
            auto it = W.cells.find(ck);
            bool keep = false;
            if (it != W.cells.end()) {
                Cell& c = it->second;
                keep = c.has_step_hold();
                if (keep && c.checked_step != step) {
                    const Bind b = bind_of(ck.field);
                    if (b.ok && !b.failed && b.hold_point == KILN_GATE_POINT_PRE) check_cell(W, c, b, step);
                }
                if (!keep) c.in_rr = false;
            }
            if (!keep) {
                W.rr[W.rr_pos] = W.rr.back();
                W.rr.pop_back();
            } else {
                ++W.rr_pos;
            }
        }
        const uint64_t oldest = W.lag_steps.empty() ? step : W.lag_steps.begin()->first;
        const uint64_t lag_max = step > oldest ? step - oldest : 0;
        W.stats.hold_lag_max = static_cast<uint32_t>(std::min<uint64_t>(lag_max, UINT32_MAX));
        (void)only_kind;
    }

    KilnResult run_holds(uint32_t kind_id, uint64_t step) {
        if (t_in_turn) return KILN_ERR_WRONG_THREAD;
        uint32_t wk;
        {
            std::shared_lock l(kmu);
            if (!kind_id || kind_id > kinds.size() || !kinds[kind_id - 1]->alive) return KILN_ERR_NOT_FOUND;
            wk = world_of(*kinds[kind_id - 1]);
        }
        if (!env.on_world_thread(env.user, wk)) return KILN_ERR_WRONG_THREAD;
        World& W = worlds[wk];
        std::lock_guard tl(W.tmx);
        ++t_in_turn;
        auto it = W.after_programs.find(kind_id - 1);
        if (it != W.after_programs.end()) {
            std::vector<CellKey> gone;
            for (const CellKey& ck : it->second) {
                auto c = W.cells.find(ck);
                bool keep = false;
                if (c != W.cells.end())
                    for (HoldRec* h : c->second.holds) keep |= h->armed && !h->parked && h->cadence == KILN_GATE_CADENCE_STEP;
                if (!keep) { gone.push_back(ck); continue; }
                const Bind b = bind_of(ck.field);
                if (b.ok && !b.failed && cfg.holds) check_cell(W, c->second, b, step);
            }
            for (const CellKey& ck : gone) it->second.erase(ck);
        }
        --t_in_turn;
        return KILN_OK;
    }

    // ---- control entries ----
    void set_removal_cell(World& W, Cell& c, Entry& e) {
        const OwnerSnap& o = tsnap(W, e.owner);
        std::lock_guard l(W.tmx);
        for (OwnerRow& r : c.rows)
            if (r.mod == o.mod) r.removal = e.removal;
        for (HoldRec* h : c.holds)
            if (h->mod == o.mod) h->removal = e.removal;
    }
    void note_cell(World& W, Cell& c, Entry& e) {
        const OwnerSnap& o = tsnap(W, e.owner);
        journal_touch(W, c, e.value);
        std::lock_guard l(W.tmx);
        OwnerRow& r = row_of_locked(W, c, o, e.kind == KILN_GATE_ACTION ? KILN_GATE_ACTION : KILN_GATE_ONCE);
        if (r.writes == 0) r.before = e.value;
        r.flags = e.flags;
        r.after = e.hi, r.value = e.hi, r.step = W.step, r.source = e.source, r.owner = e.owner;
        ++r.writes;
        ring_push(c, W.step, e.kind, o.label, e.value, e.hi);
        c.last = e.hi, c.has_last = true, c.touched = W.step, c.left = e.hi, c.has_left = true;
        c.unheld = e.hi, c.has_unheld = true, c.held_made = false;  // a plain write: beneath any hold
        c.truth.unheld_revision = W.effect_revision + 1;
        c.published = e.hi, c.has_published = true;
        publish(W, c, e.hi);
    }
    void foreign_cell(World& W, Cell& c, Entry& e) {
        if (!c.journal && c.holds.empty()) return;  // D10
        game_change(W, c, e.value, e.source.empty() ? "game" : e.source);
        bool change = false;
        for (HoldRec* h : c.holds) change |= h->armed && h->cadence == KILN_GATE_CADENCE_CHANGE;
        if (change && !c.dirty) {
            c.dirty = true;
            W.dirty.push_back(c.key);
        }
    }

    // ---- actions, layers, raw ----
    void process_action(World& W, Entry& e) {
        const Bind b = bind_of(e.field);
        const std::string ref = b.ok ? b.reg() + "[" + key_text_bind(b, e.key) + "]." + b.nm() : "?";
        const OwnerSnap& o = tsnap(W, e.owner);
        if (!b.ok || b.failed || !b.desc.action) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:no_binder: " + ref + " has no action", 0, ref);
            return;
        }
        if (alive(b, e.key) != 1) {
            finish(W.kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:stale_key: " + ref + " names nothing now", 0, ref);
            return;
        }
        KilnGateBindWrite bw{};
        bw.size = sizeof bw;
        bw.bind = KILN_GATE_BIND_ACTION;
        bw.field = b.local;
        bw.owner = e.owner;
        bw.generation = o.gen;
        bw.ticket = e.ticket;
        bw.step = W.step;
        bw.flags = e.flags;
        bw.json = KilnStr{e.json.data(), e.json.size()};
        bw.source = KilnStr{e.source.data(), e.source.size()};
        bw.value = e.value;
        KilnGateResult r{};
        r.size = sizeof r;
        r.ticket = e.ticket;
        r.step = W.step;
        r.outcome = KILN_GATE_APPLIED;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!guarded(*b.kind, [&] { rc = b.desc.action(b.desc.user, &e.key, &bw, &r); })) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:no_binder: the binder of " + b.reg() + " faulted", 0, ref);
            return;
        }
        if (rc != KILN_OK && r.outcome == KILN_GATE_APPLIED) r.outcome = KILN_GATE_REFUSED;
        {
            std::lock_guard l(W.tmx);
            ++W.action_counts[b.reg() + "." + b.nm() + "\x1f" + o.label];
        }
        if (r.outcome == KILN_GATE_PENDING) pend(W, e.ticket, r.before, r.after, 0);
        else finish(W.kind, e.ticket, r.outcome, &r.before, &r.after, r.reason, 0, ref);
        if (r.outcome == KILN_GATE_REFUSED) note_refusal(W, o.mod, r.reason, b.space);
    }

    void process_layer(World& W, Entry& e) {
        const Bind b = bind_of(e.field);
        const std::string ref = b.ok ? b.reg() + "[" + key_text_bind(b, e.key) + "]." + b.nm() : "?";
        const OwnerSnap& o = tsnap(W, e.owner);
        if (!b.ok || b.failed) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:no_binder: " + ref, 0, ref);
            return;
        }
        KilnGateBindWrite bw{};
        bw.bind = KILN_GATE_BIND_LAYER;
        bw.op = e.wop;
        bw.value = e.value;
        bw.removal = e.removal;
        bw.owner = e.owner;
        bw.generation = o.gen;
        bw.ticket = e.ticket;
        bw.flags = e.flags;
        bw.json = KilnStr{e.json.data(), e.json.size()};
        bw.source = KilnStr{e.source.data(), e.source.size()};
        KilnGateResult r{};
        bwrite(W, b, e.key, bw, &r, Value{});
        if (r.outcome == KILN_GATE_PENDING) pend(W, e.ticket, r.before, r.after, 0);
        else finish(W.kind, e.ticket, r.outcome, &r.before, &r.after, r.reason, 0, ref);
        if (r.outcome == KILN_GATE_REFUSED) note_refusal(W, o.mod, r.reason, b.space);
    }

    // a list field's ops (json) go to the binder as they are; journaled as a list row of the owner with its removal
    // choice. The Gate cannot put a list back itself: on removal (D11) it asks the binder (BIND_REVERT of the field for
    // the owner: the binder keeps each owner's list ops as its layers) and reports "kept: <why>" when the binder cannot
    void process_list(World& W, Entry& e) {
        const Bind b = bind_of(e.field);
        const std::string ref = b.ok ? b.reg() + "[" + key_text_bind(b, e.key) + "]." + b.nm() : "?";
        const OwnerSnap& o = tsnap(W, e.owner);
        if (!b.ok || b.failed) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:no_binder: " + ref, 0, ref);
            return;
        }
        if (alive(b, e.key) != 1) {
            finish(W.kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:stale_key: " + ref + " names nothing now", 0, ref);
            return;
        }
        // a field saved with the world (G1b): the list before this owner's first op, and after each, for the gate/ bundles
        const bool keep_json = !(e.flags & KILN_GATE_SESSION) && saved_field(b, e.field);
        std::string before_json;
        bool first = false;
        if (keep_json) {
            {
                std::lock_guard l(W.tmx);
                auto it = W.cells.find(cell_of(e.field, e.key));
                first = true;
                if (it != W.cells.end())
                    for (const OwnerRow& r : it->second.rows)
                        if (r.mod == o.mod && r.kind == kRowList) first = r.before_json.empty();
            }
            if (first) bread_json(b, e.key, &before_json);
        }
        KilnGateBindWrite bw{};
        bw.bind = KILN_GATE_BIND_ONCE;
        bw.value = e.value;
        bw.owner = e.owner;
        bw.generation = o.gen;
        bw.ticket = e.ticket;
        bw.flags = e.flags;
        bw.json = KilnStr{e.json.data(), e.json.size()};
        bw.source = KilnStr{e.source.data(), e.source.size()};
        KilnGateResult r{};
        bwrite(W, b, e.key, bw, &r, Value{});
        if (r.outcome != KILN_GATE_REFUSED) {
            // PENDING: the binder writes later; its value is read at the owner's next op (the last read one is saved)
            std::string after_json;
            if (keep_json && r.outcome == KILN_GATE_APPLIED) bread_json(b, e.key, &after_json);
            Cell& c = cell(W, cell_of(e.field, e.key), e.key);
            journal_touch(W, c, Value{});
            std::lock_guard l(W.tmx);
            OwnerRow& row = row_of_locked(W, c, o, kRowList);
            if (first && !before_json.empty()) set_json(W, row.before_json, std::move(before_json));
            if (!after_json.empty()) set_json(W, row.after_json, std::move(after_json));
            row.flags = e.flags;
            row.step = W.step, row.source = e.source, row.owner = e.owner, row.removal = e.removal;
            if (row.orphan) { row.orphan = false; if (W.orphans) --W.orphans; }
            ++row.writes;
            ring_push(c, W.step, KILN_GATE_ONCE, o.label, Value{}, Value{});
            c.touched = W.step;
        }
        if (r.outcome == KILN_GATE_PENDING) pend(W, e.ticket, r.before, r.after, 0);
        else finish(W.kind, e.ticket, r.outcome, &r.before, &r.after, r.reason, 0, ref);
        if (r.outcome == KILN_GATE_REFUSED) note_refusal(W, o.mod, r.reason, b.space);
    }

    static std::string hex_of(const std::string& bytes) {
        static const char* d = "0123456789abcdef";
        std::string s;
        for (unsigned char c : bytes) s += d[c >> 4], s += d[c & 15];
        return s;
    }
    static bool bytes_of(const Entry& e, size_t n, std::string* out) {
        out->clear();
        if (!e.json.empty()) {
            std::string h;
            for (char c : e.json)
                if (c != ' ' && c != '"') h += c;
            if (h.rfind("0x", 0) == 0) h = h.substr(2);
            if (h.size() != n * 2) return false;
            for (size_t i = 0; i < n; ++i) {
                const auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
                const int hi = v(h[2 * i]), lo = v(h[2 * i + 1]);
                if (hi < 0 || lo < 0) return false;
                *out += static_cast<char>(hi * 16 + lo);
            }
            return true;
        }
        if (n > 8) return false;
        const uint64_t x = static_cast<uint64_t>(e.value.i);
        for (size_t i = 0; i < n; ++i) *out += static_cast<char>((x >> (8 * i)) & 0xff);
        return true;
    }

    // raw writes and patches (DESIGN 5.1): classified once, covered fields named; generation 0 is never refused for
    // classification or coverage (labelled, as today: R3), generation 1 is
    void process_raw(World& W, Entry& e) {
        const OwnerSnap& o = tsnap(W, e.owner);
        KilnGateRawBackend rb{};
        {
            std::shared_lock l(kmu);
            if (have_raw) rb = raw;
        }
        char ref[64];
        std::snprintf(ref, sizeof ref, "raw[addr:0x%llx:%llu]", static_cast<unsigned long long>(e.key.a),
                      static_cast<unsigned long long>(e.key.b));
        if (!rb.write || !rb.read || !rb.classify) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:no_binder: the Native tier's back-end is not running", 0, ref);
            return;
        }
        const uintptr_t a = static_cast<uintptr_t>(e.key.a);
        const size_t n = static_cast<size_t>(e.key.b);
        std::string bytes;
        if (!bytes_of(e, n, &bytes)) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:not_exact: the bytes do not match the ref's length", 0, ref);
            return;
        }
        uint32_t cls = KILN_GATE_RAW_UNKNOWN;
        char cov[160] = {};
        uint32_t covered = 0;
        struct Probe {
            KilnGateRawBackend* b;
            uintptr_t addr;
            size_t len;
            uint32_t* cls;
            uint32_t* covered;
            char* name;
        } probe{&rb, a, n, &cls, &covered, cov};
        if (!env.guard(env.user, [](void* p) {
                auto* x = static_cast<Probe*>(p);
                *x->cls = x->b->classify(x->b->user, x->addr, x->len);
                *x->covered = x->b->covered ? x->b->covered(x->b->user, x->addr, x->len, x->name, 160) : 0;
            }, &probe))
            cls = KILN_GATE_RAW_UNMAPPED;
        const bool patch = e.kind == KILN_GATE_RAW_PATCH;
        const bool fits = patch ? (cls == KILN_GATE_RAW_GAME_CODE || cls == KILN_GATE_RAW_GAME_RDATA) : cls == KILN_GATE_RAW_GAME_DATA;
        static const char* const cls_name[] = {"unknown", "game code", "game data", "Kiln's image", "another module's image", "unmapped", "game read-only data"};
        const std::string cname = cls < 7 ? cls_name[cls] : "unknown";
        if (cls == KILN_GATE_RAW_UNMAPPED || cls == KILN_GATE_RAW_KILN_IMAGE || (!fits && o.gen >= 1)) {
            const std::string why = "gate:raw_unsafe: " + std::string(ref) + " is " + cname + (patch ? " (patches take game code)" : " (writes take game data)");
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, why, 0, ref);
            note_refusal(W, o.mod, why, KILN_GATE_SPACE_RAW);
            return;
        }
        if (covered && o.gen >= 1) {
            const std::string why = "gate:raw_covered:" + std::string(cov) + ": write the field (" + cov + ") instead";
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, why, 0, ref);
            note_refusal(W, o.mod, why, KILN_GATE_SPACE_RAW);
            return;
        }
        std::string before(n, '\0');
        if (rb.read(rb.user, a, before.data(), n) != KILN_OK) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:raw_unsafe: " + std::string(ref) + " cannot be read", 0, ref);
            return;
        }
        RawRow row;
        row.address = a, row.n = n, row.owner = e.owner, row.mod = o.mod, row.label = o.label, row.source = e.source;
        row.gen = o.gen, row.cls = cls, row.kind = e.kind, row.removal = e.removal, row.before = before, row.after = bytes;
        row.step = W.step;
        row.covered = covered ? cov : "";
        row.ref = e.rawref;
        if (!fits) row.outcome = "labelled: " + cname + " (generation 0: kept as today)";
        KilnResult rc;
        if (patch) {
            KilnHandle ph = 0;
            rc = rb.patch ? rb.patch(rb.user, e.owner, a, bytes.data(), n, &ph) : KILN_ERR_UNAVAILABLE;
            row.patch = ph;
        } else {
            rc = rb.write(rb.user, a, bytes.data(), n);
        }
        if (rc != KILN_OK) {
            finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:raw_unsafe: the back-end refused " + std::string(ref), 0, ref);
            return;
        }
        Value bv = vint(0), av = vint(0);
        for (size_t i = 0; i < std::min<size_t>(n, 8); ++i) {
            bv.i |= static_cast<int64_t>(static_cast<unsigned char>(before[i])) << (8 * i);
            av.i |= static_cast<int64_t>(static_cast<unsigned char>(bytes[i])) << (8 * i);
        }
        {
            std::lock_guard l(W.tmx);
            raw_index(W, row);
            W.raw.push_back(std::move(row));
            trim_raw(W);
        }
        finish(W.kind, e.ticket, KILN_GATE_APPLIED, &bv, &av, fits ? "" : "gate:raw_unsafe: labelled (generation 0 keeps today's behaviour)", 0, ref);
    }

    // At most 4,096 raw rows per world (W.tmx held): past it, a row with nothing left to put back goes first: a closed one,
    // then a kept one (removal KEEP: an old native mod's ownerless writes, "hooks:<dll>"), and only then the oldest (review
    // of G5a: the oldest went whenever no row was closed, so an old native mod writing many places pushed out a mod's
    // write that its removal still had to revert)
    void trim_raw(World& W) {
        if (W.raw.size() <= 4096) return;
        auto it = std::find_if(W.raw.begin(), W.raw.end(), [](const RawRow& r) { return r.closed; });
        if (it == W.raw.end())
            it = std::find_if(W.raw.begin(), W.raw.end(), [](const RawRow& r) { return r.removal == KILN_GATE_REMOVAL_KEEP && r.kind == KILN_GATE_RAW_WRITE; });
        if (it == W.raw.end()) it = W.raw.begin();
        if (it->orphan) {
            if (W.orphans) --W.orphans;
            if (it->deadline == kInfTurn && W.waiting) --W.waiting;
        }
        for (auto [a, z] = W.raw_at.equal_range(it->address); a != z; ++a)
            if (a->second == it->seq) {
                W.raw_at.erase(a);
                break;
            }
        W.raw.erase(it);
    }

    // INT3: a new raw row's seq and index entry (W.tmx held; before it is appended)
    void raw_index(World& W, RawRow& r) {
        r.seq = ++W.raw_seq;
        W.raw_at.emplace(r.address, r.seq);
        W.raw_span = std::max(W.raw_span, r.n);
    }
    RawRow* raw_by_seq(World& W, uint64_t seq) {
        auto it = std::lower_bound(W.raw.begin(), W.raw.end(), seq, [](const RawRow& r, uint64_t q) { return r.seq < q; });
        return it != W.raw.end() && it->seq == seq ? &*it : nullptr;
    }
    // the newest open row that covers part of [lo, hi), or null (W.tmx held)
    RawRow* raw_newest(World& W, uintptr_t lo, uintptr_t hi) {
        RawRow* best = nullptr;
        for (auto it = W.raw_at.lower_bound(lo > W.raw_span ? lo - W.raw_span : 0); it != W.raw_at.end() && it->first < hi;) {
            ++W.stats.raw_looks;
            RawRow* r = raw_by_seq(W, it->second);
            if (!r || r->closed) {
                it = W.raw_at.erase(it);  // put back (closed rows never open again) or trimmed
                continue;
            }
            if (r->address + r->n > lo && (!best || r->seq > best->seq)) best = r;
            ++it;
        }
        return best;
    }

    // ---- G5a: raw writes and patches the Native tier's back-end applied itself (note_raw), and patches it restored ----
    // The bytes are in place already (an old kiln.hooks member's immediacy): the row is classified and covered for the
    // report (labelled, never refused), journaled with the bytes before and after, and reverted (write) at the owner's
    // removal as process_raw's rows are. A row of an owner revoked before this turn starts orphaned (its revoke has
    // been processed already); a patch's row closes when the back-end says it restored it.
    void note_raw_row(World& W, Entry& e) {
        const RawNote& n = *e.rn;
        const OwnerSnap& o = tsnap(W, e.owner);
        // the same owner writing the same place again (a value written every step): one row, its last bytes after (the
        // journal of that place, not one row per write: D10). Only when that owner's row is the newest open row of the
        // place (review of G5a): another writer's row in between (another mod's write, a Gate RAW_WRITE) leaves this write
        // a row of its own, so each removal puts back the bytes beneath its own write and removals unwind in order
        if (e.kind == KILN_GATE_RAW_WRITE) {
            std::lock_guard l(W.tmx);
            const uintptr_t lo = n.address, hi = n.address + n.after.size();
            // the newest open row of the place (W.raw_at), never a walk over every row (INT3)
            RawRow* it = raw_newest(W, lo, hi);
            if (it && it->noted && !it->orphan && it->owner == e.owner && it->kind == KILN_GATE_RAW_WRITE && it->address == n.address &&
                it->n == n.after.size()) {
                // the game changed the place since this owner's last write (the bytes beneath this write are not that
                // write's): the removal puts back the game's value beneath the last write, not a stale one
                if (n.before != it->after) it->before = n.before;
                it->after = n.after, it->step = W.step, it->removal = n.removal;
                ++it->writes;
                if (o.revoked) {
                    it->orphan = true;
                    it->deadline = deadline_for(W, o.mod);
                    ++W.orphans;
                    if (it->deadline == kInfTurn) ++W.waiting;
                }
                W.serial.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            // someone else's row (or another range) holds the place, or none does: a new row
        }
        KilnGateRawBackend rb{};
        {
            std::shared_lock l(kmu);
            if (have_raw) rb = raw;
        }
        uint32_t cls = KILN_GATE_RAW_UNKNOWN, covered = 0;
        char cov[160] = {};
        if (rb.classify) {
            struct Probe {
                KilnGateRawBackend* b;
                uintptr_t addr;
                size_t len;
                uint32_t* cls;
                uint32_t* covered;
                char* name;
            } probe{&rb, n.address, n.after.size(), &cls, &covered, cov};
            if (!env.guard(env.user, [](void* p) {
                    auto* x = static_cast<Probe*>(p);
                    *x->cls = x->b->classify(x->b->user, x->addr, x->len);
                    *x->covered = x->b->covered ? x->b->covered(x->b->user, x->addr, x->len, x->name, 160) : 0;
                }, &probe))
                cls = KILN_GATE_RAW_UNKNOWN, covered = 0;
        }
        const bool patch = e.kind == KILN_GATE_RAW_PATCH;
        const bool fits = patch ? (cls == KILN_GATE_RAW_GAME_CODE || cls == KILN_GATE_RAW_GAME_RDATA) : cls == KILN_GATE_RAW_GAME_DATA;
        static const char* const cls_name[] = {"unknown", "game code", "game data", "Kiln's image", "another module's image", "unmapped", "game read-only data"};
        RawRow row;
        row.address = n.address, row.n = n.after.size(), row.owner = e.owner, row.mod = o.mod, row.label = o.label;
        row.source = n.source, row.gen = o.gen, row.cls = cls, row.kind = e.kind, row.removal = n.removal;
        row.before = n.before, row.after = n.after, row.patch = n.patch, row.step = W.step;
        row.covered = covered ? cov : "";
        row.ref = n.ref;
        row.noted = true;
        if (!fits) row.outcome = std::string("labelled: ") + (cls < 7 ? cls_name[cls] : "unknown") + " (written through kiln.hooks, as before the Gate)";
        if (o.revoked && !patch) {  // its owner went before this turn: removed with the owner's other rows
            row.orphan = true;
            row.deadline = deadline_for(W, o.mod);
            ++W.orphans;
            if (row.deadline == kInfTurn) ++W.waiting;  // the session ends: waiting for the final save, as process_revokes'
        }
        std::lock_guard l(W.tmx);
        raw_index(W, row);
        W.raw.push_back(std::move(row));
        trim_raw(W);
        W.serial.fetch_add(1, std::memory_order_relaxed);
    }
    void close_raw_row(World& W, Entry& e) {
        for (RawRow& r : W.raw)
            if (r.kind == KILN_GATE_RAW_PATCH && r.patch == e.handle && !r.closed) {
                r.closed = true;
                r.outcome = e.source;
                removed_row(W, r.mod, "raw[" + raw_text(r) + "]", e.source, {});
                return;
            }
    }

    // ---- transactions: one turn, all or nothing ----
    void run_txn(World& W, Entry& t) {
        std::vector<Entry>& b = *t.batch;
        if (!b.empty() && b.front().txn_epoch != W.txn_epoch) {
            constexpr std::string_view why = "gate:stale_key: the world stopped";
            for (const Entry& e : b) finish(W.kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, why);
            finish(W.kind, t.ticket, KILN_GATE_DROPPED, nullptr, nullptr, why);
            return;
        }
        // checks first: a refusal of one refuses all
        std::string why;
        for (Entry& e : b) {
            std::string r;
            bool req = false;
            uint32_t space = 0;
            precheck(e, &r, &req, &space);
            if (r.empty() && world_index(e.field) != W.kind) r = "gate:txn: every write of a transaction must be in one world";
            if (r.empty() && e.kind != KILN_GATE_ONCE) r = "gate:txn: a transaction takes ONCE writes";
            if (r.empty()) {
                const Bind bi = bind_of(e.field);
                if (bi.desc.flags & KILN_GATE_KIND_LAYERED) r = "gate:txn: definitions edits take a registry transaction";
                else if (!(bi.flags & KILN_GATE_FIELD_TRANSACTIONAL) || (bi.flags & KILN_GATE_F_LIST))
                    r = "gate:txn: " + bi.reg() + "." + bi.nm() + " does not support synchronous transaction rollback";
                else if (alive(bi, e.key) != 1) r = "gate:stale_key: " + bi.reg() + " names nothing now";
            }
            if (!r.empty()) { why = r; break; }
        }
        struct Undo {
            uint32_t field;
            KilnGateKey key;
            Value value;
        };
        std::vector<Undo> applied;
        if (why.empty()) {
            // apply cell by cell; a binder refusal rolls the applied cells back
            std::vector<std::vector<Entry>> cells;
            std::unordered_map<CellKey, size_t, CellKeyHash> ci;
            for (Entry& e : b) {
                const CellKey ck = cell_of(e.field, e.key);
                auto it = ci.find(ck);
                if (it == ci.end()) { ci.emplace(ck, cells.size()); cells.emplace_back(); cells.back().push_back(std::move(e)); }
                else cells[it->second].push_back(std::move(e));
            }
            // a rollback leaves no trace: the cells (journal rows, published and composed values), the turn's results
            // and notices so far, and the counters are put back as they were before the transaction
            struct CellSnap {
                CellKey ck;
                bool existed = false;
                Cell cell;
            };
            std::vector<CellSnap> snaps;
            for (auto& ce : cells) {
                CellSnap sn;
                sn.ck = cell_of(ce.front().field, ce.front().key);
                auto it = W.cells.find(sn.ck);
                if (it != W.cells.end()) sn.existed = true, sn.cell = it->second;
                snaps.push_back(std::move(sn));
            }
            const size_t fins0 = W.fins.size(), finished0 = W.finished.size(), pubs0 = W.pubs.size();
            const Stats stats0 = W.stats;
            for (auto& ce : cells) {
                Value undo{};
                std::string r;
                if (!compose_cell(W, ce, &undo, &r)) {
                    why = r.empty() ? "gate:txn: a write was refused" : r;
                    break;
                }
                if (undo.type != KILN_CV_NONE) applied.push_back({ce.front().field, ce.front().key, undo});
            }
            if (!why.empty()) {
                for (auto it = applied.rbegin(); it != applied.rend(); ++it) {
                    const Bind bi = bind_of(it->field);
                    KilnGateBindWrite bw{};
                    bw.bind = KILN_GATE_BIND_REVERT;
                    bw.flags = KILN_GATE_BIND_F_TXN;
                    bw.value = it->value, bw.hi = it->value;
                    KilnGateResult r{};
                    bwrite(W, bi, it->key, bw, &r, it->value);
                }
                {
                    std::lock_guard l(W.tmx);
                    for (CellSnap& sn : snaps) {
                        auto it = W.cells.find(sn.ck);
                        if (it != W.cells.end()) {
                            track_lag(W, it->second, sn.cell.lag_step);
                            W.journal_bytes -= std::min(W.journal_bytes, journal_cost(it->second));
                            if (it->second.journal && W.journal_cells) --W.journal_cells;
                        }
                        if (sn.existed) {
                            W.journal_bytes += journal_cost(sn.cell);
                            if (sn.cell.journal) ++W.journal_cells;
                            W.cells[sn.ck] = std::move(sn.cell);
                        } else if (it != W.cells.end()) {
                            W.cells.erase(it);
                        }
                    }
                }
                W.pubs.resize(std::min(W.pubs.size(), pubs0));
                W.fins.resize(std::min(W.fins.size(), fins0));
                W.finished.resize(std::min(W.finished.size(), finished0));
                W.stats.applied = stats0.applied, W.stats.clamped = stats0.clamped;
                W.stats.refused = stats0.refused, W.stats.dropped = stats0.dropped;
                for (auto& ce : cells)
                    for (Entry& e : ce) finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:txn: " + why);
                finish(W.kind, t.ticket, KILN_GATE_REFUSED, nullptr, nullptr, why, KILN_GATE_RESULT_TXN);
                return;
            }
            finish(W.kind, t.ticket, KILN_GATE_APPLIED, nullptr, nullptr, "", KILN_GATE_RESULT_TXN);
            return;
        }
        for (Entry& e : b) finish(W.kind, e.ticket, KILN_GATE_REFUSED, nullptr, nullptr, "gate:txn: " + why);
        finish(W.kind, t.ticket, KILN_GATE_REFUSED, nullptr, nullptr, why, KILN_GATE_RESULT_TXN);
    }

    // Stop admissions under kmu. Descriptor and field storage remains valid for readers holding snapshots.
    void retire_kind_locked(Kind& k) {
        k.calls.close();
        k.alive = false;
        kind_by_name.erase(k.registry);
        const auto owned = [&](uint32_t field) { return field >= k.first && field - k.first < k.count; };
        std::erase_if(aliases, [&](const auto& a) { return owned(a.first); });
        std::erase_if(claims, [&](const auto& c) { return owned(c.second.field); });
    }

    // ---- removal: revokes, orphans, the reload grace ----
    void owner_revoked(KilnOwner owner) {
        std::vector<KilnOwner> subs_to_revoke;
        bool known = false;
        {
            std::lock_guard l(omu);
            auto it = owners.find(owner);
            if (it != owners.end()) {
                known = true;
                it->second.revoked = true;
                subs_to_revoke = it->second.subs;
            }
            revokes.fetch_add(1, std::memory_order_release);
        }
        std::vector<Kind*> retiring_kinds;
        {
            std::unique_lock l(kmu);
            for (const auto& k : kinds) {
                if (k->builtin_raw || k->service != owner) continue;
                if (k->alive) retire_kind_locked(*k);
                if (!k->calls.retired()) retiring_kinds.push_back(k.get());
            }
        }
        std::vector<std::shared_ptr<Sub>> retiring;
        {
            std::lock_guard l(smu);
            for (const auto& sub : subs) {
                if (sub->owner != owner) continue;
                sub->calls.close();
                retiring.push_back(sub);
            }
        }
        for (Kind* k : retiring_kinds) k->calls.wait();
        for (const auto& sub : retiring) sub->calls.wait();
        if (!retiring.empty()) prune_subs();
        std::vector<uint64_t> dropped;
        {
            std::lock_guard l(xmu);
            for (auto it = txns.begin(); it != txns.end();) {
                if (it->second.owner == owner) {
                    for (Entry& e : it->second.writes) dropped.push_back(e.ticket);
                    it = txns.erase(it);
                } else {
                    ++it;
                }
            }
        }
        if (!dropped.empty()) {
            std::lock_guard l(rmu);
            for (const uint64_t t : dropped) {
                auto it = results.find(t);
                if (it != results.end()) {
                    it->second.r.outcome = KILN_GATE_DROPPED;
                    set_reason(it->second.r.reason, "gate:revoked: its owner was revoked");
                }
            }
        }
        if (known) {
            std::lock_guard l(vmu);
            for (World& W : worlds) W.revokes.push_back(owner);
        }
        for (KilnOwner s : subs_to_revoke) env.owner_revoke(env.user, s);  // revoking the host revokes its sub-owners
    }

    void process_revokes(World& W) {
        std::vector<KilnOwner> rv;
        {
            std::lock_guard l(vmu);
            rv.swap(W.revokes);
        }
        if (rv.empty()) return;
        std::unordered_set<KilnOwner> set(rv.begin(), rv.end());
        std::unordered_map<KilnOwner, std::string> mods;
        for (KilnOwner o : rv) mods[o] = snap_mod(o);
        for (auto& [ck, c] : W.cells) {
            for (HoldRec* h : c.holds)
                if (set.count(h->owner) && !h->orphan) {
                    h->orphan = true;
                    h->deadline = deadline_for(W, h->mod);
                    ++W.orphans;
                    if (h->deadline == kInfTurn) ++W.waiting;
                }
            for (OwnerRow& r : c.rows)
                if (set.count(r.owner) && !r.orphan && (r.kind == KILN_GATE_ONCE || r.kind == kRowList)) {
                    r.orphan = true;
                    r.deadline = deadline_for(W, r.mod);
                    ++W.orphans;
                    if (r.deadline == kInfTurn) ++W.waiting;
                }
        }
        for (RawRow& r : W.raw)
            if (set.count(r.owner) && !r.closed) {
                if (r.kind == KILN_GATE_RAW_PATCH && r.noted) {
                    // an old kiln.hooks patch: restored by the owner's revoke_owner (today's rule), which the back-end tells
                    // with raw_closed; until then it stays in place and open in the report
                } else if (r.kind == KILN_GATE_RAW_PATCH) {  // the back-end restores patches of a revoked owner (today's rule)
                    r.closed = true;
                    r.outcome = "restored";
                    removed_row(W, r.mod, "raw[" + raw_text(r) + "]", "restored", {});
                } else if (!r.orphan) {
                    r.orphan = true;
                    r.deadline = deadline_for(W, r.mod);
                    ++W.orphans;
                    if (r.deadline == kInfTurn) ++W.waiting;
                }
            }
    }
    std::string snap_mod(KilnOwner o) {
        std::lock_guard l(omu);
        auto it = owners.find(o);
        return it == owners.end() ? std::string() : it->second.mod;
    }
    uint64_t deadline_for(World& W, const std::string& mod) {
        if (W.ending.load()) return kInfTurn;  // the session ends: kept as they are for the final save, never removed now
        {
            std::lock_guard l(omu);
            if (reloading.count(mod)) return kReloadTurn;
        }
        return W.turn_no + cfg.reload_grace_turns;
    }

    void expire_orphans(World& W) {
        if (!W.orphans) return;
        // only restored rows waiting for their mod: look for its owner every 32 turns, not every turn
        if (W.orphans == W.waiting && W.turn_no % 32 != 0) return;
        ++W.stats.orphan_scans;
        std::unordered_map<std::string, KilnOwner> live;
        auto live_of = [&](const std::string& mod) {
            auto it = live.find(mod);
            if (it != live.end()) return it->second;
            const KilnOwner o = live_owner_of(mod);
            live.emplace(mod, o);
            return o;
        };
        auto grace_left = [&](const std::string& mod) {
            std::lock_guard l(omu);
            if (reloading.count(mod)) return true;
            auto it = mod_seen_turn.find(mod);
            // a new instance of the mod appeared: one more turn for it to take its holds again
            const uint64_t seen = it == mod_seen_turn.end() ? 0 : it->second;
            return W.kind == KILN_WORLD_SERVER ? W.turn_no < seen + cfg.reload_grace_turns + 1 : false;
        };
        auto reloading_now = [&](const std::string& mod) {
            std::lock_guard l(omu);
            return reloading.count(mod) != 0;
        };
        // a reload ended (mod_reload END): the grace runs from now; restored rows wait for the mod's live owner
        auto settle = [&](const std::string& mod, uint64_t& deadline, KilnOwner& owner, bool& orphan) {
            if (deadline == kReloadTurn && !reloading_now(mod)) deadline = W.turn_no + cfg.reload_grace_turns;
            if (deadline == kInfTurn) {
                if (const KilnOwner n = live_of(mod)) {
                    owner = n;
                    orphan = false;
                    if (W.orphans) --W.orphans;
                    if (W.waiting) --W.waiting;
                }
            }
        };
        std::vector<std::pair<Cell*, HoldRec*>> holds_out;
        std::vector<std::pair<Cell*, size_t>> rows_out;
        for (auto& [ck, c] : W.cells) {
            for (HoldRec* h : c.holds) {
                if (h->orphan) settle(h->mod, h->deadline, h->owner, h->orphan);
                if (!h->orphan || h->deadline > W.turn_no) continue;
                const KilnOwner n = live_of(h->mod);
                if (n && grace_left(h->mod)) { h->deadline = W.turn_no + 1; continue; }
                holds_out.emplace_back(&c, h);
            }
            for (size_t i = 0; i < c.rows.size(); ++i) {
                OwnerRow& r = c.rows[i];
                if (r.orphan) settle(r.mod, r.deadline, r.owner, r.orphan);
                if (!r.orphan) r.away = false;  // the same mod came back first: its row is its own again
                if (r.orphan && r.away) {
                    // INT3 (D11): removed while its key was away: due when the key names its thing again (or nothing)
                    const Bind kb = bind_of(c.key.field);
                    if (kb.ok && alive(kb, c.gkey) == KILN_GATE_KEY_AWAY) continue;
                    r.away = false;
                    if (W.waiting) --W.waiting;
                    r.deadline = W.turn_no;
                }
                if (!r.orphan || r.deadline > W.turn_no) continue;
                const KilnOwner n = live_of(r.mod);
                if (n) {  // the same mod came back: ONCE rows are not reverted on a reload
                    r.owner = n;
                    r.orphan = false;
                    if (W.orphans) --W.orphans;
                    continue;
                }
                rows_out.emplace_back(&c, i);
            }
        }
        for (auto& [c, h] : holds_out) {
            const Bind b = bind_of(c->key.field);
            const std::string ref = b.reg() + "[" + key_text_bind(b, c->gkey) + "]." + b.nm();
            if (!b.ok) { remove_hold_rec(W, *c, h, true); continue; }
            const uint32_t how = h->removal;
            end_hold(W, *c, b, h, how, ref, live_of(h->mod) ? "not taken again after a reload" : "removed");
        }
        for (auto& [c, i] : rows_out) {
            OwnerRow& r = c->rows[i];
            r.orphan = false;
            if (W.orphans) --W.orphans;
            const Bind b = bind_of(c->key.field);
            if (!b.ok) continue;
            const std::string ref = b.reg() + "[" + key_text_bind(b, c->gkey) + "]." + b.nm();
            revert_row(W, *c, b, r, ref);
        }
        // raw rows, newest first: rows of one place unwind in order (each puts back the bytes beneath it). A reload's
        // (mod_reload) wait for its END, then the grace, as the cells' rows do; the same mod back: the rows are its new
        // owner's, so that owner's later real removal reverts them (D11; review of G5a: they kept the revoked owner and
        // kReloadTurn, never reverted, and the orphan made every turn scan)
        for (auto it = W.raw.rbegin(); it != W.raw.rend(); ++it) {
            RawRow& r = *it;
            if (!r.orphan) continue;
            settle(r.mod, r.deadline, r.owner, r.orphan);
            if (!r.orphan || r.deadline > W.turn_no) continue;
            r.orphan = false;
            if (W.orphans) --W.orphans;
            if (const KilnOwner n = live_of(r.mod)) {
                r.owner = n;
                continue;
            }
            revert_raw(W, r);
        }
    }

    // INT3 (D11): a removal whose key is away (a character not in game) waits for it: the row stays, orphaned with kInfTurn
    // (one of W.waiting: expire_orphans looks at it every 32 turns), saved with the world meanwhile, and is reverted when
    // the key is back (compare-before-write), or dropped when the key names nothing by then
    void wait_away(World& W, OwnerRow& r, const std::string& ref) {
        if (!r.orphan) ++W.orphans;
        r.orphan = true;
        r.deadline = kInfTurn;
        ++W.waiting;
        if (r.away) return;
        r.away = true;
        removed_row(W, r.mod, ref, "pending: " + ref + " is not here now; reverted when it is back", {});
    }

    void revert_row(World& W, Cell& c, const Bind& b, OwnerRow& r, const std::string& ref) {
        std::string outcome;
        std::string who;
        if (r.removal != KILN_GATE_REMOVAL_KEEP && (r.kind == kRowList || r.kind == KILN_GATE_ONCE) &&
            alive(b, c.gkey) == KILN_GATE_KEY_AWAY) {
            wait_away(W, r, ref);
            return;
        }
        if (owns_effects(b) && r.kind == KILN_GATE_ONCE) {
            Value cur{};
            const bool live = alive(b, c.gkey) == KILN_GATE_KEY_ALIVE && bread(b, c.gkey, &cur) == KILN_OK;
            Value target = cur;
            if (r.removal == KILN_GATE_REMOVAL_KEEP) outcome = "kept";
            else if (!live) outcome = "dropped";
            else if (same(cur, r.after)) target = apply_holds(c, r.before, nullptr), outcome = "reverted";
            else {
                outcome = "drifted";
                for (const OwnerRow& o : c.rows)
                    if (&o != &r && o.step >= r.step && o.kind == KILN_GATE_ONCE) who = o.label;
                if (who.empty()) who = c.game_who.empty() ? "unknown" : c.game_who;
            }
            KilnGateBindWrite w{};
            w.bind = KILN_GATE_BIND_REVERT, w.value = target, w.hi = target;
            w.owner = r.owner, w.generation = r.gen, w.removal = r.removal, w.flags = r.flags;
            w.source = KilnStr{r.source.data(), r.source.size()};
            const uint32_t flags = !live ? KILN_GATE_EFFECT_F_NO_MEMORY
                                        : !same(target, cur) ? KILN_GATE_EFFECT_F_WRITE_SCALAR : 0;
            r.kind = kRowClosed;
            if (!live) invalidate_effects(W, c);
            effect_cleanup(W, c, b, w, cur, outcome == "reverted" ? r.before : cur, live,
                           KILN_GATE_EFFECT_END_ONCE, flags, 0, r.mod, ref, outcome, who);
            return;
        }
        if (r.removal == KILN_GATE_REMOVAL_KEEP) {
            outcome = "kept";
        } else if (r.kind == kRowList) {
            // a list: the binder puts back what this owner's list ops changed (its own layers), or says why it cannot
            if (alive(b, c.gkey) != 1) {
                outcome = "dropped";
            } else {
                KilnGateBindWrite bw{};
                bw.bind = KILN_GATE_BIND_REVERT;
                bw.owner = r.owner, bw.generation = r.gen, bw.removal = KILN_GATE_REMOVAL_REVERT;
                bw.source = KilnStr{r.source.data(), r.source.size()};
                KilnGateResult res{};
                bwrite(W, b, c.gkey, bw, &res, Value{});
                outcome = res.outcome == KILN_GATE_REFUSED ? std::string("kept: ") + (res.reason[0] ? res.reason : "the binder cannot revert list ops")
                                                           : "reverted";
            }
        } else {
            Value cur{};
            if (alive(b, c.gkey) != 1 || bread(b, c.gkey, &cur) != KILN_OK) {
                outcome = "dropped";
            } else if (same(cur, r.after)) {
                // compare-before-write: the field still holds this mod's value. The value beneath it comes back,
                // under the holds that stay (they still apply over it)
                const Value target = apply_holds(c, r.before, nullptr);
                if (!same(cur, target)) {
                    KilnGateBindWrite bw{};
                    bw.bind = KILN_GATE_BIND_REVERT;
                    bw.value = target, bw.hi = target;
                    // review-gate-g12: the revert's own ticket, so a binder that puts the value back later (PENDING: kiln.assets'
                    // loaded scalars, off the world thread) can say what became of it (complete). PENDING before the call: the
                    // binder's thread may answer before it returns (its complete() then waits for this turn, so the row is
                    // there); an answer now drops the ticket.
                    bw.ticket = new_ticket(r.owner, c.key.field, W.kind, 0, &c.gkey);
                    pend(W, bw.ticket, cur, target, 0);
                    bw.source = KilnStr{r.mod.data(), r.mod.size()};  // G5b: the removed mod, for what the binder keeps per mod
                    KilnGateResult res{};
                    bwrite(W, b, c.gkey, bw, &res, cur);
                    if (res.outcome == KILN_GATE_PENDING) {
                        // not put back yet: the row says so, and the cell keeps the mod's value until the binder's complete()
                        r.kind = kRowClosed;
                        removed_row(W, r.mod, ref, "pending", {}, bw.ticket);
                        return;
                    }
                    {
                        std::lock_guard l(rmu);
                        results.erase(bw.ticket);
                    }
                    outcome = res.outcome == KILN_GATE_REFUSED ? "drifted" : "reverted";
                    if (res.outcome != KILN_GATE_REFUSED) {
                        const Value k = kept(res, target);
                        std::lock_guard l(W.tmx);
                        c.last = k, c.left = k;
                        c.unheld = r.before, c.has_unheld = true, c.held_made = !same(target, r.before);
                        c.published = k, c.has_published = true;
                        publish(W, c, k);
                    }
                } else {
                    outcome = "reverted";
                    c.unheld = r.before, c.has_unheld = true, c.held_made = !same(target, r.before);
                }
            } else {
                outcome = "drifted";
                // who changed it, if the journal knows: a later owner row, else the game
                for (const OwnerRow& o : c.rows)
                    if (&o != &r && o.step >= r.step && o.kind == KILN_GATE_ONCE) who = o.label;
                if (who.empty()) who = c.game_who.empty() ? "unknown" : c.game_who;
            }
        }
        r.kind = kRowClosed;
        removed_row(W, r.mod, ref, outcome, who);
    }

    void revert_raw(World& W, RawRow& r) {
        KilnGateRawBackend rb{};
        {
            std::shared_lock l(kmu);
            if (have_raw) rb = raw;
        }
        const std::string ref = "raw[" + raw_text(r) + "]";
        r.closed = true;
        if (r.removal == KILN_GATE_REMOVAL_KEEP) { r.outcome = "kept"; removed_row(W, r.mod, ref, "kept", {}); return; }
        if (!rb.read || !rb.write) { r.outcome = "dropped"; removed_row(W, r.mod, ref, "dropped", {}); return; }
        std::string cur(r.n, '\0');
        if (rb.read(rb.user, r.address, cur.data(), r.n) != KILN_OK) { r.outcome = "dropped"; removed_row(W, r.mod, ref, "dropped", {}); return; }
        if (cur != r.after) { r.outcome = "drifted"; removed_row(W, r.mod, ref, "drifted", "unknown"); return; }
        r.outcome = rb.write(rb.user, r.address, r.before.data(), r.n) == KILN_OK ? "reverted" : "drifted";
        removed_row(W, r.mod, ref, r.outcome, {});
    }

    void removed_row(World& W, const std::string& mod, const std::string& ref, const std::string& outcome, const std::string& who,
                     uint64_t ticket = 0) {
        std::lock_guard l(W.tmx);
        W.removed.push_back(Removed{mod, ref, outcome, who, W.step.load(), ticket});
        if (W.removed.size() > 1024) W.removed.pop_front();
        W.serial.fetch_add(1, std::memory_order_relaxed);
    }

    // ---- persistence entry points (G1b), as control entries of the cell ----
    void remove_absent_cell(World& W, Cell& c, const Bind& b, Entry& e, const std::string& ref) {
        const Record& r = *e.rec;
        if (r.removal == KILN_GATE_REMOVAL_KEEP) { removed_row(W, r.mod, ref, "kept", {}); return; }
        if (b.flags & KILN_GATE_F_LIST) {
            // a list: compare-before-write by value (the binder's text against the saved one, as JSON), then the list before
            // the mod's first op back through the binder (it kept no layer of the mod over the restart)
            std::string cur;
            if (alive(b, c.gkey) != 1 || !bread_json(b, c.gkey, &cur)) { removed_row(W, r.mod, ref, "dropped", {}); return; }
            if (r.last_json.empty() || !same_json(cur, r.last_json)) { removed_row(W, r.mod, ref, "drifted", "unknown"); return; }
            if (r.base_json.empty()) { removed_row(W, r.mod, ref, "kept: the list before it is not known", {}); return; }
            if (same_json(cur, r.base_json)) { removed_row(W, r.mod, ref, "reverted", {}); return; }
            KilnGateBindWrite bw{};
            bw.bind = KILN_GATE_BIND_REVERT;
            bw.flags = KILN_GATE_BIND_F_SAVED;
            bw.json = KilnStr{r.base_json.data(), r.base_json.size()};
            bw.source = KilnStr{r.mod.data(), r.mod.size()};
            KilnGateResult res{};
            bwrite(W, b, c.gkey, bw, &res, Value{});
            removed_row(W, r.mod, ref,
                        res.outcome == KILN_GATE_REFUSED ? std::string("kept: ") + (res.reason[0] ? res.reason : "the binder cannot put the list back")
                                                         : "reverted",
                        {});
            return;
        }
        Value cur{};
        if (alive(b, c.gkey) != 1 || bread(b, c.gkey, &cur) != KILN_OK) { removed_row(W, r.mod, ref, "dropped", {}); return; }
        if (!same(cur, r.last)) { removed_row(W, r.mod, ref, "drifted", "unknown"); return; }
        if (!same(cur, r.base)) {
            KilnGateBindWrite bw{};
            bw.bind = KILN_GATE_BIND_REVERT;
            bw.value = r.base, bw.hi = r.base;
            bw.source = KilnStr{r.mod.data(), r.mod.size()};  // G5b: the removed mod, for what the binder keeps per mod
            KilnGateResult res{};
            bwrite(W, b, c.gkey, bw, &res, cur);
            removed_row(W, r.mod, ref, res.outcome == KILN_GATE_REFUSED ? "drifted" : "reverted", {});
            return;
        }
        removed_row(W, r.mod, ref, "reverted", {});
    }

    bool restore_cell(World& W, Cell& c, const Bind& b, Entry& e) {
        const Record& r = *e.rec;
        if (r.hold && hold_for_mod(c, r.mod)) {
            forget_handle(e.handle);
            return false;  // the mod already armed its current-session hold on this key
        }
        journal_touch(W, c, r.base);
        std::lock_guard l(W.tmx);
        if (!r.hold) {
            OwnerSnap o;
            o.id = live_owner_of_locked_free(r.mod);
            o.mod = r.mod, o.label = r.label.empty() ? r.mod : r.label, o.gen = r.generation;
            if (b.flags & KILN_GATE_F_LIST) {  // a list row: its lists before and after, for the next save and a removal
                OwnerRow& row = row_of_locked(W, c, o, kRowList);
                row.flags = r.flags;
                set_json(W, row.before_json, r.base_json);
                set_json(W, row.after_json, r.last_json);
                row.step = r.since, row.removal = r.removal, row.writes = 1, row.source = r.label.empty() ? r.mod : r.label;
                c.since = r.since;
                c.game_count = r.game_count, c.game_last = r.game_last, c.game_step = r.game_step;
                if (!o.id) { row.orphan = true; row.deadline = kInfTurn; ++W.orphans; ++W.waiting; }
                return false;
            }
            OwnerRow& row = row_of_locked(W, c, o, KILN_GATE_ONCE);
            row.flags = r.flags;
            row.before = r.base, row.after = r.last, row.step = r.since, row.removal = r.removal, row.writes = 1;
            c.base = r.base, c.last = r.last, c.has_last = true, c.since = r.since;
            c.game_count = r.game_count, c.game_last = r.game_last, c.game_step = r.game_step;
            if (!o.id) { row.orphan = true; row.deadline = kInfTurn; ++W.orphans; ++W.waiting; }
            return false;
        }
        auto rec = std::make_unique<HoldRec>();
        HoldRec& h = *rec;
        h.handle = e.handle;
        h.owner = live_owner_of_locked_free(r.mod);
        h.mod = r.mod, h.label = r.label.empty() ? r.mod : r.label, h.gen = r.generation;
        h.rank = rank_of_mod(r.mod);
        h.seq = e.seq, h.field = c.key.field, h.key = c.gkey, h.kind = r.hold_kind, h.lo = r.lo;
        h.hi = r.hold_kind == KILN_GATE_PIN ? r.lo : r.hi;
        h.cadence = r.cadence ? r.cadence : b.cadence, h.removal = r.removal, h.flags = r.flags, h.armed = true;
        h.before = r.base, h.has_before = true, h.armed_step = W.step;
        if (!c.has_left && r.last.type != KILN_CV_NONE && r.base.type != KILN_CV_NONE) {
            // The first composition uses this base only if the field still equals the saved result.
            // Otherwise the live value becomes the new base, just as after an in-session game change.
            c.left = r.last, c.has_left = true;
            c.unheld = r.base, c.has_unheld = true, c.held_made = !same(r.base, r.last);
        }
        if (!h.owner) { h.orphan = true; h.deadline = kInfTurn; ++W.orphans; ++W.waiting; }
        c.holds.push_back(&h);
        W.holds.emplace(h.handle, std::move(rec));
        c.base = r.base, c.since = r.since;
        c.game_count = r.game_count, c.game_last = r.game_last, c.game_step = r.game_step;
        if (h.cadence == KILN_GATE_CADENCE_STEP && b.hold_point == KILN_GATE_POINT_PRE && !c.in_rr) {
            c.in_rr = true;
            W.rr.push_back(c.key);
        }
        if (h.cadence == KILN_GATE_CADENCE_STEP && b.hold_point == KILN_GATE_POINT_AFTER_PROGRAMS)
            W.after_programs[b.kind_index].insert(c.key);
        c.recompose = true;
        return true;
    }
    // A restored ONCE row of a KILN_GATE_F_RESTORE field (a value its binder keeps: nothing the game saved holds it): its
    // last value goes back to the binder, as BIND_ONCE with KILN_GATE_BIND_F_SAVED (a list: the whole list), under the
    // holds the cell has. Outside the Gate's locks (a binder call); the cell's composed state follows the write.
    void restore_value(World& W, Cell& c, const Bind& b, const Entry& e, const std::string& ref) {
        const Record& r = *e.rec;
        if (r.hold || !(b.flags & KILN_GATE_F_RESTORE)) return;
        const bool list = (b.flags & KILN_GATE_F_LIST) != 0;
        if (list ? r.last_json.empty() : r.last.type == KILN_CV_NONE) return;
        auto refused = [&](const std::string& why) {
            log(KILN_LOG_WARN, "gate: " + ref + ": " + r.mod + "'s saved value was not written back at the load (" + why + ")");
        };
        // a value its binder keeps needs no game memory: an away key (a character not in game) takes it too
        if (alive(b, c.gkey) == KILN_GATE_KEY_GONE) return refused("gate:stale_key: it names nothing now");
        KilnGateBindWrite bw{};
        bw.bind = KILN_GATE_BIND_ONCE;
        bw.owner = live_owner_of(r.mod);  // 0 while the mod's instance has not appeared (source names it)
        bw.generation = r.generation;
        bw.flags = KILN_GATE_BIND_F_SAVED;
        const std::string& source = r.label.empty() ? r.mod : r.label;
        bw.source = KilnStr{source.data(), source.size()};
        Value cur{}, target{};
        if (list) {
            bw.json = KilnStr{r.last_json.data(), r.last_json.size()};
        } else {
            bread(b, c.gkey, &cur);
            {
                std::lock_guard l(W.tmx);
                target = apply_holds(c, r.last, nullptr);
            }
            bw.value = target, bw.hi = target;
        }
        KilnGateResult res{};
        bwrite(W, b, c.gkey, bw, &res, cur);
        if (res.outcome == KILN_GATE_REFUSED) return refused(res.reason[0] ? res.reason : "the binder refused");
        if (list) return;
        const Value k = kept(res, target);
        std::lock_guard l(W.tmx);
        c.last = k, c.left = k, c.has_last = c.has_left = true;
        c.unheld = r.last, c.has_unheld = true, c.held_made = !same(target, r.last);
        c.published = k, c.has_published = true;
        publish(W, c, k);
    }
    KilnOwner live_owner_of_locked_free(const std::string& mod) {
        // jmu is held by the caller; live_owner_of takes omu only (a leaf after jmu is fine: never the other way round)
        return live_owner_of(mod);
    }
};

// ======================================================================================================= public ==

Gate::Gate(const Env& env, const Config& cfg) : env_(env), cfg_(cfg), impl_(std::make_unique<Impl>(env_, cfg_)) {
    for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) impl_->worlds[k].kind = k;
    impl_->add_builtin_raw();
}
Gate::~Gate() = default;

KilnResult Gate::status(KilnGateStatus* out) {
    if (!out || out->size < sizeof(KilnGateStatus) || out->world_kind >= KILN_WORLD_KINDS) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t wk = out->world_kind;
    Impl::World& W = impl_->worlds[wk];
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->world_kind = wk;
    out->side = env_.side(env_.user);
    std::lock_guard l(W.tmx);
    out->world = W.session;
    out->step = W.step;
    out->queued = W.queued.load(std::memory_order_relaxed);
    out->applied_last_turn = impl_->last_applied[wk];
    out->holds = static_cast<uint32_t>(W.holds.size());
    out->journal_fields = static_cast<uint32_t>(W.journal_cells);
    out->turn_us_last = W.stats.turn_us_last;
    out->turn_us_max = W.stats.turn_us_max;
    out->holds_us_last = W.stats.holds_us_last;
    out->hold_lag_max = W.stats.hold_lag_max;
    out->journal_dropped = W.stats.journal_dropped;
    out->refused = W.stats.refused;
    return KILN_OK;
}

KilnResult Gate::resolve(KilnStr ref, KilnGateField* out, KilnGateKey* key_out) { return impl_->resolve(ref, out, key_out); }

KilnResult Gate::read(KilnOwner owner, uint32_t field, const KilnGateKey* key_in, Value* out) {
    if (!out || !key_in) return KILN_ERR_INVALID_ARGUMENT;
    (void)owner;
    KilnGateKey cell = *key_in;  // an alias reads its target's cell (lane G8)
    const KilnGateKey* key = &cell;
    {
        std::string why;
        if (!impl_->alias_redirect(&field, &cell, &why)) return KILN_ERR_NOT_FOUND;
    }
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok) return KILN_ERR_NOT_FOUND;
    if (b.failed) return KILN_ERR_UNAVAILABLE;
    if (b.flags & KILN_GATE_F_LIST) return KILN_ERR_INVALID_ARGUMENT;
    if (b.raw) return KILN_ERR_INVALID_ARGUMENT;  // raw_read
    const uint32_t wk = b.desc.world_kind;
    if ((b.flags & KILN_GATE_FIELD_READ_REPLICA) && env_.side(env_.user) == KILN_SIDE_CLIENT &&
        !env_.has_world(env_.user, KILN_WORLD_SERVER)) {
        if (!env_.on_world_thread(env_.user, KILN_WORLD_CLIENT)) return KILN_ERR_WRONG_THREAD;
        return impl_->bread(b, *key, out, true);
    }
    if (env_.on_world_thread(env_.user, wk) || (b.desc.flags & KILN_GATE_KIND_READ_ANY_THREAD)) {
        if (impl_->alive(b, *key) != 1) return KILN_ERR_NOT_FOUND;
        return impl_->bread(b, *key, out);
    }
    Impl::World& W = impl_->worlds[wk];
    std::lock_guard l(W.pmu);
    auto it = W.published.find(impl_->cell_of(field, *key));
    if (it == W.published.end()) return KILN_ERR_WRONG_THREAD;
    *out = it->second;
    return KILN_OK;
}

KilnResult Gate::read_json(KilnOwner owner, KilnStr ref, char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap) return KILN_ERR_INVALID_ARGUMENT;
    KilnGateField f{};
    f.size = sizeof f;
    KilnGateKey key{};
    if (const KilnResult rc = impl_->resolve(ref, &f, &key)) return rc;
    {
        std::string why;  // an alias reads its target (lane G8)
        uint32_t id = f.id;
        if (!impl_->alias_redirect(&id, &key, &why)) return KILN_ERR_NOT_FOUND;
        if (id != f.id) {
            f.id = id;
            const Impl::Bind tb = impl_->bind_of(id);
            f.flags = tb.flags;
        }
    }
    const Impl::Bind b = impl_->bind_of(f.id);
    // lists, and enum names and ids (text a KilnContentValue cannot carry) when the binder reads them as JSON (G12: the asset
    // registry's kind, source and override; a definitions kind's enums and refs)
    const bool text = (f.type == KILN_REGISTRY_TYPE_ENUM || f.type == KILN_REGISTRY_TYPE_ID) && b.desc.read_json;
    if ((f.flags & KILN_GATE_F_LIST) || text) {
        if (!b.desc.read_json) return KILN_ERR_UNAVAILABLE;
        const uint32_t wk = std::min<uint32_t>(b.desc.world_kind, 2);
        if (!env_.on_world_thread(env_.user, wk) && !(b.desc.flags & KILN_GATE_KIND_READ_ANY_THREAD)) return KILN_ERR_WRONG_THREAD;
        std::string text(64 * 1024, '\0');
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!impl_->guarded(*b.kind, [&] { rc = b.desc.read_json(b.desc.user, &key, b.local, text.data(), text.size(), &len); }))
            return KILN_ERR_INTERNAL;
        if (rc != KILN_OK) return rc;
        text.resize(std::min(len, text.size() - 1));
        return copy_out(text, buf, cap, out_len);
    }
    Value v{};
    if (const KilnResult rc = read(owner, f.id, &key, &v)) return rc;
    return copy_out(vtext(v), buf, cap, out_len);
}

KilnResult Gate::write(KilnOwner owner, const KilnGateWrite* w, uint64_t* ticket) { return impl_->write(owner, w, ticket, false, {}); }
KilnResult Gate::hold(KilnOwner owner, const KilnGateHold* h, KilnHandle* out, uint64_t* ticket) { return impl_->hold(owner, h, out, ticket); }
KilnResult Gate::release(KilnOwner owner, KilnHandle h, uint32_t removal) { return impl_->release(owner, h, removal); }
KilnResult Gate::set_removal(KilnOwner owner, uint32_t field, const KilnGateKey* key, uint32_t removal) {
    return impl_->set_removal(owner, field, key, removal);
}

KilnResult Gate::result(uint64_t ticket, KilnGateResult* out) {
    if (!out || out->size < sizeof(KilnGateResult) || !ticket) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(impl_->rmu);
    auto it = impl_->results.find(ticket);
    if (it == impl_->results.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second.r;
    out->size = sizeof *out;
    const bool open = out->outcome == KILN_GATE_QUEUED || out->outcome == KILN_GATE_PENDING;
    if (!open && ++it->second.reads >= 2) impl_->results.erase(it);  // kept until read twice
    return KILN_OK;
}

KilnResult Gate::txn_begin(KilnOwner owner, uint64_t* txn) {
    if (!txn) return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    std::lock_guard l(impl_->xmu);
    size_t open = 0;  // bounded: an owner's open transactions (their writes wait in memory until commit or abort)
    for (const auto& [id, t] : impl_->txns) open += t.owner == owner;
    if (open >= impl_->cfg.txns_per_owner) return KILN_ERR_BUFFER_TOO_SMALL;
    const uint64_t id = impl_->next_handle.fetch_add(1, std::memory_order_relaxed);
    impl_->txns[id].owner = owner;
    *txn = id;
    return KILN_OK;
}
KilnResult Gate::txn_commit(KilnOwner owner, uint64_t txn, uint64_t* ticket) {
    if (!ticket || !txn) return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    *ticket = 0;
    Impl::Txn t;
    {
        std::lock_guard l(impl_->xmu);
        auto it = impl_->txns.find(txn);
        if (it == impl_->txns.end() || it->second.owner != owner) return KILN_ERR_NOT_FOUND;
        Impl::Txn& open = it->second;
        if (open.refusal.empty()) {
            const uint32_t wk = open.writes.empty() ? static_cast<uint32_t>(KILN_WORLD_SERVER) : impl_->world_index(open.writes.front().field);
            Impl::Entry e;
            e.op = Impl::Op::Txn;
            e.owner = owner;
            e.batch = std::make_shared<std::vector<Impl::Entry>>(std::move(open.writes));
            const KilnResult rc = impl_->push(impl_->worlds[wk], std::move(e), true, ticket);
            if (rc != KILN_OK) {
                open.writes = std::move(*e.batch);
                return rc;
            }
            impl_->txns.erase(it);
            return KILN_OK;
        }
        t = std::move(open);
        impl_->txns.erase(it);
    }
    // The refused member already has its final ticket. No turn or remote channel is needed.
    for (const Impl::Entry& e : t.writes)
        impl_->refuse_now(impl_->world_index(e.field), e.ticket, owner, t.refusal, 0);
    *ticket = impl_->new_ticket(owner, 0, t.refusal_world, KILN_GATE_RESULT_TXN);
    impl_->refuse_now(t.refusal_world, *ticket, owner, t.refusal, 0);
    return KILN_OK;
}
KilnResult Gate::txn_abort(KilnOwner owner, uint64_t txn) {
    if (!owner || !txn) return KILN_ERR_INVALID_ARGUMENT;
    Impl::Txn t;
    {
        std::lock_guard l(impl_->xmu);
        auto it = impl_->txns.find(txn);
        if (it == impl_->txns.end() || it->second.owner != owner) return KILN_ERR_NOT_FOUND;
        t = std::move(it->second);
        impl_->txns.erase(it);
    }
    impl_->drop_transaction_writes(t, "gate:txn: aborted");
    return KILN_OK;
}

// ---- frame leases ----
namespace {
constexpr uint64_t kLeaseMagic = 0x4b47460000000000ull;  // "KGF"
}
// A lease counts its reads itself (reads_left, a decrement: DESIGN 9.2's "a counter in the lease"); the owner's step total
// is settled at frame_close, or on the slow path when the lease's share runs out. reserved[0]: the owner (low 40 bits)
// and the share the lease started with (high 24 bits); reserved[1]: a magic and the step it is valid in.
KilnResult Gate::frame_open(KilnOwner owner, uint32_t world_kind, KilnGateFrame* out) {
    if (!out || out->size < sizeof(KilnGateFrame) || world_kind >= KILN_WORLD_KINDS || !owner || owner >= (1ull << 40))
        return KILN_ERR_INVALID_ARGUMENT;
    if (!env_.on_world_thread(env_.user, world_kind)) return KILN_ERR_WRONG_THREAD;
    Impl::World& W = impl_->worlds[world_kind];
    std::lock_guard l(impl_->omu);
    Impl::OwnerRec* o = impl_->owner_locked(owner);
    if (!o || o->revoked) return KILN_ERR_REVOKED;
    impl_->frame_at(*o, world_kind, W.step);
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->world_kind = world_kind;
    out->step = W.step;
    const uint64_t used = o->frame_reads[world_kind];
    const uint32_t share = used >= impl_->cfg.frame_reads ? 0 : static_cast<uint32_t>(std::min<uint64_t>(impl_->cfg.frame_reads - used, 0xffffff));
    out->reads_left = share;
    out->reserved[0] = owner | (static_cast<uint64_t>(share) << 40);
    out->reserved[1] = kLeaseMagic | (W.step & 0xffffffffffull);
    return KILN_OK;
}
namespace {
// the reads a lease made since it opened (or since its last settle), settled into its owner's step total
uint64_t lease_used(const KilnGateFrame* f) { return (f->reserved[0] >> 40) - f->reads_left; }
}  // namespace
KilnResult Gate::frame_component(KilnGateFrame* frame, KilnEntity entity, uint32_t component_hash, const void** out,
                                 uint32_t* size) {
    if (!frame || !out || frame->size < sizeof(KilnGateFrame) || frame->world_kind >= KILN_WORLD_KINDS) return KILN_ERR_INVALID_ARGUMENT;
    *out = nullptr;
    if (size) *size = 0;
    const uint32_t wk = frame->world_kind;
    Impl::World& W = impl_->worlds[wk];
    if ((frame->reserved[1] & 0xffffff0000000000ull) != kLeaseMagic || (frame->reserved[1] & 0xffffffffffull) != (W.step & 0xffffffffffull))
        return KILN_ERR_REVOKED;  // closed, or from another step
    if (!env_.on_world_thread(env_.user, wk)) return KILN_ERR_WRONG_THREAD;  // a lease is the world thread's
    const KilnGateFrameBackend* fb = impl_->frame_cached.load(std::memory_order_acquire);
    if (!fb) return KILN_ERR_UNAVAILABLE;
    if (frame->reads_left) {
        const KilnResult rc = fb->component(fb->user, wk, entity, component_hash, out, size);
        if (rc == KILN_OK) --frame->reads_left;
        return rc;
    }

    // The lease's share is spent. Settle the reads it answered, then use the shared count for this lookup.
    const KilnOwner owner = frame->reserved[0] & ((1ull << 40) - 1);
    const uint64_t step = W.step.load();
    const bool strict = impl_->cfg.frame_hard;
    bool refused = false, warn = false;
    {
        std::lock_guard l(impl_->omu);
        Impl::OwnerRec* o = impl_->owner_locked(owner);
        if (!o || o->revoked) return KILN_ERR_REVOKED;
        impl_->frame_at(*o, wk, step);
        impl_->count_reads(*o, wk, o->frame_reads[wk], lease_used(frame));
        frame->reserved[0] = owner;
        refused = strict && o->frame_reads[wk] >= impl_->cfg.frame_reads;
        if (refused) {
            impl_->refuse_reads(*o, wk, 1);
            if (!o->frame_warned[wk]) o->frame_warned[wk] = warn = true;
        } else if (strict) {
            impl_->count_reads(*o, wk, o->frame_reads[wk], 1);
        }
    }

    const KilnResult rc = refused ? KILN_ERR_UNAVAILABLE : fb->component(fb->user, wk, entity, component_hash, out, size);
    const bool settle = strict ? rc != KILN_OK : rc == KILN_OK;
    if (!refused && settle) {
        std::lock_guard l(impl_->omu);
        if (auto it = impl_->owners.find(owner); it != impl_->owners.end()) {
            auto& o = it->second;
            auto& count = impl_->step_count(o, wk, step);
            if (strict) {
                impl_->uncount_read(o, wk, count);
            } else {
                impl_->count_reads(o, wk, count, 1);
                if (count > impl_->cfg.frame_reads && !o.frame_warned[wk]) o.frame_warned[wk] = warn = true;
            }
        }
    }
    if (warn)
        impl_->log(KILN_LOG_WARN, "gate: " + impl_->snap(owner).label + " read more than " +
                                      std::to_string(impl_->cfg.frame_reads) + " components in one step (frame budget" +
                                      (strict ? ", strict: refused" : ", soft: counted") + ")");
    return rc;
}
void Gate::frame_close(KilnGateFrame* frame) {
    if (!frame || frame->size < sizeof(KilnGateFrame) || (frame->reserved[1] & 0xffffff0000000000ull) != kLeaseMagic) return;
    const uint32_t wk = frame->world_kind < KILN_WORLD_KINDS ? frame->world_kind : 0;
    const KilnOwner owner = frame->reserved[0] & ((1ull << 40) - 1);
    const uint64_t used = lease_used(frame);
    if (used) {
        std::lock_guard l(impl_->omu);
        auto it = impl_->owners.find(owner);
        if (it != impl_->owners.end()) {
            // in the lease's own step (its reads were made there: frame_component refuses another step's), also when it is
            // closed in a later one
            const uint64_t now = impl_->worlds[wk].step.load(), low = frame->reserved[1] & 0xffffffffffull;
            uint64_t at = (now & ~0xffffffffffull) | low;
            if (at > now) at -= 1ull << 40;
            impl_->count_reads(it->second, wk, impl_->step_count(it->second, wk, at), used);
        }
    }
    frame->reserved[0] = frame->reserved[1] = 0;
    frame->reads_left = 0;
}

KilnResult Gate::raw_read(KilnOwner owner, KilnStr ref, uintptr_t address, void* out, size_t n) {
    if (!owner || !out || !n || n > (1u << 20) || !readable(ref)) return KILN_ERR_INVALID_ARGUMENT;
    uintptr_t a = address;
    size_t len = n;
    std::string_view r = sv(ref);
    if (!r.empty()) {
        if (r.rfind("raw[", 0) == 0 && r.size() > 5 && r.back() == ']') r = r.substr(4, r.size() - 5);
        KilnGateKey key{};
        std::string why;
        if (impl_->raw_key(r, &key, &why) != KILN_OK) return KILN_ERR_NOT_FOUND;
        a = static_cast<uintptr_t>(key.a);
        len = static_cast<size_t>(key.b);
        if (len > n) return KILN_ERR_BUFFER_TOO_SMALL;
    }
    if (!a) return KILN_ERR_INVALID_ARGUMENT;
    KilnGateRawBackend rb{};
    {
        std::shared_lock l(impl_->kmu);
        if (!impl_->have_raw) return KILN_ERR_UNAVAILABLE;
        rb = impl_->raw;
    }
    const uint32_t cls = rb.classify ? rb.classify(rb.user, a, len) : static_cast<uint32_t>(KILN_GATE_RAW_UNKNOWN);
    if (cls == KILN_GATE_RAW_UNMAPPED || cls == KILN_GATE_RAW_UNKNOWN) return KILN_ERR_UNAVAILABLE;  // gate:raw_unsafe
    // counted against the owner's frame budget (world: the caller's world thread, else the server's)
    uint32_t wk = KILN_WORLD_SERVER;
    for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k)
        if (env_.on_world_thread(env_.user, k)) { wk = k; break; }
    // The frame-read count, by the accounting model at the top of this file. Soft (the default): a read counts once it
    // answered, in the step it began in, through its thread's slot (fix-step-perf: one owner lock per kReadBatch reads, at
    // another owner, world or step, and after a revoke; an old mod's mid hooks read game data on the job threads some 13,000
    // times a second, and one lock per read made those threads queue on it). The slot's reads are counted at the thread's
    // next locked read, at the world's next step or before a report, whichever comes first, also when the thread has ended
    // (Codex R3-05, R4-05). Strict: the lock per read, a free slot first (Codex R3-02), counted before the copy and given back
    // in its own step if the copy refuses the read. Only a read that answers counts (Codex R2-01).
    static constexpr uint32_t kReadBatch = 32;
    Impl::World& W = impl_->worlds[wk];
    const bool soft = !impl_->cfg.frame_hard;
    ReadSlot* s = t_read_slot;
    if (soft && s) {
        s->busy.store(1);  // seq_cst, before the step is read: a sweep that finds the step moved on sees this read in flight
        if (s->gate == impl_->id && s->owner == owner && s->world == wk && s->step == W.step.load() && s->batch + 1 < kReadBatch &&
            s->revokes == impl_->revokes.load(std::memory_order_acquire)) {
            ++s->batch;
            const KilnResult rc = rb.read(rb.user, a, out, len);
            if (rc == KILN_OK) s->reads.fetch_add(1, std::memory_order_relaxed);
            s->busy.store(0, std::memory_order_release);  // after the count: a sweep that sees it idle sees its count
            return rc;
        }
    }
    if (!s && !(s = read_slot())) return KILN_ERR_UNAVAILABLE;  // no memory for this thread's slot: refused, nothing read
    s->busy.store(1);
    struct Idle {
        ReadSlot* s;
        ~Idle() { s->busy.store(0, std::memory_order_release); }
    } idle{s};
    const uint64_t budget = impl_->cfg.frame_reads;
    bool charged = false;  // strict: counted in `step` before the copy (given back there if the copy refuses the read)
    uint64_t step = 0;
    {
        std::lock_guard l(impl_->omu);
        impl_->settle_slot(*s);  // this thread's batch so far, in its own step
        Impl::OwnerRec* o = impl_->owner_locked(owner);
        if (!o || o->revoked) return KILN_ERR_REVOKED;
        step = W.step.load();  // seq_cst, after busy
        impl_->frame_at(*o, wk, step);
        if (!soft) {
            // a free slot first (Codex R3-02): a refused try takes none, it is counted past the budget only
            if (o->frame_reads[wk] >= budget) {
                impl_->refuse_reads(*o, wk, 1);
                return KILN_ERR_UNAVAILABLE;
            }
            impl_->count_reads(*o, wk, o->frame_reads[wk], 1);
            charged = true;
        }
        // the slot's key: this read's step (a sweep keeps that step's count while the read is in flight) and, soft, the batch
        std::lock_guard k(s->m);
        if (s->gate != impl_->id) s->reads.store(0, std::memory_order_relaxed);  // another Gate's batch: dropped (it may be gone)
        s->gate = impl_->id, s->owner = owner, s->world = wk, s->step = step;
        s->revokes = impl_->revokes.load(std::memory_order_acquire);
        s->batch = soft ? 1 : kReadBatch;  // strict: never a batch
    }
    const KilnResult rc = rb.read(rb.user, a, out, len);
    if (rc == KILN_OK) {
        if (soft) s->reads.fetch_add(1, std::memory_order_relaxed);
    } else if (charged) {
        // the copy refused it: its count given back in its own step (kept while this read is in flight, however long)
        std::lock_guard l(impl_->omu);
        auto it = impl_->owners.find(owner);
        if (it != impl_->owners.end()) impl_->uncount_read(it->second, wk, impl_->step_count(it->second, wk, step));
    }
    return rc;
}

// Reads a Kiln service made for an owner outside a lease (kiln.queries): the same per-owner step count as a lease's reads
KilnResult Gate::frame_charge(KilnOwner owner, uint32_t world_kind, uint32_t reads) {
    if (!owner || world_kind >= KILN_WORLD_KINDS) return KILN_ERR_INVALID_ARGUMENT;
    if (!reads) return KILN_OK;
    bool over = false, warn = false;
    {
        std::lock_guard l(impl_->omu);
        Impl::OwnerRec* o = impl_->owner_locked(owner);
        if (!o || o->revoked) return KILN_ERR_REVOKED;
        Impl::World& W = impl_->worlds[world_kind];
        impl_->frame_at(*o, world_kind, W.step);
        // strict: room first (Codex R4-01). A refused charge takes no slot, it is counted past the budget only: a ray it
        // refused took one and kept it, so a raw read's refund in the same step left the count with none answered
        const bool refused = impl_->cfg.frame_hard && o->frame_reads[world_kind] + reads > impl_->cfg.frame_reads;
        if (refused)
            impl_->refuse_reads(*o, world_kind, reads);
        else
            impl_->count_reads(*o, world_kind, o->frame_reads[world_kind], reads);
        over = refused || o->frame_reads[world_kind] > impl_->cfg.frame_reads;
        if (over && !o->frame_warned[world_kind]) o->frame_warned[world_kind] = warn = true;
    }
    if (warn)
        impl_->log(KILN_LOG_WARN, "gate: " + impl_->snap(owner).label + " read more than " + std::to_string(impl_->cfg.frame_reads) +
                                      " components in one step (frame budget" + (impl_->cfg.frame_hard ? ", strict: refused" : ", soft: counted") +
                                      "; queries included)");
    return over && impl_->cfg.frame_hard ? KILN_ERR_UNAVAILABLE : KILN_OK;
}

KilnResult Gate::event_write(KilnOwner owner, const void* event_context, uint32_t field, const Value* value) {
    if (!owner || !event_context || !value) return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok) return KILN_ERR_NOT_FOUND;
    if (b.space != KILN_GATE_SPACE_EVENT || b.failed || !b.desc.write) return KILN_ERR_UNAVAILABLE;
    if (b.flags & KILN_GATE_F_READ_ONLY) return KILN_ERR_UNAVAILABLE;
    const Impl::OwnerSnap o = impl_->snap(owner);
    KilnGateBindWrite bw{};
    bw.size = sizeof bw;
    bw.bind = KILN_GATE_BIND_EVENT;
    bw.field = b.local;
    bw.value = *value;
    bw.hi = *value;
    bw.owner = owner;
    bw.generation = o.gen;
    bw.event_context = event_context;
    KilnGateResult r{};
    r.size = sizeof r;
    r.outcome = KILN_GATE_APPLIED;
    KilnResult rc = KILN_ERR_INTERNAL;
    const KilnGateKey key{sizeof(KilnGateKey), KILN_GATE_KEY_EVENT, 0, 0};
    if (!impl_->guarded(*b.kind, [&] { rc = b.desc.write(b.desc.user, &key, &bw, &r); })) return KILN_ERR_INTERNAL;
    if (rc != KILN_OK) return rc;  // e.g. WRONG_THREAD: not inside the event's dispatch
    if (r.outcome == KILN_GATE_REFUSED) return KILN_ERR_UNAVAILABLE;
    // one counter per (event field, mod): writes, and who overrode whom inside one dispatch (D4)
    std::lock_guard l(impl_->emu);
    auto& agg = impl_->events[{field, o.label}];
    ++agg.writes;
    agg.last_step = impl_->worlds[KILN_WORLD_SERVER].step;
    // one cast is one context inside one dispatch: a service that reuses its buffer for the next dispatch (a batch, a
    // record on its stack) names the dispatch by its serial (r.ticket), so a later cast at the same address is not an override
    auto& last = impl_->event_last[field];
    if (last.context == event_context && last.dispatch == r.ticket && !last.mod.empty() && last.mod != o.label) {
        auto& prev = impl_->events[{field, last.mod}];
        ++prev.overridden;
        prev.overridden_by = o.label;
    }
    last = Impl::EventLast{event_context, r.ticket, o.label};
    return KILN_OK;
}

KilnResult Gate::journal_json(KilnStr ref, char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap) return KILN_ERR_INVALID_ARGUMENT;
    KilnGateField f{};
    f.size = sizeof f;
    KilnGateKey key{};
    if (const KilnResult rc = impl_->resolve(ref, &f, &key)) return rc;
    {
        std::string why;  // an alias's journal is its target cell's (lane G8)
        if (!impl_->alias_redirect(&f.id, &key, &why)) return KILN_ERR_NOT_FOUND;
    }
    const Impl::Bind b = impl_->bind_of(f.id);
    std::string j;
    if (b.desc.flags & KILN_GATE_KIND_LAYERED) {
        if (!b.desc.journal_json) return KILN_ERR_UNAVAILABLE;
        std::string text(256 * 1024, '\0');
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!impl_->guarded(*b.kind, [&] { rc = b.desc.journal_json(b.desc.user, &key, b.local, text.data(), text.size(), &len); }))
            return KILN_ERR_INTERNAL;
        if (rc != KILN_OK) return rc;
        text.resize(std::min(len, text.size() - 1));
        return copy_out(text, buf, cap, out_len);
    }
    const std::string rtext = impl_->ref_text(f.id, key);
    if (b.raw) {
        Impl::World& W = impl_->worlds[impl_->raw_world()];
        std::lock_guard l(W.tmx);
        j = "{\"ref\":" + jesc(rtext) + ",\"raw\":[";
        bool first = true;
        for (const auto& r : W.raw) {
            if (r.address != key.a) continue;
            if (!first) j += ',';
            first = false;
            j += "{\"who\":" + jesc(r.label) + ",\"generation\":" + std::to_string(r.gen) + ",\"kind\":\"" +
                 (r.kind == KILN_GATE_RAW_PATCH ? "patch" : "write") + "\",\"before\":\"" + Impl::hex_of(r.before) +
                 "\",\"after\":\"" + Impl::hex_of(r.after) + "\",\"outcome\":" + jesc(r.outcome) + "}";
        }
        j += "]}";
        return copy_out(j, buf, cap, out_len);
    }
    Impl::World& W = impl_->worlds[std::min<uint32_t>(b.desc.world_kind, 2)];
    std::lock_guard l(W.tmx);
    auto it = W.cells.find(impl_->cell_of(f.id, key));
    j = "{\"ref\":" + jesc(rtext);
    if (it == W.cells.end() || (!it->second.journal && it->second.holds.empty() && it->second.view.empty())) {
        j += ",\"journal\":null}";
        return copy_out(j, buf, cap, out_len);
    }
    const Impl::Cell& c = it->second;
    j += ",\"base\":" + vtext(c.base) + ",\"last\":" + (c.has_last ? vtext(c.last) : std::string("null")) +
         ",\"since\":" + std::to_string(c.since) + ",\"compacted\":" + (c.compacted ? "true" : "false") + ",\"writers\":[";
    bool first = true;
    for (const auto& r : c.rows) {
        if (!first) j += ',';
        first = false;
        const char* kind = r.kind == KILN_GATE_ONCE ? "once" : r.kind == KILN_GATE_ACTION ? "action" : r.kind == kRowHold ? "hold" : r.kind == kRowHoldClosed ? "hold (released)" : r.kind == kRowList ? "list" : "once (closed)";
        j += "{\"who\":" + jesc(r.label) + ",\"generation\":" + std::to_string(r.gen) + ",\"kind\":\"" + kind +
             "\",\"op\":\"" + (r.op == KILN_GATE_OP_ADD ? "add" : r.op == KILN_GATE_OP_MUL ? "mul" : "set") +
             "\",\"value\":" + vtext(r.value) + ",\"before\":" + vtext(r.before) + ",\"after\":" + vtext(r.after) +
             ",\"step\":" + std::to_string(r.step) + ",\"writes\":" + std::to_string(r.writes) + ",\"removal\":\"" +
             (r.removal == KILN_GATE_REMOVAL_KEEP ? "keep" : "revert") + "\"" + (r.orphan ? ",\"orphan\":true" : "") +
             (r.source.empty() ? "" : ",\"source\":" + jesc(r.source)) + "}";
    }
    j += "],\"holds\":[";
    first = true;
    for (const Impl::HoldRec* h : c.holds) {
        if (!first) j += ',';
        first = false;
        j += "{\"who\":" + jesc(h->label) + ",\"generation\":" + std::to_string(h->gen) + ",\"hold\":\"" + hold_name(h->kind) +
             "\",\"lo\":" + vtext(h->lo) + ",\"hi\":" + vtext(h->hi) + ",\"cadence\":\"" +
             (h->cadence == KILN_GATE_CADENCE_INLINE ? "inline" : h->cadence == KILN_GATE_CADENCE_CHANGE ? "change" : "step") +
             "\",\"removal\":\"" + (h->removal == KILN_GATE_REMOVAL_KEEP ? "keep" : "revert") + "\"" +
             (h->orphan ? ",\"orphan\":true" : "") + (h->parked ? ",\"parked\":true" : "") + "}";
    }
    for (const HoldView& v : c.view) {
        if (!first) j += ',';
        first = false;
        j += "{\"who\":" + jesc(v.label) + ",\"generation\":" + std::to_string(v.generation) + ",\"hold\":\"" +
             hold_name(v.hold_kind) + "\",\"lo\":" + vtext(v.lo) + ",\"hi\":" + vtext(v.hi) + ",\"view\":\"server\"}";
    }
    j += "],\"game\":{\"count\":" + std::to_string(c.game_count) + ",\"last\":" + vtext(c.game_last) +
         ",\"step\":" + std::to_string(c.game_step) + "},\"events\":[";
    first = true;
    for (size_t i = 0; i < c.ring_n; ++i) {
        const auto& e = c.ring[(c.ring_pos + c.ring.size() - c.ring_n + i) % c.ring.size()];
        if (!first) j += ',';
        first = false;
        j += "{\"step\":" + std::to_string(e.step) + ",\"who\":" + jesc(e.who) + ",\"before\":" + vtext(e.before) +
             ",\"after\":" + vtext(e.after) + "}";
    }
    j += "],\"holdLag\":" + std::to_string(c.lag(W.step));
    if (Impl::owns_effects(b) && b.desc.journal_json) {
        std::string text(256 * 1024, '\0');
        size_t len = 0;
        KilnResult rc = KILN_ERR_INTERNAL;
        if (!impl_->guarded(*b.kind, [&] {
                rc = b.desc.journal_json(b.desc.user, &key, b.local, text.data(), text.size(), &len);
            })) return KILN_ERR_INTERNAL;
        if (rc != KILN_OK) return rc;
        if (len >= text.size()) return KILN_ERR_BUFFER_TOO_SMALL;
        text.resize(len);
        j += ",\"effects\":" + text;
    }
    j += "}";
    return copy_out(j, buf, cap, out_len);
}

KilnResult Gate::report_json(char* buf, size_t cap, size_t* out_len) {
    if (!buf && cap) return KILN_ERR_INVALID_ARGUMENT;
    {
        // the frame counts the report gives include every thread's raw_read batch so far (Codex R4-05)
        std::lock_guard l(impl_->omu);
        impl_->settle_reads((1u << KILN_WORLD_KINDS) - 1);
    }
    static const char* const wn[] = {"server", "prediction", "client"};
    std::string j = "{\"format\":1,\"gate\":{";
    for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
        Impl::World& W = impl_->worlds[k];
        std::lock_guard l(W.tmx);
        if (k) j += ',';
        j += std::string("\"") + wn[k] + "\":{\"step\":" + std::to_string(W.step) + ",\"turns\":" + std::to_string(W.stats.turns) +
             ",\"queued\":" + std::to_string(W.queued.load()) + ",\"holds\":" + std::to_string(W.holds.size()) +
             ",\"journal\":" + std::to_string(W.journal_cells) + ",\"journalDropped\":" + std::to_string(W.stats.journal_dropped) +
             ",\"applied\":" + std::to_string(W.stats.applied) + ",\"clamped\":" + std::to_string(W.stats.clamped) +
             ",\"refused\":" + std::to_string(W.stats.refused) + ",\"dropped\":" + std::to_string(W.stats.dropped) +
             ",\"turnUsLast\":" + std::to_string(W.stats.turn_us_last) + ",\"turnUsMax\":" + std::to_string(W.stats.turn_us_max) +
             ",\"holdsUsLast\":" + std::to_string(W.stats.holds_us_last) + ",\"holdLag\":" + std::to_string(W.stats.hold_lag_max) +
             ",\"holdChecks\":" + std::to_string(W.stats.hold_checks) + ",\"gameChanges\":" + std::to_string(W.stats.game_changes) +
             ",\"frameReads\":" + std::to_string(W.frame_reads.load()) + ",\"frameOver\":" + std::to_string(W.frame_over.load()) + "}";
    }
    j += std::string("},\"holdsEnabled\":") + (impl_->cfg.holds ? "true" : "false");
    // owners
    j += ",\"owners\":[";
    {
        std::lock_guard l(impl_->omu);
        bool first = true;
        std::vector<const Impl::OwnerRec*> os;
        for (auto& [id, o] : impl_->owners) os.push_back(&o);
        std::sort(os.begin(), os.end(), [](auto* a, auto* b) { return a->id < b->id; });
        for (const Impl::OwnerRec* o : os) {
            if (!first) j += ',';
            first = false;
            j += "{\"who\":" + jesc(o->label) + ",\"mod\":" + jesc(o->mod) + ",\"kind\":\"" + owner_kind_name(o->kind) +
                 "\",\"generation\":" + std::to_string(impl_->gen_locked(*o)) + (o->revoked ? ",\"revoked\":true" : "") +
                 (o->frame_over ? ",\"frameOver\":" + std::to_string(o->frame_over) : std::string()) + "}";
        }
    }
    // instance rows aggregated per (registry, field), with writers
    j += "],\"instance\":[";
    {
        struct Agg {
            std::map<std::string, std::tuple<std::string, uint32_t, uint64_t, std::string>> writers;  // label -> kind, gen, keys, removal
            std::map<std::string, std::string> cadence;  // label -> a hold's cadence (G14: Conflicts shows it)
            uint64_t keys = 0, game = 0, lag = 0;
            std::vector<std::string> sample;
        };
        std::map<std::pair<std::string, std::string>, Agg> agg;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            for (auto& [ck, c] : W.cells) {
                if (!c.journal && c.holds.empty()) continue;
                const Impl::Bind b = impl_->bind_of(ck.field);
                if (!b.ok) continue;
                Agg& a = agg[{b.reg(), b.nm()}];
                ++a.keys;
                a.game += c.game_count;
                a.lag = std::max(a.lag, c.lag(W.step));
                if (a.sample.size() < 8) a.sample.push_back(impl_->key_text_bind(b, c.gkey));
                for (const auto& r : c.rows) {
                    auto& w = a.writers[r.label];
                    std::get<0>(w) = r.kind == kRowHold ? "hold" : r.kind == KILN_GATE_ACTION ? "action" : r.kind == kRowList ? "list" : "once";
                    std::get<1>(w) = r.gen;
                    ++std::get<2>(w);
                    std::get<3>(w) = r.removal == KILN_GATE_REMOVAL_KEEP ? "keep" : "revert";
                }
                for (const Impl::HoldRec* h : c.holds) {
                    auto& w = a.writers[h->label];
                    std::get<0>(w) = std::string("hold:") + hold_name(h->kind);
                    a.cadence[h->label] = h->cadence == KILN_GATE_CADENCE_INLINE ? "inline" : h->cadence == KILN_GATE_CADENCE_CHANGE ? "change" : "step";
                    std::get<1>(w) = h->gen;
                    std::get<3>(w) = h->removal == KILN_GATE_REMOVAL_KEEP ? "keep" : "revert";
                }
            }
        }
        bool first = true;
        for (auto& [k, a] : agg) {
            if (!first) j += ',';
            first = false;
            j += "{\"registry\":" + jesc(k.first) + ",\"field\":" + jesc(k.second) + ",\"keys\":" + std::to_string(a.keys) +
                 ",\"gameChanges\":" + std::to_string(a.game) + ",\"holdLag\":" + std::to_string(a.lag) + ",\"sample\":[";
            for (size_t i = 0; i < a.sample.size(); ++i) j += (i ? "," : "") + jesc(a.sample[i]);
            j += "],\"writers\":[";
            bool f2 = true;
            for (auto& [who, w] : a.writers) {
                if (!f2) j += ',';
                f2 = false;
                j += "{\"who\":" + jesc(who) + ",\"kind\":" + jesc(std::get<0>(w)) + ",\"generation\":" +
                     std::to_string(std::get<1>(w)) + ",\"keys\":" + std::to_string(std::get<2>(w)) + ",\"removal\":" +
                     jesc(std::get<3>(w));
                if (const auto cd = a.cadence.find(who); cd != a.cadence.end()) j += ",\"cadence\":\"" + cd->second + "\"";
                j += "}";
            }
            j += "]}";
        }
    }
    // raw rows
    j += "],\"raw\":[";
    {
        bool first = true;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            static const char* const cls[] = {"unknown", "code", "data", "kiln", "module", "unmapped", "rdata"};
            for (const auto& r : W.raw) {
                if (!first) j += ',';
                first = false;
                // the ref as the caller named it (a symbol, a game path), "at" its address then; else the address form
                j += "{\"ref\":" + jesc(Impl::raw_text(r)) +
                     (r.ref.empty() ? std::string() : ",\"at\":" + jesc(Impl::raw_addr_text(r.address, r.n))) + ",\"kind\":\"" +
                     (r.kind == KILN_GATE_RAW_PATCH ? "patch" : "write") + "\",\"who\":" + jesc(r.label) +
                     ",\"generation\":" + std::to_string(r.gen) + ",\"class\":\"" + (r.cls < 7 ? cls[r.cls] : "unknown") + "\"" +
                     (r.covered.empty() ? "" : ",\"covered\":" + jesc(r.covered)) +
                     (r.source.empty() ? "" : ",\"source\":" + jesc(r.source)) +
                     (r.writes > 1 ? ",\"writes\":" + std::to_string(r.writes) : std::string()) +
                     (r.outcome.empty() ? "" : ",\"outcome\":" + jesc(r.outcome)) + "}";
            }
        }
    }
    // events
    j += "],\"events\":[";
    {
        std::lock_guard l(impl_->emu);
        bool first = true;
        for (auto& [k, a] : impl_->events) {
            if (!first) j += ',';
            first = false;
            j += "{\"field\":" + jesc(impl_->ref_text(k.first, KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_EVENT, 0, 0})) +
                 ",\"who\":" + jesc(k.second) + ",\"writes\":" + std::to_string(a.writes) + ",\"overridden\":" +
                 std::to_string(a.overridden) + (a.overridden_by.empty() ? "" : ",\"overriddenBy\":" + jesc(a.overridden_by)) + "}";
        }
    }
    // actions, same-turn lines, removals, refusals, parked
    j += "],\"actions\":[";
    {
        bool first = true;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            for (auto& [key, n] : W.action_counts) {
                const size_t s = key.find('\x1f');
                if (!first) j += ',';
                first = false;
                j += "{\"action\":" + jesc(key.substr(0, s)) + ",\"who\":" + jesc(key.substr(s + 1)) + ",\"count\":" + std::to_string(n) + "}";
            }
        }
    }
    j += "],\"sameTurn\":[";
    {
        bool first = true;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            for (const auto& s : W.same_turn) {
                if (!first) j += ',';
                first = false;
                j += "{\"ref\":" + jesc(s.ref) + ",\"winner\":" + jesc(s.winner) + ",\"loser\":" + jesc(s.loser) +
                     ",\"won\":" + vtext(s.won) + ",\"lost\":" + vtext(s.lost) + ",\"step\":" + std::to_string(s.step) + "}";
            }
        }
    }
    j += "],\"removed\":[";
    {
        bool first = true;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            for (const auto& r : W.removed) {
                if (!first) j += ',';
                first = false;
                std::string outcome = r.outcome;
                if (r.ticket && outcome == "pending") {  // its binder never answered within the results' keep time: uncertain
                    std::lock_guard rl(impl_->rmu);
                    const auto it = impl_->results.find(r.ticket);
                    if (it == impl_->results.end() || it->second.r.outcome == KILN_GATE_UNCERTAIN) outcome = "uncertain";
                }
                j += "{\"mod\":" + jesc(r.mod) + ",\"ref\":" + jesc(r.ref) + ",\"outcome\":" + jesc(outcome) +
                     (r.who.empty() ? "" : ",\"who\":" + jesc(r.who)) + ",\"step\":" + std::to_string(r.step) + "}";
            }
            for (const auto& r : W.parked_records) {
                if (!first) j += ',';
                first = false;
                j += "{\"mod\":" + jesc(r.mod) + ",\"ref\":" + jesc(r.registry + "." + r.field_name) + ",\"outcome\":\"parked\"}";
            }
            for (const auto& u : W.unmatched) {
                if (!first) j += ',';
                first = false;
                j += u;
            }
        }
    }
    j += "],\"refusals\":[";
    {
        bool first = true;
        for (uint32_t k = 0; k < KILN_WORLD_KINDS; ++k) {
            Impl::World& W = impl_->worlds[k];
            std::lock_guard l(W.tmx);
            for (auto& [key, n] : W.refusal_counts) {
                const size_t a = key.find('\x1f'), b = key.find('\x1f', a + 1);
                if (!first) j += ',';
                first = false;
                j += "{\"who\":" + jesc(key.substr(0, a)) + ",\"token\":" + jesc(key.substr(a + 1, b - a - 1)) +
                     ",\"space\":" + jesc(key.substr(b + 1)) + ",\"count\":" + std::to_string(n) + "}";
            }
        }
    }
    j += "],\"loaders\":" + loaders_json();  // G5b
    j += "}";
    return copy_out(j, buf, cap, out_len);
}

// ---- G5b: the loaders (D13, DESIGN 5.2) ----
// The hosted ones are the hosts' bind_foreign packages (their sub-owners, by loader); "ownCode" says what of a package
// kiln.gate does not see: a loader whose packages run their own native code beside the host APIs Kiln implements (EMF DLL
// mods, Greeneye, Shroudtopia, Enshwick, Flame, DllMod, Ember) is "bestEffort" there (code_state, the hook map, drift name
// what they did); a script loader whose every write goes through Kiln's host (SET, ShroudForge, EML) is "host". A separately
// installed loader (note_loader: another loader's DLL in the process, seen after the fact) is a row with "how": "outside".
namespace {
std::mutex g_loaders_mu;
std::vector<std::pair<std::string, std::string>> g_outside;  // loader, detail (at most 64)
bool script_loader(const std::string& l) { return l == "set" || l == "shroudforge" || l == "eml" || l == "sfi"; }
}  // namespace

void Gate::set_away(AwayFn fn) { g_away.store(fn, std::memory_order_release); }
void Gate::set_record_keys(RecordKeyFn fn) { g_record_keys.store(fn, std::memory_order_release); }
KilnResult Gate::rekey(uint32_t world_kind, const KilnGateKey& from, const KilnGateKey& to) {
    if (world_kind >= KILN_WORLD_KINDS || from.kind == KILN_GATE_KEY_NONE || from.kind != to.kind) return KILN_ERR_INVALID_ARGUMENT;
    if (from.a == to.a && from.b == to.b) return KILN_OK;
    Impl::Entry e;
    e.op = Impl::Op::Rekey;
    e.key = KilnGateKey{sizeof(KilnGateKey), from.kind, from.a, from.b};
    e.to = KilnGateKey{sizeof(KilnGateKey), to.kind, to.a, to.b};
    return impl_->push(impl_->worlds[world_kind], std::move(e), false);
}

void Gate::note_loader(std::string_view loader, std::string_view detail) {
    std::lock_guard l(g_loaders_mu);
    for (auto& [n, d] : g_outside)
        if (n == loader) return void(d.assign(detail.substr(0, 512)));
    if (g_outside.size() < 64) g_outside.emplace_back(std::string(loader.substr(0, 64)), std::string(detail.substr(0, 512)));
}

std::string Gate::loaders_json() {
    std::map<std::string, std::vector<std::string>> hosted;  // loader -> "<loader>:<package>" (live sub-owners)
    {
        std::lock_guard l(impl_->omu);
        for (const auto& [k, sub] : impl_->foreign_owners) {
            auto o = impl_->owners.find(sub);
            if (o == impl_->owners.end() || o->second.revoked) continue;
            hosted[std::get<1>(k)].push_back(o->second.mod);
        }
    }
    std::string j = "[";
    bool first = true;
    for (auto& [loader, pkgs] : hosted) {
        std::sort(pkgs.begin(), pkgs.end());
        pkgs.erase(std::unique(pkgs.begin(), pkgs.end()), pkgs.end());
        j += std::string(first ? "" : ",") + "{\"loader\":" + jesc(loader) + ",\"how\":\"hosted\",\"ownCode\":\"" +
             (script_loader(loader) ? "host" : "bestEffort") + "\",\"packages\":[";
        first = false;
        for (size_t i = 0; i < pkgs.size(); ++i) j += (i ? "," : "") + jesc(pkgs[i]);
        j += "]}";
    }
    std::lock_guard l(g_loaders_mu);
    for (const auto& [n, d] : g_outside) {
        j += std::string(first ? "" : ",") + "{\"loader\":" + jesc(n) + ",\"how\":\"outside\",\"bestEffort\":true,\"detail\":" + jesc(d) + "}";
        first = false;
    }
    return j + "]";
}

// gate_host.h hosted_state (G5b): the loaders whose host binds every installed package before a world loads
std::optional<ModState> Gate::hosted_state(std::string_view mod) {
    const std::string m = lower(mod);
    const size_t colon = m.find(':');
    if (colon == std::string::npos || colon == 0) return std::nullopt;
    const std::string loader = m.substr(0, colon);
    if (loader != "emf") return std::nullopt;  // kiln-emf binds each discovered package at on_ready (mods.cpp prepare_mod)
    bool any = false;
    std::lock_guard l(impl_->omu);
    for (const auto& [k, sub] : impl_->foreign_owners) {
        if (std::get<1>(k) != loader) continue;
        auto o = impl_->owners.find(sub);
        if (o == impl_->owners.end() || o->second.revoked) continue;
        if (o->second.mod == m) return ModState::Loaded;
        any = true;
    }
    return any ? std::optional<ModState>(ModState::Absent) : std::nullopt;
}

KilnResult Gate::subscribe(KilnOwner owner, uint32_t mask, KilnGateNoticeFn fn, void* user, KilnHandle* out) {
    if (!fn || !out || !mask) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(impl_->smu);
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    const KilnHandle h = impl_->next_handle.fetch_add(1, std::memory_order_relaxed);
    impl_->subs.push_back(std::make_shared<Impl::Sub>(h, owner, mask, fn, user));
    *out = h;
    return KILN_OK;
}
KilnResult Gate::unsubscribe(KilnHandle h) {
    std::lock_guard l(impl_->smu);
    auto it = std::find_if(impl_->subs.begin(), impl_->subs.end(), [&](const auto& s) { return s->h == h; });
    if (it == impl_->subs.end() || !(*it)->calls.close()) return KILN_ERR_NOT_FOUND;
    // The ABI permits an admitted callback to finish after unsubscribe. Keep it visible to owner
    // retirement until it returns. Another thread may be unsubscribing at the callback's request.
    if ((*it)->calls.retired()) impl_->subs.erase(it);
    return KILN_OK;
}

KilnResult Gate::request(KilnOwner owner, const KilnGateWrite* w, uint64_t* ticket) {
    if (!w || w->size < sizeof(KilnGateWrite) || !ticket || !readable(w->ref)) return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    uint32_t field = 0;
    KilnGateKey key{};
    std::string why;
    if (!impl_->target(w->field, w->ref, &w->key, &field, &key, &why)) {
        *ticket = impl_->new_ticket(owner, 0, KILN_WORLD_CLIENT, KILN_GATE_RESULT_REQUEST);
        impl_->refuse_now(KILN_WORLD_CLIENT, *ticket, owner, why, 0);
        return KILN_OK;
    }
    // where this process owns the field (a server, a hosting client), a request is a plain write
    Impl::Entry probe;
    probe.op = Impl::Op::Write, probe.kind = w->kind, probe.wop = w->op, probe.field = field, probe.key = key, probe.value = w->value;
    probe.json.assign(sv(w->json));
    std::string reason;
    bool req = false;
    uint32_t space = 0;
    impl_->precheck(probe, &reason, &req, &space);
    if (req) return impl_->send_request(owner, *w, field, key, ticket);
    return impl_->write(owner, w, ticket, true, {});
}

KilnResult Gate::declare_generation(KilnOwner owner, uint32_t generation) {
    if (!owner || generation > KILN_GATE_GEN_STACK) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(impl_->omu);
    Impl::OwnerRec* o = impl_->owner_locked(owner);
    if (!o || o->revoked) return KILN_ERR_REVOKED;
    if (o->kind == KILN_GATE_OWNER_HOSTED) return KILN_ERR_INVALID_ARGUMENT;  // hosted packages are generation 0
    o->declared = static_cast<int>(generation);
    return KILN_OK;
}

KilnResult Gate::bind_foreign(KilnOwner host, KilnStr loader, KilnStr package, KilnOwner* out) {
    if (!host || !out || !readable(loader) || !readable(package)) return KILN_ERR_INVALID_ARGUMENT;
    const std::string l = lower(sv(loader));
    std::string p = lower(sv(package));
    if (!loader_token(l) || p.empty() || p.size() > 128) return KILN_ERR_INVALID_ARGUMENT;
    for (const char c : p)
        if (static_cast<unsigned char>(c) < 0x20 || c == ':' || c == '"') return KILN_ERR_INVALID_ARGUMENT;
    {
        std::lock_guard g(impl_->omu);
        Impl::OwnerRec* h = impl_->owner_locked(host);
        if (!h || h->revoked) return KILN_ERR_REVOKED;
        auto it = impl_->foreign_owners.find({host, l, p});
        if (it != impl_->foreign_owners.end()) {
            auto o = impl_->owners.find(it->second);
            if (o != impl_->owners.end() && !o->second.revoked) {
                *out = it->second;
                return KILN_OK;
            }
        }
    }
    const KilnOwner sub = env_.owner_create(env_.user, l + ":" + p);
    if (!sub) return KILN_ERR_INTERNAL;
    std::lock_guard g(impl_->omu);
    Impl::OwnerRec* h = impl_->owner_locked(host);
    if (!h || h->revoked) return KILN_ERR_REVOKED;
    h->subs.push_back(sub);
    Impl::OwnerRec* s = impl_->owner_locked(sub);
    if (s) {
        s->kind = KILN_GATE_OWNER_HOSTED;
        s->mod = l + ":" + p;
        s->label = s->mod;
        s->host = host;
    }
    impl_->foreign_owners[{host, l, p}] = sub;
    *out = sub;
    return KILN_OK;
}

// ---- kiln.internal.gate ----
KilnResult Gate::register_kind(KilnOwner service, const KilnGateKindDesc* d, uint32_t* out_kind, uint32_t* out_first) {
    if (!service || !d || d->size != sizeof(KilnGateKindDesc) || !readable(d->registry) || d->registry.len == 0 ||
        d->registry.len > 128 || (d->field_count && !d->fields) || d->field_count > 4096 || d->space < KILN_GATE_SPACE_DEF ||
        d->space > KILN_GATE_SPACE_DECL || d->space == KILN_GATE_SPACE_RAW || d->world_kind >= KILN_WORLD_KINDS ||
        d->hold_point > KILN_GATE_POINT_INLINE || !d->read)
        return KILN_ERR_INVALID_ARGUMENT;
    std::unique_lock l(impl_->kmu);
    if (const KilnResult rc = impl_->owner_ok(service)) return rc;
    const std::string name(sv(d->registry));
    if (impl_->kind_by_name.count(name) && impl_->kinds[impl_->kind_by_name[name]]->alive) return KILN_ERR_INVALID_ARGUMENT;
    std::unordered_set<std::string> names;
    for (uint32_t i = 0; i < d->field_count; ++i) {
        const KilnGateFieldDesc& f = d->fields[i];
        if (!readable(f.name) || f.name.len == 0 || f.name.len > 128 || !readable(f.reason) || f.type < 1 || f.type > 6 ||
            !names.insert(std::string(sv(f.name))).second || f.mapping > 3 || f.cadence > KILN_GATE_CADENCE_INLINE ||
            ((f.flags & KILN_GATE_FIELD_OWNED_EFFECTS) && !d->owned_effect))
            return KILN_ERR_INVALID_ARGUMENT;
    }
    auto k = std::make_unique<Impl::Kind>();
    k->desc = *d;
    k->desc.fields = nullptr;
    k->registry = name;
    k->desc.registry = KilnStr{nullptr, 0};
    k->service = service;
    k->first = static_cast<uint32_t>(impl_->fields.size()) + 1;
    k->count = d->field_count;
    const uint32_t index = static_cast<uint32_t>(impl_->kinds.size());
    for (uint32_t i = 0; i < d->field_count; ++i) {
        Impl::FieldInfo fi;
        fi.name.assign(sv(d->fields[i].name));
        fi.desc = d->fields[i];
        fi.desc.name = KilnStr{nullptr, 0};
        fi.reason.assign(sv(d->fields[i].reason));
        fi.desc.reason = KilnStr{nullptr, 0};
        fi.kind = index;
        fi.index = i;
        impl_->fields.push_back(std::move(fi));
    }
    impl_->kind_by_name[name] = index;
    if (out_first) *out_first = k->first;
    impl_->kinds.push_back(std::move(k));
    if (out_kind) *out_kind = index + 1;
    return KILN_OK;
}
KilnResult Gate::unregister_kind(KilnOwner service, uint32_t kind) {
    std::unique_lock l(impl_->kmu);
    if (!kind || kind > impl_->kinds.size()) return KILN_ERR_NOT_FOUND;
    Impl::Kind& k = *impl_->kinds[kind - 1];
    if (k.service != service || !k.alive || k.builtin_raw) return KILN_ERR_NOT_FOUND;
    impl_->retire_kind_locked(k);
    l.unlock();
    k.calls.wait();
    return KILN_OK;
}

KilnResult Gate::register_alias(KilnOwner service, uint32_t field, KilnStr target, KilnGateAliasKeyFn map, void* user) {
    if (!service || !field || !map || !readable(target) || target.len == 0 || target.len > 256) return KILN_ERR_INVALID_ARGUMENT;
    const std::string t(sv(target));
    const size_t dot = t.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= t.size() || t.find('[') != std::string::npos) return KILN_ERR_INVALID_ARGUMENT;
    std::unique_lock l(impl_->kmu);
    Impl::Kind* k;
    Impl::FieldInfo* f;
    if (!impl_->field_of(field, &k, &f) || !k->alive || k->builtin_raw) return KILN_ERR_NOT_FOUND;
    if (k->service != service) return KILN_ERR_NOT_FOUND;  // only a field of the caller's own kind
    if (t.substr(0, dot) == k->registry) return KILN_ERR_INVALID_ARGUMENT;  // an alias names another kind
    if ((k->desc.flags & KILN_GATE_KIND_LAYERED) || k->desc.space != KILN_GATE_SPACE_INST) return KILN_ERR_INVALID_ARGUMENT;
    Impl::Alias& a = impl_->aliases[field];
    a.target_registry = t.substr(0, dot);
    a.target_field = t.substr(dot + 1);
    a.map = map;
    a.user = user;
    return KILN_OK;
}

KilnResult Gate::register_claim(KilnOwner service, KilnStr claimed, uint32_t field, KilnGateAliasKeyFn map, void* user) {
    if (!service || !field || !map || !readable(claimed) || claimed.len == 0 || claimed.len > 256) return KILN_ERR_INVALID_ARGUMENT;
    const std::string c(sv(claimed));
    const size_t dot = c.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= c.size() || c.find('[') != std::string::npos) return KILN_ERR_INVALID_ARGUMENT;
    std::unique_lock l(impl_->kmu);
    Impl::Kind* k;
    Impl::FieldInfo* f;
    if (!impl_->field_of(field, &k, &f) || !k->alive || k->builtin_raw || k->service != service) return KILN_ERR_NOT_FOUND;
    if (c.substr(0, dot) == k->registry) return KILN_ERR_INVALID_ARGUMENT;  // a claim names another kind's field
    if ((k->desc.flags & KILN_GATE_KIND_LAYERED) || k->desc.space != KILN_GATE_SPACE_INST) return KILN_ERR_INVALID_ARGUMENT;
    impl_->claims[c] = Impl::Claim{field, service, map, user};
    return KILN_OK;
}

KilnResult Gate::note(KilnOwner owner, uint32_t field, const KilnGateKey* key, const Value* before, const Value* after,
                      uint32_t kind, KilnStr source) {
    if (!owner || !key || !before || !after || !readable(source) || (kind != KILN_GATE_ONCE && kind != KILN_GATE_ACTION && kind != KILN_GATE_RAW_WRITE))
        return KILN_ERR_INVALID_ARGUMENT;
    {
        std::shared_lock l(impl_->kmu);
        Impl::Kind* k;
        Impl::FieldInfo* f;
        if (!impl_->field_of(field, &k, &f)) return KILN_ERR_NOT_FOUND;
    }
    KilnGateKey cell = *key;  // a claimed key's note is the claiming cell's (lane G8); the claimer's own: its binder's write
    KilnOwner claimer = 0;
    if (impl_->claim_redirect(&field, &cell, &claimer) && claimer == owner) return KILN_OK;
    Impl::Entry e;
    e.op = Impl::Op::Note;
    e.owner = owner;
    e.field = field;
    e.key = cell;
    e.key.size = sizeof(KilnGateKey);
    e.kind = kind;
    e.value = *before;
    e.hi = *after;
    e.source.assign(sv(source));
    return impl_->push(impl_->world_for_field(field), std::move(e), false);
}
KilnResult Gate::foreign(uint32_t field, const KilnGateKey* key, const Value* now, KilnStr who) {
    if (!key || !now || !readable(who)) return KILN_ERR_INVALID_ARGUMENT;
    {
        std::shared_lock l(impl_->kmu);
        Impl::Kind* k;
        Impl::FieldInfo* f;
        if (!impl_->field_of(field, &k, &f)) return KILN_ERR_NOT_FOUND;
    }
    KilnGateKey cell = *key;  // a claimed key's change is the claiming cell's (lane G8)
    impl_->claim_redirect(&field, &cell);
    Impl::Entry e;
    e.op = Impl::Op::Foreign;
    e.field = field;
    e.key = cell;
    e.key.size = sizeof(KilnGateKey);
    e.value = *now;
    e.source.assign(sv(who));
    return impl_->push(impl_->world_for_field(field), std::move(e), false);
}
KilnResult Gate::owner_info(KilnOwner owner, KilnGateOwnerInfo* out) {
    if (!out || out->size < sizeof(KilnGateOwnerInfo) || !owner) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(impl_->omu);
    Impl::OwnerRec* o = impl_->owner_locked(owner);
    if (!o) return KILN_ERR_REVOKED;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->generation = impl_->gen_locked(*o);
    out->kind = o->kind;
    out->side = env_.side(env_.user);
    out->host = o->host;
    std::snprintf(out->mod, sizeof out->mod, "%s", o->mod.c_str());
    std::snprintf(out->label, sizeof out->label, "%s", o->label.c_str());
    return o->revoked ? KILN_ERR_REVOKED : KILN_OK;
}
KilnResult Gate::Impl::complete(uint64_t ticket, const KilnGateResult* r) {
    if (!ticket || !r || r->size < sizeof(KilnGateResult) || r->outcome == KILN_GATE_QUEUED || r->outcome == KILN_GATE_PENDING ||
        r->outcome > KILN_GATE_UNCERTAIN)
        return KILN_ERR_INVALID_ARGUMENT;
    std::vector<uint64_t> followers;
    std::shared_ptr<EffectPending> effect;
    uint32_t world = 0;
    Value asked{};
    KilnGateKey key{};
    uint32_t field = 0;
    {
        std::lock_guard l(rmu);
        auto it = results.find(ticket);
        if (it == results.end()) return KILN_ERR_NOT_FOUND;
        world = it->second.world;
        World& w = worlds[world];
        if (w.binding_ticket.load(std::memory_order_acquire) == ticket) {
            if (w.early_completion && w.early_completion->ticket == ticket) return KILN_ERR_NOT_FOUND;
            w.early_completion = *r;
            w.early_completion->ticket = ticket;
            return KILN_OK;
        }
        if (it->second.r.outcome != KILN_GATE_PENDING) return KILN_ERR_NOT_FOUND;
        effect = std::move(it->second.effect);
        KilnGateResult& s = it->second.r;
        asked = s.after;  // the value the binder was asked (pend)
        key = it->second.key, field = s.field;
        auto settle = [&](KilnGateResult& member) {
            member.outcome = r->outcome;
            if (effect) member.before = r->before;
            member.after = r->after;
            std::memcpy(member.reason, r->reason, sizeof member.reason);
            member.reason[sizeof member.reason - 1] = 0;
        };
        settle(s);
        followers = std::move(it->second.followers);
        std::erase_if(followers, [&](uint64_t member) {
            auto other = results.find(member);
            if (other == results.end() || other->second.r.outcome != KILN_GATE_PENDING) return true;
            settle(other->second.r);
            return false;
        });
    }
    Impl::World& W = worlds[world];
    std::lock_guard tl(W.tmx);
    // INT3: the game kept another value than the one asked (CLAMPED with it, or APPLIED with another after): the cell keeps
    // that value as Kiln's, so the next check sees no game change and a hold does not send its value again, and a ONCE's
    // row compares against it at its removal (it was the value asked: drifted)
    if (effect) {
        auto it = W.cells.find(cell_of(field, key));
        if (it != W.cells.end()) effect_receipt(W, it->second, *effect, *r);
    }
    if (!effect && key.size && field && r->after.type != KILN_CV_NONE && asked.type != KILN_CV_NONE && !same(r->after, asked) &&
        (r->outcome == KILN_GATE_CLAMPED || r->outcome == KILN_GATE_APPLIED))
        kept_later(W, field, key, asked, r->after);
    // review-gate-g12: a removal's revert its binder answered PENDING: its row says now what became of it. APPLIED: reverted;
    // DROPPED: the thing is gone; REFUSED with a reason starting gate:drifted: another writer changed it since (drifted, kept);
    // any other REFUSED: the value stays, "kept: <reason>"
    for (auto& row : W.removed)
        if (row.ticket == ticket && row.outcome == "pending") {
            const std::string why = r->reason;
            if (r->outcome == KILN_GATE_APPLIED || r->outcome == KILN_GATE_CLAMPED)
                row.outcome = effect ? effect->terminal : "reverted";
            else if (r->outcome == KILN_GATE_DROPPED) row.outcome = "dropped";
            else if (r->outcome == KILN_GATE_UNCERTAIN) row.outcome = "uncertain";
            else if (why.rfind("gate:drifted", 0) == 0) row.outcome = "drifted", row.who = "unknown";
            else row.outcome = "kept: " + (why.empty() ? std::string("the binder could not put it back") : why);
            W.serial.fetch_add(1, std::memory_order_relaxed);
        }
    notice_later(W, ticket);
    for (const auto member : followers) notice_later(W, member);
    return KILN_OK;
}
KilnResult Gate::complete(uint64_t ticket, const KilnGateResult* r) { return impl_->complete(ticket, r); }
KilnResult Gate::run_holds(uint32_t kind, uint64_t step) { return impl_->run_holds(kind, step); }

KilnResult Gate::set_mod_order(KilnStr json) {
    if (!readable(json)) return KILN_ERR_INVALID_ARGUMENT;
    Rd r{sv(json)};
    std::vector<Impl::ModRow> rows;
    if (!r.eat('[')) return KILN_ERR_INVALID_ARGUMENT;
    if (!r.eat(']')) {
        do {
            if (!r.eat('{')) return KILN_ERR_INVALID_ARGUMENT;
            Impl::ModRow row;
            if (!r.eat('}')) {
                do {
                    std::string k;
                    if (!r.str(&k) || !r.eat(':')) return KILN_ERR_INVALID_ARGUMENT;
                    if (k == "mod") {
                        if (!r.str(&row.mod)) return KILN_ERR_INVALID_ARGUMENT;
                        row.mod = lower(row.mod);
                    } else if (k == "gate") {
                        double g = 0;
                        if (!r.num(&g) || (g != 0 && g != 1)) return KILN_ERR_INVALID_ARGUMENT;
                        row.gen = static_cast<uint32_t>(g);
                    } else if (k == "state") {
                        std::string s;
                        if (!r.str(&s)) return KILN_ERR_INVALID_ARGUMENT;
                        row.failed = s == "failed";
                    } else if (!r.skip()) {
                        return KILN_ERR_INVALID_ARGUMENT;
                    }
                } while (r.eat(','));
                if (!r.eat('}')) return KILN_ERR_INVALID_ARGUMENT;
            }
            if (row.mod.empty()) return KILN_ERR_INVALID_ARGUMENT;
            rows.push_back(std::move(row));
        } while (r.eat(','));
        if (!r.eat(']')) return KILN_ERR_INVALID_ARGUMENT;
    }
    std::lock_guard l(impl_->omu);
    impl_->order = std::move(rows);
    impl_->order_index.clear();
    for (size_t i = 0; i < impl_->order.size(); ++i) impl_->order_index.emplace(impl_->order[i].mod, i);
    return KILN_OK;
}
KilnResult Gate::set_mapping(uint32_t field, uint32_t mapping, KilnStr reason) {
    if (mapping > 3 || !readable(reason)) return KILN_ERR_INVALID_ARGUMENT;
    std::unique_lock l(impl_->kmu);
    if (!field || field > impl_->fields.size()) return KILN_ERR_NOT_FOUND;
    impl_->fields[field - 1].desc.mapping = mapping;
    impl_->fields[field - 1].reason.assign(sv(reason));
    return KILN_OK;
}
KilnResult Gate::register_raw(KilnOwner service, const KilnGateRawBackend* b) {
    if (!service || !b || b->size != sizeof(KilnGateRawBackend) || !b->classify || !b->read || !b->write)
        return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(service)) return rc;
    std::unique_lock l(impl_->kmu);
    impl_->raw = *b;
    impl_->have_raw = true;
    return KILN_OK;
}
KilnResult Gate::register_frame(KilnOwner service, const KilnGateFrameBackend* b) {
    if (!service || !b || b->size != sizeof(KilnGateFrameBackend) || !b->component) return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(service)) return rc;
    std::unique_lock l(impl_->kmu);
    impl_->frame = *b;
    impl_->have_frame = true;
    impl_->frame_store.push_back(*b);
    impl_->frame_cached.store(&impl_->frame_store.back(), std::memory_order_release);
    return KILN_OK;
}
KilnResult Gate::mod_reload(KilnStr mod, uint32_t phase) {
    if (!readable(mod) || mod.len == 0 || (phase != KILN_GATE_RELOAD_BEGIN && phase != KILN_GATE_RELOAD_END))
        return KILN_ERR_INVALID_ARGUMENT;
    const std::string m = lower(sv(mod));
    std::lock_guard l(impl_->omu);
    if (phase == KILN_GATE_RELOAD_BEGIN) {
        impl_->reloading.insert(m);
    } else {
        impl_->reloading.erase(m);
        impl_->mod_seen_turn[m] = impl_->server_turn_no.load();  // one turn from now for the holds not taken again
    }
    return KILN_OK;
}

// ---- the core's hooks ----
void Gate::turn(uint32_t world_kind, uint64_t step) { impl_->turn(world_kind, step); }

void Gate::world_started(uint32_t world_kind, uint64_t session) {
    if (world_kind >= KILN_WORLD_KINDS) return;
    Impl::World& W = impl_->worlds[world_kind];
    W.ending.store(false);
    std::lock_guard tl(W.tmx);
    {
        std::lock_guard xl(impl_->xmu);
        if (W.session && W.session != session && !W.txn_stopped)
            impl_->end_transaction_session(W);
        W.txn_stopped = false;
    }
    W.session = session;
}
void Gate::world_stopping(uint32_t world_kind) {
    if (world_kind >= KILN_WORLD_KINDS) return;
    Impl::World& W = impl_->worlds[world_kind];
    std::lock_guard tl(W.tmx);
    std::vector<Impl::Entry> in;
    {
        std::lock_guard xl(impl_->xmu);
        if (!W.txn_stopped) {
            W.txn_stopped = true;
            impl_->end_transaction_session(W);
        }
        std::lock_guard l(W.qmu);
        in.swap(W.incoming);
        W.incoming_by_owner.clear();
        W.queued.store(0, std::memory_order_relaxed);
    }
    auto drop = [&](Impl::Entry& e) {
        if ((e.op == Impl::Op::Hold || e.op == Impl::Op::Restore) && e.handle) impl_->forget_handle(e.handle);
        if (e.op == Impl::Op::Txn)
            for (Impl::Entry& b : *e.batch) impl_->finish(world_kind, b.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:stale_key: the world stopped");
        impl_->finish(world_kind, e.ticket, KILN_GATE_DROPPED, nullptr, nullptr, "gate:stale_key: the world stopped");
    };
    for (Impl::Entry& e : in) drop(e);
    for (Impl::Group& g : W.groups)
        for (Impl::Entry& e : g.entries) drop(e);
    W.groups.clear();
    W.group_of.clear();
    std::vector<KilnHandle> handles;
    {
        std::lock_guard l(W.tmx);
        for (auto& [h, rec] : W.holds) handles.push_back(h);
        for (auto& [key, c] : W.cells) {
            const auto b = impl_->bind_of(key.field);
            if (b.ok && Impl::owns_effects(b)) impl_->effect_invalidate(W, c, b, KILN_GATE_EFFECT_WORLD_END);
        }
        W.cells.clear();
        W.holds.clear();
        W.rr.clear();
        W.lag_steps.clear();
        W.stats.hold_lag_max = 0;
        W.rr_pos = 0;
        W.raw.clear();
        W.raw_at.clear();
        W.raw_span = 0;
        W.journal_cells = 0;
        W.journal_bytes = 0;
        W.orphans = 0;
        W.waiting = 0;
        W.parked_records.clear();
        W.after_programs.clear();  // this world's only: another world's (a hosting client's) keep theirs
        W.dirty.clear();
    }
    {
        std::lock_guard l(W.pmu);  // the next world's readers never see this one's values (entity ids are reused)
        W.published.clear();
        W.pubs.clear();
    }
    for (KilnHandle h : handles) impl_->forget_handle(h);
    W.serial.fetch_add(1);
}
void Gate::session_ending(uint32_t world_kind) {
    if (world_kind >= KILN_WORLD_KINDS) return;
    if (!impl_->worlds[world_kind].ending.exchange(true))
        impl_->log(KILN_LOG_INFO, "gate: the session ends (the server stops): the mods' unload keeps their live values and holds "
                                  "for the final save; a mod uninstalled before the next start is removed at that load");
}
void Gate::owner_revoked(KilnOwner owner) { impl_->owner_revoked(owner); }

// ---- gate_host.h: the Native tier's already-applied raw writes and patches (G5a) ----
KilnResult Gate::note_raw(KilnOwner owner, const RawNote& n) {
    if (!owner || n.after.empty() || n.after.size() > 4096 || n.before.size() != n.after.size() ||
        (n.kind != KILN_GATE_RAW_WRITE && n.kind != KILN_GATE_RAW_PATCH) || n.removal > KILN_GATE_REMOVAL_KEEP ||
        n.ref.size() > 512 || n.source.size() > 512)
        return KILN_ERR_INVALID_ARGUMENT;
    if (const KilnResult rc = impl_->owner_ok(owner)) return rc;
    Impl::World& W = impl_->worlds[impl_->raw_world()];
    Impl::Entry e;
    e.op = Impl::Op::RawNote;
    e.owner = owner;
    e.kind = n.kind;
    e.field = impl_->raw_field;
    e.key = KilnGateKey{sizeof(KilnGateKey), KILN_GATE_KEY_RAW, n.address, n.after.size()};
    e.rn = std::make_shared<RawNote>(n);
    if (e.rn->removal == KILN_GATE_REMOVAL_DEFAULT) e.rn->removal = KILN_GATE_REMOVAL_REVERT;
    // the world's queue bound checked and reserved at once (fix-step-perf, Codex perf finding 5: a check before push let
    // concurrent notes pass it together)
    return impl_->push(W, std::move(e), false, nullptr, true);
}
KilnResult Gate::raw_closed(KilnHandle patch, std::string_view outcome) {
    if (!patch || outcome.empty() || outcome.size() > 64) return KILN_ERR_INVALID_ARGUMENT;
    Impl::Entry e;
    e.op = Impl::Op::RawClosed;
    e.handle = patch;
    e.field = impl_->raw_field;
    e.source.assign(outcome);
    return impl_->push(impl_->worlds[impl_->raw_world()], std::move(e), false);
}

// ---- gate_host.h ----
void Gate::for_each_record(uint32_t world_kind, bool saved_only, const std::function<void(const Record&)>& fn) {
    if (world_kind >= KILN_WORLD_KINDS) return;
    Impl::World& W = impl_->worlds[world_kind];
    std::vector<Record> out;
    std::vector<const Impl::OwnerRow*> once;
    {
        std::lock_guard l(W.tmx);
        for (auto& [ck, c] : W.cells) {
            if (!c.journal) continue;
            const Impl::Bind b = impl_->bind_of(ck.field);
            if (!b.ok) continue;
            uint32_t save = 0, lock_id = 0;
            {
                std::shared_lock k(impl_->kmu);
                save = impl_->fields[ck.field - 1].desc.save;
                lock_id = impl_->fields[ck.field - 1].desc.lock_id;
            }
            if (saved_only && (save == KILN_GATE_SAVE_SESSION || (b.desc.flags & KILN_GATE_KIND_NO_SAVE) || b.space != KILN_GATE_SPACE_INST)) continue;
            const size_t first_hold = out.size();
            for (const Impl::HoldRec* h : c.holds) {
                if (saved_only && (h->flags & KILN_GATE_SESSION)) continue;
                Record r;
                r.world_kind = world_kind, r.field = ck.field, r.key = c.gkey, r.registry = b.reg(), r.field_name = b.nm();
                r.lock_id = lock_id, r.mod = h->mod, r.label = h->label, r.generation = h->gen, r.hold = true;
                r.hold_kind = h->kind, r.lo = h->lo, r.hi = h->hi, r.cadence = h->cadence, r.removal = h->removal, r.flags = h->flags;
                r.last = c.has_left ? c.left : c.last, r.since = h->armed_step;
                // what the hold's removal puts back: the value beneath the holds while they made the field's value, else
                // the field as it is (nothing of the holds' in it: remove_absent then has nothing to revert)
                r.base = c.has_unheld ? (c.held_made ? c.unheld : r.last) : h->has_before ? h->before : c.base;
                r.game_count = c.game_count, r.game_step = c.game_step, r.game_last = c.game_last;
                out.push_back(std::move(r));
            }
            const bool saved_hold = out.size() != first_hold && c.held_made && c.has_unheld;
            once.clear();
            for (const Impl::OwnerRow& row : c.rows) {
                if (saved_only && (row.flags & KILN_GATE_SESSION)) continue;
                if (row.kind == kRowList) {  // a list row: its lists (a binder without read_json has none: not saved)
                    if (row.after_json.empty()) continue;
                    Record r;
                    r.world_kind = world_kind, r.field = ck.field, r.key = c.gkey, r.registry = b.reg(), r.field_name = b.nm();
                    r.lock_id = lock_id, r.mod = row.mod, r.label = row.label, r.generation = row.gen, r.hold = false;
                    r.flags = row.flags, r.removal = row.removal, r.base_json = row.before_json, r.last_json = row.after_json, r.since = row.step;
                    r.game_count = c.game_count, r.game_step = c.game_step, r.game_last = c.game_last;
                    out.push_back(std::move(r));
                    continue;
                }
                if (row.kind == KILN_GATE_ONCE) once.push_back(&row);
            }
            if (saved_only) {
                std::sort(once.begin(), once.end(), [](const auto* a, const auto* b) { return a->last_order > b->last_order; });
            }
            Value visible = c.has_left ? c.left : c.last;
            Value below_hold = c.unheld;
            const size_t first_once = out.size();
            for (const auto* p : once) {
                const Impl::OwnerRow& row = *p;
                if (saved_only) {
                    // An owner can go before or after the saved holds are released. Follow both values
                    // backward through matching writes. KEEP leaves its value in place on either path.
                    const bool on_visible = same(visible, row.after);
                    const bool on_release = saved_hold && same(below_hold, row.after);
                    if (!on_visible && !on_release) continue;
                    if (row.removal != KILN_GATE_REMOVAL_KEEP) {
                        if (on_visible) visible = row.before;
                        if (on_release) below_hold = row.before;
                    }
                }
                Record r;
                r.world_kind = world_kind, r.field = ck.field, r.key = c.gkey, r.registry = b.reg(), r.field_name = b.nm();
                r.lock_id = lock_id, r.mod = row.mod, r.label = row.label, r.generation = row.gen, r.hold = false;
                r.flags = row.flags, r.removal = row.removal, r.base = row.before, r.last = row.after, r.since = row.step;
                r.game_count = c.game_count, r.game_step = c.game_step, r.game_last = c.game_last;
                out.push_back(std::move(r));
            }
            // Format 1 preserves array order. Replay binder-owned values oldest first, leaving the top write last.
            if (saved_only) std::reverse(out.begin() + first_once, out.end());
        }
        if (saved_only) {
            // Both queue stages belong to this snapshot. The turn moves entries to groups and then into
            // the journal under tmx, so an entry cannot disappear or be counted twice across that handoff.
            auto append_queued = [&](const std::vector<Impl::Entry>& entries) {
                for (const auto& e : entries) {
                    if (!e.rec || (e.rec->flags & KILN_GATE_SESSION)) continue;
                    if (e.op == Impl::Op::Restore && e.rec->hold) {
                        const auto cell = W.cells.find(impl_->cell_of(e.field, e.key));
                        if (cell != W.cells.end() && Impl::hold_for_mod(cell->second, e.rec->mod)) continue;
                    }
                    out.push_back(*e.rec);
                }
            };
            for (const auto& group : W.groups) append_queued(group.entries);
            std::lock_guard q(W.qmu);
            append_queued(W.incoming);
        }
    }
    for (const Record& r : out) fn(r);
}
KilnResult Gate::persist_key(uint32_t field, const KilnGateKey& key, std::string* out) {
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok) return KILN_ERR_NOT_FOUND;
    if (!b.desc.persist_key) return KILN_ERR_UNAVAILABLE;
    char buf[512];
    size_t len = 0;
    KilnResult rc = KILN_ERR_INTERNAL;
    if (!impl_->guarded(*b.kind, [&] { rc = b.desc.persist_key(b.desc.user, &key, buf, sizeof buf, &len); })) return KILN_ERR_INTERNAL;
    if (rc != KILN_OK) return rc;
    out->assign(buf, std::min(len, sizeof buf - 1));
    return KILN_OK;
}
KilnResult Gate::match_key(uint32_t field, std::string_view persisted, KilnGateKey* out) {
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok) return KILN_ERR_NOT_FOUND;
    if (!b.desc.match_key) return KILN_ERR_UNAVAILABLE;
    KilnResult rc = KILN_ERR_INTERNAL;
    if (!impl_->guarded(*b.kind, [&] { rc = b.desc.match_key(b.desc.user, KilnStr{persisted.data(), persisted.size()}, out); }))
        return KILN_ERR_INTERNAL;
    return rc;
}
int32_t Gate::key_alive(uint32_t field, const KilnGateKey& key) {
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok || b.failed) return 0;
    KilnGateKey k = key;
    k.size = sizeof(KilnGateKey);
    return impl_->alive(b, k);  // KILN_GATE_KEY_GONE / ALIVE / AWAY
}
uint32_t Gate::field_by_name(std::string_view registry, std::string_view field) {
    std::shared_lock l(impl_->kmu);
    auto it = impl_->kind_by_name.find(std::string(registry));
    if (it == impl_->kind_by_name.end()) return 0;
    const Impl::Kind& k = *impl_->kinds[it->second];
    for (uint32_t i = 0; i < k.count; ++i)
        if (impl_->fields[k.first - 1 + i].name == field) return k.first + i;
    return 0;
}
uint32_t Gate::field_by_lock_id(std::string_view registry, uint32_t lock_id) {
    if (!lock_id) return 0;
    std::shared_lock l(impl_->kmu);
    auto it = impl_->kind_by_name.find(std::string(registry));
    if (it == impl_->kind_by_name.end()) return 0;
    const Impl::Kind& k = *impl_->kinds[it->second];
    for (uint32_t i = 0; i < k.count; ++i)
        if (impl_->fields[k.first - 1 + i].desc.lock_id == lock_id) return k.first + i;
    return 0;
}
ModState Gate::mod_state(std::string_view mod) {
    std::lock_guard l(impl_->omu);
    auto it = impl_->order_index.find(lower(mod));
    if (it == impl_->order_index.end()) return ModState::Absent;
    return impl_->order[it->second].failed ? ModState::Failed : ModState::Loaded;
}
namespace {
KilnGateKey norm_key(KilnGateKey k) {
    k.size = sizeof(KilnGateKey);
    return k;
}
}  // namespace
KilnResult Gate::restore(const Record& r, std::string* why) {
    const Impl::Bind b = impl_->bind_of(r.field);
    if (!b.ok) {
        if (why) *why = "gate:unmapped: no such field";
        return KILN_ERR_NOT_FOUND;
    }
    if (b.space != KILN_GATE_SPACE_INST) {
        if (why) *why = "gate:use_a_layer: only instance records are restored";
        return KILN_ERR_INVALID_ARGUMENT;
    }
    const uint32_t wk = std::min<uint32_t>(b.desc.world_kind, 2);
    Impl::Entry e;
    e.op = Impl::Op::Restore;
    e.field = r.field;
    e.key = norm_key(r.key);
    e.rec = std::make_shared<Record>(r);
    if (r.hold) {
        e.handle = impl_->next_handle.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard l(impl_->hmu);
        impl_->hold_handles[e.handle] = Impl::HoldHandle{wk, 0, r.mod, r.field, norm_key(r.key)};
        ++impl_->holds_world[wk];
        ++impl_->holds_per_mod[r.mod];
    }
    return impl_->push(impl_->worlds[wk], std::move(e), false);
}
KilnResult Gate::park(const Record& r) {
    const uint32_t wk = r.world_kind < KILN_WORLD_KINDS ? r.world_kind : 0;
    Impl::World& W = impl_->worlds[wk];
    std::lock_guard l(W.tmx);
    W.parked_records.push_back(r);
    return KILN_OK;
}
KilnResult Gate::remove_absent(const Record& r) {
    const Impl::Bind b = impl_->bind_of(r.field);
    if (!b.ok) return KILN_ERR_NOT_FOUND;
    Impl::Entry e;
    e.op = Impl::Op::RemoveAbsent;
    e.field = r.field;
    e.key = norm_key(r.key);
    e.rec = std::make_shared<Record>(r);
    return impl_->push(impl_->worlds[std::min<uint32_t>(b.desc.world_kind, 2)], std::move(e), false);
}
std::vector<Record> Gate::parked(uint32_t world_kind) {
    if (world_kind >= KILN_WORLD_KINDS) return {};
    Impl::World& W = impl_->worlds[world_kind];
    std::lock_guard l(W.tmx);
    return W.parked_records;
}
void Gate::report_unmatched(std::string_view registry, std::string_view key, std::string_view mod, std::string_view why) {
    Impl::World& W = impl_->worlds[KILN_WORLD_SERVER];
    std::lock_guard l(W.tmx);
    W.unmatched.push_back("{\"mod\":" + jesc(mod) + ",\"ref\":" + jesc(std::string(registry) + "[" + std::string(key) + "]") +
                          ",\"outcome\":\"parked\",\"why\":" + jesc(why) + "}");
    if (W.unmatched.size() > 1024) W.unmatched.erase(W.unmatched.begin());
}
void Gate::set_request_sink(RequestSink fn, void* user) {
    std::lock_guard l(impl_->nmu);
    impl_->request_sink = fn;
    impl_->request_user = user;
}
void Gate::complete_request(uint64_t ticket, const KilnGateResult& r) {
    uint32_t world = KILN_WORLD_CLIENT;
    {
        std::lock_guard l(impl_->rmu);
        auto it = impl_->results.find(ticket);
        if (it == impl_->results.end()) return;
        KilnGateResult& s = it->second.r;
        const uint32_t flags = s.flags;
        s = r;
        s.size = sizeof s;
        s.ticket = ticket;
        s.flags = flags | r.flags | KILN_GATE_RESULT_REQUEST;
        world = it->second.world;
    }
    Impl::World& W = impl_->worlds[world];
    std::lock_guard tl(W.tmx);
    impl_->notice_later(W, ticket);
}
KilnResult Gate::apply_request(KilnOwner accepting, const KilnGateWrite& w, std::string_view source, uint64_t* ticket) {
    if (!ticket) return KILN_ERR_INVALID_ARGUMENT;
    return impl_->write(accepting, &w, ticket, true, source.empty() ? std::string_view("client request") : source);
}
void Gate::for_each_hold(uint32_t world_kind, const std::function<void(const HoldView&)>& fn) {
    if (world_kind >= KILN_WORLD_KINDS) return;
    Impl::World& W = impl_->worlds[world_kind];
    std::vector<HoldView> out;
    {
        std::lock_guard l(W.tmx);
        for (auto& [h, rec] : W.holds) {
            if (!rec->armed || rec->parked) continue;
            HoldView v;
            v.field = rec->field, v.key = rec->key, v.mod = rec->mod, v.label = rec->label, v.hold_kind = rec->kind;
            v.lo = rec->lo, v.hi = rec->hi, v.generation = rec->gen;
            out.push_back(std::move(v));
        }
    }
    for (const HoldView& v : out) fn(v);
}
uint64_t Gate::change_serial(uint32_t world_kind) {
    return world_kind < KILN_WORLD_KINDS ? impl_->worlds[world_kind].serial.load() : 0;
}
void Gate::set_view(uint32_t field, const KilnGateKey& key, const std::vector<HoldView>& holds) {
    const Impl::Bind b = impl_->bind_of(field);
    if (!b.ok) return;
    Impl::World& W = impl_->worlds[std::min<uint32_t>(b.desc.world_kind, 2)];
    const CellKey ck = impl_->cell_of(field, key);
    std::lock_guard l(W.tmx);
    Impl::Cell& c = W.cells[ck];
    c.key = ck;
    c.gkey = norm_key(key);
    c.view = holds;
}

Gate::Stats Gate::stats(uint32_t world_kind) {
    Impl::World& W = impl_->worlds[world_kind < KILN_WORLD_KINDS ? world_kind : 0];
    std::lock_guard l(W.tmx);
    Stats s = W.stats;
    s.frame_reads = W.frame_reads.load();
    s.frame_over = W.frame_over.load();
    s.queued = W.queued.load();
    s.holds = W.holds.size();
    s.cells = W.cells.size();
    s.journal_bytes = W.journal_bytes;
    s.notices = W.finished.size();
    s.orphans = W.orphans;
    std::lock_guard r(impl_->rmu);
    s.results = impl_->results.size();
    return s;
}

}  // namespace kiln::gate
