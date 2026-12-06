// SPDX-License-Identifier: MIT
// gate: binder hooks (behaviour, D7: the detour chain writes only its own detours and cells; raw writes are hooks_gate.cpp's)
// kiln.hooks v2 registry engine (design: hooks_chain.h). One safetyhook inline detour per target address; every Kiln
// handler on that address is a link in a chain that is only ever walked through 8-byte cells.
//
// Generated code (all of it preserves every register and the flags except where noted, and never calls out except
// through kiln_hk_slow, which has unwind info):
//   entry stub  (per target)  push rcx; rcx = this thread's caller table (TEB TlsSlots, no call); record [rsp];
//                             pop; jmp [head cell]. First call of a thread: call kiln_hk_slow once (flags saved).
//   adapter     (per structured link)  r11 = Link; jmp kiln_hk_structured
//   mid stub    (per mid link)         push [next cell]; push Link; jmp kiln_hk_mid
//   adapter     (per typed link)       r11 = Link; jmp kiln_hk_typed
//   continuation(per raw/structured link)  jmp [next cell]
//
// Locking: g_mutex serialises every mutation (install, revoke, rebuild, map). Dispatch never takes it: it reads cells,
// Link fields that never change after publication, the atomic `live` flag and `handle` (relaxed: a plain load), and
// counts calls in the calling thread's own table. Handler-exclusive timing uses shared relaxed counters per (target, owner).
//
// Link slots: a revoked link is never freed (a call in flight may still be inside it, and a raw link's continuation may
// be held forever), but it leaves its target's chain order: Target::order holds the live links only, Target::dead the
// revoked ones, whose cells rebuild() keeps forwarding. An install whose target, kind, handler, user data, argument
// count, owner and label equal a revoked link's revives that link (same slot, same stubs, a new handle) instead of
// taking a new slot; see revive() for why a call still in flight through the old incarnation stays correct.
#include "hooks_chain.h"
#include "module_place.h"
#include "hooks_patch_policy.h"
#include "hooks_code.h"
#include "hooks_typed_result.h"

#include <windows.h>

#include <tlhelp32.h>

#include <intrin.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "../hook_owner.h"
#include "../log.h"
#include "nlohmann/json.hpp"
#include "safetyhook.hpp"
// Zydis.h repeats the static-build defines the target already passes on the command line.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmacro-redefined"
#include "Zydis.h"
#pragma clang diagnostic pop

namespace kiln::hooks {
namespace seh {
bool call_detour(KilnDetourFn fn, KilnHookCall* call, void* user, uintptr_t* out, unsigned long* code,
                 volatile const bool* in_original);
bool call_detour2(KilnDetourFn2 fn, KilnHookCall2* call, void* user, uintptr_t* out, unsigned long* code,
                  volatile const bool* in_original);
bool call_typed(KilnTypedFn fn, KilnCallFrame* frame, void* user, uintptr_t* out, unsigned long* code,
                volatile const bool* in_original);
bool call_mid(KilnMidFn fn, KilnRegisters* regs, void* user, unsigned long* code);
bool copy(void* dst, const void* src, size_t n);
}  // namespace seh
}  // namespace kiln::hooks

namespace kiln::hooks::chain {
namespace {

using json = nlohmann::ordered_json;

constexpr uint32_t kFrameMagic = 0x4B484B31;  // "KHK1"
constexpr uint32_t kTypedMagic = 0x4B485431;  // "KHT1"
constexpr size_t kCodeCap = 4u << 20, kDataCap = 2u << 20, kCommitStep = 64u << 10;
constexpr size_t kFootprint = 16;  // bytes of the target compared/recorded for foreign detection

// A Link is created once and never freed: its stubs, cells and this record outlive the handler's owner, so a stale
// caller (a revoked link's continuation, a dispatch racing a revoke) always lands on valid memory.
struct Target;
struct HandlerAccount {
    Target* target = nullptr;
    std::string mod, hook;  // cached owner id and installed hook name, retained after the owner/links leave
    timing::Counter counter;
};
struct TscClock {
    static uint64_t now() { return __rdtsc(); }
};
using HandlerTimer = timing::Scope<TscClock>;
using HandlerPause = timing::Pause<TscClock>;

struct Link {
    std::atomic<KilnHandle> handle{0};       // changes when the link is revived (an old handle must not revoke it)
    KilnOwner owner = 0;
    std::string owner_name, owner_key;       // owner_key = normalised for before/after matching
    std::string label, before, after;
    int32_t priority = 0;
    bool newest_first = false;               // see Order; read under the mutex only
    uint64_t seq = 0;
    Kind kind = Kind::Raw;
    std::atomic<bool> live{true};
    Target* target = nullptr;
    timing::Counter* handler_time = nullptr;  // shared by this target's links with the same owner
    uint32_t slot = 0;
    void* fn = nullptr;
    void* user = nullptr;
    uint32_t sret_size = 0;                  // immutable across this link incarnation
    uint32_t arg_count = 0;                  // typed: the stack arguments forwarded (positions beyond the fourth)
    uint8_t* entry = nullptr;                // what the previous link / head cell jumps to
    uint8_t* cont = nullptr;                 // continuation stub (raw, structured, v1); null for mid
    std::atomic<uintptr_t>* next = nullptr;  // cell: entry of the following live link, or the trampoline
    std::vector<std::string> warned;         // dropped constraints already reported
    Link* anchor = nullptr;                  // dead: the live link it hung after when it died (null = chain start)
    KilnHandle h() const { return handle.load(std::memory_order_relaxed); }
};

// How kiln.log and the hook map name a target: "rva 0x..." in the game exe; "<module>+0x..." in another module (a hook
// inside a module opened with open_module, kiln_hooks.h). Worked out before the registry mutex is taken: finding the
// module takes the loader lock, which a plugin installing a hook from its DllMain already holds.
struct Place {
    std::string text;        // "rva 0x1234" | "creative.dll+0x15f5f7" | "0x7ff6..." (in no module)
    std::string short_text;  // "0x1234" | "creative.dll+0x15f5f7": the part after "<owner>@" in a default label
    std::string module;      // the module's file name; "" in the game exe
    uintptr_t offset = 0;    // from the module's base
    std::string path;        // the module's file (module_place.h: relative to the game folder, else the full path)
};

struct Target {
    uintptr_t addr = 0;
    Place where;
    uint32_t slot = 0;
    safetyhook::InlineHook hook;             // process lifetime: never reset
    uint8_t* entry_stub = nullptr;
    std::atomic<uintptr_t>* head = nullptr;
    uintptr_t trampoline = 0;
    std::vector<Link*> order;                // the live links in chain order (what the map, stats and lookups walk)
    std::vector<Link*> dead;                 // revoked links: never freed, their cells still forward (rebuild only)
    std::map<KilnOwner, std::unique_ptr<HandlerAccount>> handler_accounts;
    std::string label_cache;
    std::string symbol;                      // sigdb name of addr, cached (refreshed when symbol_gen changes)
    uint64_t symbol_gen = ~uint64_t{0};
    uint8_t own[kFootprint] = {};
    size_t own_len = 5;
    bool before_present = false;
    Dest before;
    bool over_present = false;
    Dest over;
    std::atomic<bool> dirty{false};          // a link faulted and was disabled: take it out of the chain at the next sweep()
};

// Per-thread record of the game's return address for each target slot.
// caller[] comes first: the entry stub stores at [table + 8 * slot].
struct Block {
    uintptr_t caller[kMaxTargets] = {};
    DWORD tid = 0;
    // Dispatches counted on the thread that made them (only it writes; stats() sums the tables). A table is one heap
    // block per thread, so hot links on different threads never share a cache line for these.
    std::atomic<uint64_t> detour_calls{0}, mid_calls{0};
};

struct Arena {
    uint8_t* base = nullptr;
    uint8_t* code = nullptr;
    uint8_t* data = nullptr;
    size_t code_used = 0, code_committed = 0, data_used = 0, data_committed = 0;
};

struct State {
    Env env;
    bool ready = false;
    DWORD tls = TLS_OUT_OF_INDEXES;
    Arena arena;
    std::atomic<uintptr_t>* cell_slow = nullptr;
    std::atomic<uintptr_t>* cell_structured = nullptr;
    std::atomic<uintptr_t>* cell_mid = nullptr;
    std::atomic<uintptr_t>* cell_typed = nullptr;

    std::mutex mutex;
    std::vector<Target*> targets;
    std::map<uintptr_t, Target*> by_addr;
    uint64_t next_seq = 1;
    uint32_t next_link = 0;  // index into links

    std::atomic<Link*> links[kMaxLinks];
    // Append-only and published by count's release store, before a handler can enter the new link. Readers of a
    // numeric snapshot never take mutex. At most one account per non-raw link ever created; no additional limit.
    HandlerAccount* timing_accounts[kMaxLinks] = {};
    std::atomic<size_t> timing_count{0};
    double handler_ms_per_tick = 0;  // calibrated once before ready, not QPC frequency (QPC and RDTSC have different units)
    std::vector<MapExtension> extensions;
    bool warned_75 = false, warned_full = false;  // link-slot use (one warning each)
    uint64_t symbol_gen = 0;                      // bumped by refresh_symbols()

    // Addresses the physical detour could not be placed on, with the bytes they had then: the same bytes are refused
    // at once (no allocation, no new log line); different bytes are tried again.
    struct Refusal {
        uint8_t bytes[kFootprint] = {};
        bool readable = false;
    };
    std::map<uintptr_t, Refusal> refused;
    // The head cell and entry stub of a target whose detour failed, kept for the next new target (no arena leak).
    std::atomic<uintptr_t>* spare_head = nullptr;
    uint8_t* spare_stub = nullptr;

    std::atomic<bool> world_checked{false};

    // thread tables: plain Win32 so the slow path can never throw
    SRWLOCK block_lock = SRWLOCK_INIT;
    Block* blocks[4096] = {};
    size_t block_count = 0;
    Block overflow;
};

State& S() {
    static State& s = *new State;  // process lifetime
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------
// Arena: one reservation, code at the bottom, data (cells) above it, both RIP-relative reachable.

bool arena_init() {
    Arena& a = S().arena;
    if (a.base) return true;
    a.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kCodeCap + kDataCap, MEM_RESERVE, PAGE_NOACCESS));
    if (!a.base) return false;
    a.code = a.base;
    a.data = a.base + kCodeCap;
    return true;
}

uint8_t* alloc_code(size_t n) {
    Arena& a = S().arena;
    n = (n + 15) & ~size_t{15};
    if (a.code_used + n > kCodeCap) return nullptr;
    while (a.code_used + n > a.code_committed) {
        if (!VirtualAlloc(a.code + a.code_committed, kCommitStep, MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return nullptr;
        a.code_committed += kCommitStep;
    }
    uint8_t* p = a.code + a.code_used;
    a.code_used += n;
    return p;
}

std::atomic<uintptr_t>* alloc_cells(size_t count, uintptr_t init = 0) {
    Arena& a = S().arena;
    const size_t n = count * 8;
    if (a.data_used + n > kDataCap) return nullptr;
    while (a.data_used + n > a.data_committed) {
        if (!VirtualAlloc(a.data + a.data_committed, kCommitStep, MEM_COMMIT, PAGE_READWRITE)) return nullptr;
        a.data_committed += kCommitStep;
    }
    auto* p = reinterpret_cast<std::atomic<uintptr_t>*>(a.data + a.data_used);
    a.data_used += n;
    for (size_t i = 0; i < count; ++i) new (&p[i]) std::atomic<uintptr_t>(init);
    return p;
}

// ---- a tiny emitter: only the instruction forms the stubs need ----
struct Em {
    uint8_t* p;
    uint8_t* start;
    explicit Em(uint8_t* at) : p(at), start(at) {}
    void b(uint8_t x) { *p++ = x; }
    void d32(int32_t v) { std::memcpy(p, &v, 4); p += 4; }
    void q(uint64_t v) { std::memcpy(p, &v, 8); p += 8; }
    // opcode bytes already written; the disp32 that follows is the last field of the instruction.
    void rip(const void* cell) {
        const intptr_t d = reinterpret_cast<const uint8_t*>(cell) - (p + 4);
        d32(static_cast<int32_t>(d));
    }
    void jmp_cell(const void* cell) { b(0xFF), b(0x25), rip(cell); }    // jmp  [rip+cell]
    void call_cell(const void* cell) { b(0xFF), b(0x15), rip(cell); }   // call [rip+cell]
    void push_cell(const void* cell) { b(0xFF), b(0x35), rip(cell); }   // push [rip+cell]
    size_t size() const { return static_cast<size_t>(p - start); }
};

void flush(const void* p, size_t n) { FlushInstructionCache(GetCurrentProcess(), p, n); }

// ---- thread tables ----
Block* current_block() {
    State& s = S();
    if (s.tls < 64) return reinterpret_cast<Block*>(__readgsqword(0x1480 + 8 * s.tls));
    const auto* ex = reinterpret_cast<const uintptr_t*>(__readgsqword(0x1780));
    return ex ? reinterpret_cast<Block*>(ex[s.tls - 64]) : nullptr;
}

bool thread_dead(DWORD tid) {
    HANDLE h = OpenThread(SYNCHRONIZE, FALSE, tid);
    if (!h) return GetLastError() == ERROR_INVALID_PARAMETER;
    const bool dead = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
    CloseHandle(h);
    return dead;
}

}  // namespace
}  // namespace kiln::hooks::chain

// The first call of a thread through any entry stub (kiln_hk_slow). Never throws, never fails: the shared overflow
// block takes over when the table is full.
extern "C" void* kiln_hk_alloc_block(void) {
    using namespace kiln::hooks::chain;
    State& s = S();
    const DWORD saved_error = GetLastError();  // runs inside a game call: OpenThread/HeapAlloc must not leak into it
    const DWORD me = GetCurrentThreadId();
    AcquireSRWLockExclusive(&s.block_lock);
    Block* b = nullptr;
    for (size_t i = 0; i < s.block_count && !b; ++i)
        if (s.blocks[i]->tid == me) b = s.blocks[i];
    for (size_t i = 0; i < s.block_count && !b; ++i)
        if (s.blocks[i]->tid && thread_dead(s.blocks[i]->tid)) b = s.blocks[i];  // recycle a finished thread's table
    if (!b && s.block_count < 4096) {
        b = static_cast<Block*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Block)));
        if (b) s.blocks[s.block_count++] = b;
    }
    if (b) {
        std::memset(b->caller, 0, sizeof b->caller);
        b->tid = me;
    } else {
        b = &s.overflow;
    }
    ReleaseSRWLockExclusive(&s.block_lock);
    TlsSetValue(s.tls, b);
    SetLastError(saved_error);
    return b;
}

namespace kiln::hooks::chain {
namespace {

// ---------------------------------------------------------------------------------------------------------------------
// Owners and constraint matching

std::string norm_owner(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    // "service:kiln-chat.dll" -> "kiln.chat"; "emf:coolmod" -> "coolmod"
    const size_t colon = s.find(':');
    if (colon != std::string::npos && colon < 12) s.erase(0, colon + 1);
    if (s.size() > 4 && s.compare(s.size() - 4, 4, ".dll") == 0) s.erase(s.size() - 4);
    for (char& c : s)
        if (c == '-' || c == '_') c = '.';
    return s;
}

std::vector<std::string> split_owners(const std::string& list) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= list.size()) {
        size_t j = list.find(',', i);
        if (j == std::string::npos) j = list.size();
        std::string t = list.substr(i, j - i);
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        if (!t.empty()) out.push_back(norm_owner(t));
        i = j + 1;
    }
    return out;
}

std::string hex(uintptr_t v) {
    char b[32];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

uintptr_t rva_of(uintptr_t a) { return a - S().env.image_lo; }

std::string target_label(Target& t);

// ---------------------------------------------------------------------------------------------------------------------
// Ordering: constraints (a stable topological sort, earlier-registered constraints win a cycle), then priority
// (higher first), then, at one priority, the links that ask for it (KILN_HOOK_NEWEST_FIRST) newest first, then the
// others in registration order.

std::vector<Link*> order_links(std::vector<Link*> live, Target& t) {
    std::sort(live.begin(), live.end(), [](const Link* a, const Link* b) { return a->seq < b->seq; });
    const size_t n = live.size();
    std::vector<std::vector<size_t>> out(n);
    std::vector<size_t> indeg(n, 0);
    auto reaches = [&](size_t from, size_t to) {
        std::vector<size_t> stack{from};
        std::vector<char> seen(n, 0);
        while (!stack.empty()) {
            const size_t x = stack.back();
            stack.pop_back();
            if (x == to) return true;
            if (seen[x]) continue;
            seen[x] = 1;
            for (size_t y : out[x]) stack.push_back(y);
        }
        return false;
    };
    auto add_edge = [&](size_t a, size_t b, Link* who, const char* what, const std::string& tok) {
        if (a == b || live[a]->owner_key == live[b]->owner_key) return;
        if (std::find(out[a].begin(), out[a].end(), b) != out[a].end()) return;
        if (reaches(b, a)) {  // would close a cycle: the later constraint loses
            const std::string key = std::string(what) + ":" + tok;
            if (std::find(who->warned.begin(), who->warned.end(), key) == who->warned.end()) {
                who->warned.push_back(key);
                KLOG_W("hooks: ordering on %s: link \"%s\" of %s asked to run %s %s, which contradicts an earlier "
                       "constraint; dropped",
                       target_label(t).c_str(), who->label.c_str(), who->owner_name.c_str(), what, tok.c_str());
            }
            return;
        }
        out[a].push_back(b);
        ++indeg[b];
    };
    for (size_t i = 0; i < n; ++i) {
        for (const std::string& tok : split_owners(live[i]->before))
            for (size_t j = 0; j < n; ++j)
                if (live[j]->owner_key == tok) add_edge(i, j, live[i], "before", tok);
        for (const std::string& tok : split_owners(live[i]->after))
            for (size_t j = 0; j < n; ++j)
                if (live[j]->owner_key == tok) add_edge(j, i, live[i], "after", tok);
    }
    std::vector<Link*> sorted;
    std::vector<char> done(n, 0);
    // i runs before best: higher priority; at one priority the newest-first links precede the others and run newest
    // first (live is in registration order, so a larger index is newer); the others keep registration order
    auto before_best = [&](size_t i, size_t best) {
        if (live[i]->priority != live[best]->priority) return live[i]->priority > live[best]->priority;
        if (live[i]->newest_first != live[best]->newest_first) return live[i]->newest_first;
        return live[i]->newest_first && i > best;
    };
    for (size_t step = 0; step < n; ++step) {
        size_t best = n;
        for (size_t i = 0; i < n; ++i) {
            if (done[i] || indeg[i]) continue;
            if (best == n || before_best(i, best)) best = i;
        }
        if (best == n) break;  // cannot happen: edges that close a cycle were dropped
        done[best] = 1;
        sorted.push_back(live[best]);
        for (size_t y : out[best]) --indeg[y];
    }
    return sorted;
}

// g_mutex held. Moves a link out of the live order into the dead list. Its anchor is the live link before it, so its
// cell keeps forwarding to whatever follows that position. The caller has cleared `live` (or a fault did).
void retire(Target& t, Link* l) {
    auto it = std::find(t.order.begin(), t.order.end(), l);
    if (it == t.order.end()) return;
    l->anchor = it == t.order.begin() ? nullptr : *(it - 1);
    t.order.erase(it);
    t.dead.push_back(l);
}

// g_mutex held. Retires links a fault disabled (dispatch cleared `live` without the mutex).
void normalize(Target& t) {
    for (size_t i = 0; i < t.order.size();) {
        if (t.order[i]->live.load(std::memory_order_acquire)) {
            ++i;
            continue;
        }
        retire(t, t.order[i]);
    }
}

// What a target's chain should look like: the live links in their order, the entry each one's cell must name, what
// each dead link's cell must name, and what the head cell must name. Computing it changes nothing; apply_plan()
// publishes it.
struct Plan {
    std::vector<Link*> live;
    std::vector<uintptr_t> next;
    std::vector<std::pair<Link*, uintptr_t>> dead;
    uintptr_t head = 0;
    uintptr_t next_of(const Link* l) const {
        for (size_t i = 0; i < live.size(); ++i)
            if (live[i] == l) return next[i];
        return 0;
    }
};

// g_mutex held, normalize() done. Recomputes a target's chain (no cell is touched).
Plan plan_chain(Target& t) {
    Plan p;
    p.live = order_links(t.order, t);
    p.next.resize(p.live.size());
    uintptr_t following = t.trampoline;
    for (size_t i = p.live.size(); i-- > 0;) {
        p.next[i] = following;
        following = reinterpret_cast<uintptr_t>(p.live[i]->entry);
    }
    p.head = following;
    // A dead link forwards to what follows its place: the link after its (nearest live) anchor, else the head. A dead
    // raw link whose handler has a live raw link on this target (it was replaced or re-installed) forwards to what
    // follows that link instead: both share one handler, and the handler reads one continuation variable, so a call
    // that already ran the handler goes on after the live link's place and never enters the handler again.
    p.dead.reserve(t.dead.size());
    for (Link* d : t.dead) {
        uintptr_t to = 0;
        if (d->kind == Kind::Raw)
            for (size_t i = 0; i < p.live.size() && !to; ++i)
                if (p.live[i]->kind == Kind::Raw && p.live[i]->fn == d->fn) to = p.next[i];
        if (!to) {
            Link* a = d->anchor;
            while (a && !a->live.load(std::memory_order_acquire)) a = a->anchor;
            d->anchor = a;  // path compression (same meaning)
            to = a ? p.next_of(a) : p.head;
            if (!to) to = p.head;  // cannot happen: a live anchor is in the plan
        }
        p.dead.emplace_back(d, to);
    }
    return p;
}

// g_mutex held. Retargets the cells: the dead links' first (they only name live entries of the new plan), then the
// live ones tail to head and the head last, so a thread walking the chain always lands on a valid entry (or the
// trampoline). A new or revived link's own cell is filled by install() before this runs.
void apply_plan(Target& t, Plan& p) {
    // The links changed: code_state's generation moves. Every caller holds the chain mutex and then code::registry()'s
    // lock. The detour stays after its last link is revoked, so the bytes it wrote stay owned: nothing is removed here.
    code::registry().touch_locked();
    for (auto& [d, to] : p.dead)
        if (d->next->load(std::memory_order_relaxed) != to) d->next->store(to, std::memory_order_release);
    for (size_t i = p.live.size(); i-- > 0;)
        if (p.live[i]->next->load(std::memory_order_relaxed) != p.next[i])
            p.live[i]->next->store(p.next[i], std::memory_order_release);
    if (t.head->load(std::memory_order_relaxed) != p.head) t.head->store(p.head, std::memory_order_release);
    t.order = std::move(p.live);
}

// g_mutex held. Recomputes a target's chain and retargets the cells. Safe against concurrent callers: every cell
// always names a valid entry (or the trampoline).
void rebuild(Target& t) {
    normalize(t);
    Plan p = plan_chain(t);
    apply_plan(t, p);
}

void notify_changed() {
    if (S().env.changed) S().env.changed();
}

// ---------------------------------------------------------------------------------------------------------------------
// Foreign hooks

bool read_guarded(uintptr_t a, void* out, size_t n) { return seh::copy(out, reinterpret_cast<const void*>(a), n); }

bool module_of(uintptr_t a, Dest& d) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(a), &mod) ||
        !mod)
        return false;
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    if (!n) return false;
    std::wstring w(path, n);
    d.path = module_path_text(to_utf8(w), S().env.game_dir);
    const size_t slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w.erase(0, slash + 1);
    d.module = to_utf8(w);
    d.offset = a - reinterpret_cast<uintptr_t>(mod);
    std::string low = d.module;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    // Kiln's modules are kiln-core.dll and kiln-<service|plugin>.dll; a third-party "KilnTweaks.dll" is not one of them.
    d.own = low.size() > 9 && low.rfind("kiln-", 0) == 0 && low.compare(low.size() - 4, 4, ".dll") == 0;
    return true;
}

bool outside_exe(uintptr_t a) { return a < S().env.image_lo || a >= S().env.image_hi; }

// Call without the registry mutex (module_of takes the loader lock).
Place place_of(uintptr_t a) {
    Place p;
    if (!outside_exe(a)) {
        p.short_text = hex(rva_of(a));
        p.text = "rva " + p.short_text;
        return p;
    }
    Dest d;
    if (module_of(a, d)) {
        p.module = d.module;
        p.offset = d.offset;
        p.path = d.path;
        p.short_text = d.module + "+" + hex(d.offset);
        p.text = p.short_text + module_place_suffix(d.path);  // the bracket the overlap lines use (module_place.h)
    } else {
        p.text = p.short_text = hex(a);
    }
    return p;
}

// The length of the x64 instruction at b (0: not decodable).
size_t insn_len(const uint8_t* b, size_t n) {
    ZydisDecoder dec{};
    if (!ZYAN_SUCCESS(ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64))) return 0;
    ZydisDecodedInstruction in{};
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, nullptr, b, n, &in))) return 0;
    return in.length;
}

// How the foreign-hook analysis (hooks_foreign.h) sees this process.
foreign::Probe probe() {
    foreign::Probe p;
    p.image_lo = S().env.image_lo;
    p.image_hi = S().env.image_hi;
    p.read = &read_guarded;
    p.module_of = &module_of;
    p.file = S().env.file_bytes;
    p.insn_len = &insn_len;
    return p;
}

}  // namespace

Dest analyze(uintptr_t at, const uint8_t* bytes) { return foreign::analyze(probe(), at, bytes); }

namespace {

std::string dest_text(const Dest& d) {
    if (!d.module.empty()) return d.module + "+" + hex(d.offset) + module_place_suffix(d.path);
    if (d.game) return foreign::game_code_text(rva_of(d.address));
    if (d.address) return "an unnamed jump target " + hex(d.address);
    return "patched bytes";
}

json dest_json(const Dest& d) {
    json j;
    j["module"] = d.module;
    j["offset"] = hex(d.offset);
    if (!d.path.empty()) j["path"] = d.path;
    if (d.address) j["address"] = hex(d.address);
    if (d.in_place) j["inPlace"] = true;
    if (d.game) j["game"] = true;
    j["own"] = d.own;
    return j;
}

// g_mutex held. The sigdb name of the target's address, looked up once per symbol generation (sigdb's lookup scans
// every symbol; the map writer asks for every target).
const std::string& target_symbol(Target& t) {
    State& s = S();
    if (t.symbol_gen != s.symbol_gen) {
        t.symbol = s.env.symbol_at ? s.env.symbol_at(t.addr) : std::string();
        t.symbol_gen = s.symbol_gen;
        t.label_cache.clear();
    }
    return t.symbol;
}

std::string target_label(Target& t) {
    const std::string& sym = target_symbol(t);  // may clear the cache
    if (!t.label_cache.empty()) return t.label_cache;
    std::string name = sym;
    if (name.empty())
        for (Link* l : t.order)
            if (!l->label.empty()) {
                name = l->label;
                break;
            }
    if (name.empty()) name = t.where.text;
    t.label_cache = name;
    return name;
}

// g_mutex held. The target's live links as "<label> (<owner>)", for the lines about another module's hook on it: they
// name the hook and who placed it, not the sigdb name of the address (hook_owner.h). The target's label when none is live.
std::string links_text(Target& t) {
    std::vector<std::string> seen;
    std::string out;
    for (Link* l : t.order) {
        const std::string one = hook_link_text(l->label.empty() ? target_label(t) : l->label, l->owner_name);
        if (std::find(seen.begin(), seen.end(), one) != seen.end()) continue;
        seen.push_back(one);
        out += (out.empty() ? "" : ", ") + one;
    }
    return out.empty() ? target_label(t) : out;
}

// ---------------------------------------------------------------------------------------------------------------------
// Writing the detour (the first link on a target)
//
// safetyhook's own enable() only catches a thread that *runs* into the bytes while it writes: it makes the page
// non-executable for that moment and a vectored handler moves the thread (and not even that when the target is in the
// same module as safetyhook, as in hooks_v2_test: the page stays executable then). A thread that is not running, because
// the scheduler has paused it right after the function's first instruction, sits inside the bytes being replaced and
// resumes in the middle of the new jump: garbage. On a loaded machine that crashed 5 of 72 test runs, always at
// function+1 of a function being hooked for the first time. So Kiln does what MinHook does: stop every other thread, write
// the jump, move each thread that is inside the replaced bytes to the same instruction in the trampoline, resume. From the
// first SuspendThread to the last ResumeThread this code allocates nothing, logs nothing and takes no lock (a stopped
// thread may hold the heap lock or the loader lock): it makes kernel calls and writes bytes.

// Where each instruction boundary inside the replaced bytes lives in the trampoline. safetyhook copies the replaced
// instructions one by one; a short jump grows when it is relocated, so the offsets can differ.
struct IpMap {
    uint8_t n = 0;
    uint16_t from[24] = {};  // offset in the original function
    uint16_t to[24] = {};    // offset of the same instruction in the trampoline
};

bool build_ip_map(const std::vector<uint8_t>& orig, const uint8_t* tramp, size_t tramp_size, IpMap& m) {
    ZydisDecoder dec{};
    if (!ZYAN_SUCCESS(ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64))) return false;
    size_t o = 0, t = 0;
    while (o < orig.size()) {
        ZydisDecodedInstruction io{}, it{};
        if (m.n >= 24 || tramp_size <= t) return false;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, nullptr, orig.data() + o, orig.size() - o, &io))) return false;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, nullptr, tramp + t, std::min<size_t>(15, tramp_size - t), &it)))
            return false;
        m.from[m.n] = static_cast<uint16_t>(o);
        m.to[m.n] = static_cast<uint16_t>(t);
        ++m.n;
        o += io.length;
        t += it.length;
    }
    return o == orig.size();
}

// The bytes that go over the function's start: `jmp rel32` to the jump in the trampoline's epilogue that safetyhook
// built for our entry stub, else (a far trampoline) an absolute jump straight to the entry stub; nops after it.
struct PatchBytes {
    uint8_t b[32] = {};
    size_t len = 0;
};

bool make_patch(const Target& t, PatchBytes& out) {
    const auto& orig = t.hook.original_bytes();
    const size_t L = orig.size();
    if (L < 5 || L > sizeof out.b) return false;
    const uint8_t* tr = t.hook.trampoline().data();
    const size_t trn = t.hook.trampoline().size();
    const uint64_t dest = static_cast<uint64_t>(t.hook.destination_address());
    // safetyhook's epilogue: FF 25 00000000 <destination:8>
    const uint8_t* epi = nullptr;
    for (size_t i = 0; tr && i + 14 <= trn && !epi; ++i) {
        uint64_t q = 0;
        if (tr[i] == 0xFF && tr[i + 1] == 0x25 && !std::memcmp(tr + i + 2, "\0\0\0\0", 4)) {
            std::memcpy(&q, tr + i + 6, 8);
            if (q == dest) epi = tr + i;
        }
    }
    std::memset(out.b, 0x90, L);
    out.len = L;
    if (epi) {
        const int64_t rel = reinterpret_cast<intptr_t>(epi) - static_cast<intptr_t>(t.addr + 5);
        if (rel < INT32_MIN || rel > INT32_MAX) return false;
        out.b[0] = 0xE9;
        const int32_t r32 = static_cast<int32_t>(rel);
        std::memcpy(out.b + 1, &r32, 4);
        return true;
    }
    if (L < 14) return false;
    out.b[0] = 0xFF, out.b[1] = 0x25;
    std::memset(out.b + 2, 0, 4);
    std::memcpy(out.b + 6, &dest, 8);
    return true;
}

struct Stopped {
    HANDLE h = nullptr;
    bool unknown_id = false;
    bool skip = false;  // the calling thread: listed (its handle is closed with the others) but never stopped
    bool suspended = false;
    bool has_rip = false;
    uintptr_t rip = 0;
};

constexpr DWORD kThreadAccess = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT |
                                THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;

// Every thread of the process, opened (not stopped yet), through ntdll's NtGetNextThread: one cheap call per thread (a
// Toolhelp snapshot costs several milliseconds under Wine). False: not available here, nothing is left open.
bool open_threads_nt(std::vector<Stopped>& out) {
    using NtGetNextThreadFn = LONG(NTAPI*)(HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes,
                                           ULONG flags, PHANDLE next);
    static const auto next_thread = reinterpret_cast<NtGetNextThreadFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread")));
    if (!next_thread) return false;
    constexpr LONG kNoMoreEntries = static_cast<LONG>(0x8000001A);
    const DWORD me = GetCurrentThreadId();
    const size_t first = out.size();
    HANDLE prev = nullptr;
    LONG status = 0;
    for (;;) {
        HANDLE h = nullptr;
        status = next_thread(GetCurrentProcess(), prev, kThreadAccess, 0, 0, &h);
        if (status < 0 || !h) break;
        Stopped st;
        st.h = prev = h;  // `prev` stays open: it is the cursor for the next call, and we close it with the rest
        const DWORD id = GetThreadId(h);
        st.unknown_id = id == 0;
        st.skip = id == 0 || id == me;  // a thread whose id we cannot read is never stopped: it might be this one
        out.push_back(st);
    }
    if (status == kNoMoreEntries) return true;
    for (size_t i = first; i < out.size(); ++i) CloseHandle(out[i].h);
    out.resize(first);
    return false;
}

// The same through a Toolhelp snapshot. False: no list.
bool open_threads_toolhelp(std::vector<Stopped>& out, size_t& unopened, bool checked = false) {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    const DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        HANDLE h = OpenThread(kThreadAccess, FALSE, te.th32ThreadID);
        if (!h) {
            ++unopened;
            continue;
        }
        Stopped st;
        st.h = h;
        out.push_back(st);
    }
    const DWORD error = GetLastError();
    CloseHandle(snap);
    if (checked && error != ERROR_NO_MORE_FILES) {
        for (auto& t : out) CloseHandle(t.h);
        out.clear();
        return false;
    }
    return true;
}

struct FreezeReport {
    size_t threads = 0;   // other threads listed and opened (candidates for stopping)
    size_t stopped = 0;   // of those, the ones SuspendThread really stopped
    size_t unopened = 0, unstopped = 0, in_range = 0, moved = 0, no_context = 0;
    size_t exited = 0;    // listed, could not be stopped, and its thread object is signalled
    size_t unstarted = 0; // stopped before it ever ran (Wine: listed before its creator started it); no context asked
    // the first threads that stayed unchecked, for the log line written after everything runs again
    struct Unchecked { DWORD tid, error, exit_code; bool no_id; } why[4] = {};
    size_t why_n = 0;
    void note(DWORD tid, DWORD error, DWORD exit_code, bool no_id) {
        if (why_n < 4) why[why_n++] = {tid, error, exit_code, no_id};
    }
    double stopped_ms = 0;  // how long the other threads stood still
    double list_ms = 0;     // listing and opening them first (they still run)
    bool written = false;
};

// ntdll's NtQueryInformationThread, looked up before any thread is stopped (a lookup may take the loader lock).
using QueryThreadFn = LONG(NTAPI*)(HANDLE thread, ULONG info_class, void* info, ULONG size, ULONG* returned);

QueryThreadFn query_thread_fn() {
    static const auto fn = reinterpret_cast<QueryThreadFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    return fn;
}

// True only for a thread that has no TEB yet: it has never run. Windows makes a thread and its TEB in one kernel call,
// so there this is never true. Wine lists a new thread (NtGetNextThread, Toolhelp) as soon as the wineserver has made
// it, and the thread registers its TEB only when it starts at the Unix level, which its creator does after that server
// call. GetThreadContext on such a thread waits for a context only the started thread can send, so when the creator is
// one of the threads we stopped, it waits forever: the hook install froze the process (Wine 11.20-staging, with and
// without ntsync; hooks_v2_test's "starts" case). A thread that has not started is not inside any code, and when it
// starts the wineserver sees our suspension and stops it before its first instruction, so it needs no check. When the
// query fails, the thread is treated as started (GetThreadContext as before).
bool thread_not_started(QueryThreadFn query, HANDLE h) {
    struct {  // THREAD_BASIC_INFORMATION
        LONG exit_status;
        void* teb;
        void* client_id[2];
        uintptr_t affinity;
        LONG priority, base_priority;
    } info{};
    constexpr ULONG kThreadBasicInformation = 0;
    return query && query(h, kThreadBasicInformation, &info, sizeof info, nullptr) >= 0 && !info.teb;
}

// Every stopped thread's instruction pointer (GetThreadContext also waits until the thread has really stopped).
// Nothing in here may allocate, log, lock or throw: other threads are stopped.
void read_stopped_positions(std::vector<Stopped>& th, FreezeReport& rep, QueryThreadFn query) {
    alignas(16) CONTEXT ctx;
    for (Stopped& s : th) {
        if (!s.suspended) continue;
        if (thread_not_started(query, s.h)) {
            ++rep.unstarted;
            continue;
        }
        ctx.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(s.h, &ctx)) {
            s.has_rip = true;
            s.rip = static_cast<uintptr_t>(ctx.Rip);
        } else {
            ++rep.no_context;
        }
    }
}

// Nothing in here may allocate, log, lock or throw: other threads are stopped.
void write_with_threads_stopped(std::vector<Stopped>& th, uintptr_t addr, const PatchBytes& pb, const IpMap* map,
                                uintptr_t tramp, FreezeReport& rep, uint32_t* unchecked = nullptr,
                                QueryThreadFn query = nullptr) {
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (Stopped& s : th) {
        // Only a signalled thread object proves termination. An exit status alone is not a wait:
        // termination may be asynchronous, and 259 is also a legitimate final exit code.
        DWORD code = STILL_ACTIVE;
        if (s.unknown_id) {  // its id could not be read, so it is never stopped (it might be this thread)
            const DWORD wait = WaitForSingleObject(s.h, 0);
            const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
            if (wait == WAIT_OBJECT_0) { ++rep.exited; continue; }
            GetExitCodeThread(s.h, &code);  // diagnostic only
            if (unchecked) { ++rep.no_context; rep.note(0, error, code, true); }
            continue;
        }
        if (s.skip) continue;  // the calling thread
        s.suspended = SuspendThread(s.h) != static_cast<DWORD>(-1);
        if (s.suspended) { ++rep.stopped; continue; }
        const DWORD error = GetLastError();
        if (WaitForSingleObject(s.h, 0) == WAIT_OBJECT_0) { ++rep.exited; continue; }
        GetExitCodeThread(s.h, &code);  // diagnostic only
        ++rep.unstopped;
        rep.note(GetThreadId(s.h), error, code, false);
    }
    read_stopped_positions(th, rep, query);
    alignas(16) CONTEXT ctx;
    if (unchecked) {
        size_t in_bytes = 0;
        for (const auto& s : th)
            if (s.has_rip && s.rip > addr && s.rip < addr + pb.len) ++in_bytes;
        *unchecked = static_cast<uint32_t>(rep.unopened + rep.unstopped + rep.no_context + in_bytes);
        // Strict callers refuse BEFORE changing bytes or any thread context.
        if (!checked_patch_allowed(rep.unopened + rep.unstopped + rep.no_context, in_bytes)) {
            rep.in_range = in_bytes;  // for the refusal's log line (nothing was moved)
            for (auto& s : th) if (s.suspended) ResumeThread(s.h);
            return;
        }
    }
    DWORD old = 0;
    if (VirtualProtect(reinterpret_cast<void*>(addr), pb.len, PAGE_EXECUTE_READWRITE, &old)) {
        std::memcpy(reinterpret_cast<void*>(addr), pb.b, pb.len);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), pb.len);
        DWORD tmp = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), pb.len, old, &tmp);
        rep.written = true;
        // A thread stopped right after the first instruction would resume in the middle of the new jump.
        for (Stopped& s : th) {
            if (!s.has_rip || s.rip <= addr || s.rip >= addr + pb.len) continue;
            ++rep.in_range;
            uintptr_t to = tramp + (s.rip - addr);  // same offset unless a relocated instruction changed the layout
            if (map)
                for (uint8_t i = 0; i < map->n; ++i)
                    if (map->from[i] == s.rip - addr) to = tramp + map->to[i];
            ctx.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(s.h, &ctx)) {
                ctx.Rip = to;
                if (SetThreadContext(s.h, &ctx)) ++rep.moved;
            }
        }
    }
    for (Stopped& s : th)
        if (s.suspended) ResumeThread(s.h);
    QueryPerformanceCounter(&t1);
    rep.stopped_ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
}

// g_mutex held. Writes the detour over the function's first bytes with the other threads stopped. False: could not (the
// caller falls back to safetyhook's enable()); nothing was written then.
bool enable_detour(Target& t, FreezeReport& rep, uint32_t* unchecked = nullptr) {
    PatchBytes pb;
    if (!make_patch(t, pb)) return false;
    IpMap map;
    const bool have_map = build_ip_map(t.hook.original_bytes(), t.hook.trampoline().data(), t.hook.trampoline().size(), map);
    const QueryThreadFn query = query_thread_fn();  // before the freeze
    std::vector<Stopped> th;
    th.reserve(512);  // the freeze must not allocate
    LARGE_INTEGER l0, l1, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&l0);
    if (!open_threads_nt(th) && !open_threads_toolhelp(th, rep.unopened, unchecked != nullptr)) { if (unchecked) *unchecked = 1; return false; }
    QueryPerformanceCounter(&l1);
    rep.list_ms = 1000.0 * static_cast<double>(l1.QuadPart - l0.QuadPart) / static_cast<double>(freq.QuadPart);
    for (const Stopped& s : th) rep.threads += s.skip ? 0 : 1;
    write_with_threads_stopped(th, t.addr, pb, have_map ? &map : nullptr, t.trampoline, rep, unchecked, query);
    for (Stopped& s : th) CloseHandle(s.h);
    return rep.written;
}

// ---------------------------------------------------------------------------------------------------------------------
// Targets

// g_mutex and code::registry()'s lock held. True when a new detour on `addr` that writes `n` bytes would overlap code a
// Kiln service protected for its engine calls (kiln.internal.hooks, ../hooks_protect_internal.h). Checked before any
// thread is stopped and before a byte is written. One kiln.log line at the 1st, 2nd, 4th, 8th, ... refusal of `owner`
// (named `who`) over one protected range.
bool protected_refusal(uintptr_t addr, size_t n, const Place& where, Kind kind, KilnOwner owner, const std::string& who) {
    auto* p = code::registry().protected_overlap_locked(addr, n);
    if (!p) return false;
    const uint64_t count = code::Registry::count_refusal_locked(*p, owner);
    if (!code::Registry::log_refusal(count)) return true;
    const State& s = S();
    const std::string by = s.env.owner_name ? s.env.owner_name(p->owner) : std::string("owner ") + std::to_string(p->owner);
    KLOG_W("hooks: %s hook on %s by %s refused, nothing written: its detour would write over code that %s protected for "
           "an engine call (%s)%s",
           kind_name(kind), where.text.c_str(), who.c_str(), by.c_str(), p->reason.c_str(),
           code::Registry::refusal_tail(count).c_str());
    return true;
}

// g_mutex held. Finds or creates the target: entry stub, head cell, the one safetyhook inline detour. *refused_quietly
// is set when the address was refused before with the same bytes (nothing allocated, nothing logged). A new target over
// protected code is refused (`kind`, `owner` and its name `who` are the request's).
Target* target_for(uintptr_t addr, const Place& where, bool* refused_quietly, uint32_t* unchecked, Kind kind,
                   KilnOwner owner, const std::string& who) {
    State& s = S();
    if (auto it = s.by_addr.find(addr); it != s.by_addr.end()) return it->second;
    // Its first byte protected: refused before anything is allocated (the detour's whole extent is checked below, once
    // safetyhook knows how many bytes it replaces).
    if (protected_refusal(addr, 1, where, kind, owner, who)) return nullptr;
    if (auto it = s.refused.find(addr); it != s.refused.end()) {
        uint8_t now[kFootprint] = {};
        const bool readable = read_guarded(addr, now, sizeof now);
        if (readable == it->second.readable && (!readable || !std::memcmp(now, it->second.bytes, sizeof now))) {
            *refused_quietly = true;
            return nullptr;
        }
        s.refused.erase(it);  // the bytes changed: try again
    }
    if (s.targets.size() >= kMaxTargets) {
        KLOG_W("hooks: no free target slot (%zu in use)", kMaxTargets);
        return nullptr;
    }
    auto t = std::make_unique<Target>();
    t->addr = addr;
    t->where = where;
    t->slot = static_cast<uint32_t>(s.targets.size());
    if (s.spare_head) {
        t->head = s.spare_head;
        t->entry_stub = s.spare_stub;
        s.spare_head = nullptr;
        s.spare_stub = nullptr;
    } else {
        t->head = alloc_cells(1);
        t->entry_stub = alloc_code(96);
    }
    if (!t->head || !t->entry_stub) {
        KLOG_E("hooks: out of stub memory");
        return nullptr;
    }
    // From here a failure gives the cell and the stub back for the next target, and (when the bytes decide it)
    // remembers the address so the same request is refused at once.
    auto fail = [&](bool remember) -> Target* {
        s.spare_head = t->head;
        s.spare_stub = t->entry_stub;
        if (remember) {
            State::Refusal r;
            r.readable = read_guarded(addr, r.bytes, sizeof r.bytes);
            s.refused[addr] = r;
        }
        return nullptr;
    };
    // install() took code::registry()'s lock before this reads the old bytes and before enable_detour stops threads: a
    // code_state call is never stopped while it holds a lock this install needs (and it never takes the chain mutex).
    // Foreign hook already there? Compare the live bytes with the exe file's (the file is never patched). A difference
    // Kiln made itself is not one: its own detours and patches are taken out by the code registry's records (a
    // call-site pair: the game's `call` at X, Kiln's detour at X + 5). Another module's patch is followed from its own
    // first instruction, never through the game's call in front of it (hooks_foreign.h).
    uint8_t live[kFootprint] = {}, file[kFootprint] = {};
    const bool have_live = read_guarded(addr, live, sizeof live);
    if (have_live && s.env.file_bytes && s.env.file_bytes(addr, file, sizeof file) &&
        std::memcmp(live, file, sizeof live) != 0) {
        const size_t first = code::registry().first_foreign_locked(addr, file, live, sizeof live);
        const foreign::Before b = foreign::before(probe(), addr, live, file, sizeof live, first);
        if (b.foreign) {
            t->before = b.dest;
            t->before_present = true;
        }
    }

    // Entry stub.
    {
        Em e(t->entry_stub);
        e.b(0x51);  // push rcx
        std::vector<uint8_t*> to_slow;
        auto jrcxz = [&] { e.b(0xE3); to_slow.push_back(e.p); e.b(0); };
        if (s.tls < 64) {
            e.b(0x65), e.b(0x48), e.b(0x8B), e.b(0x0C), e.b(0x25), e.d32(static_cast<int32_t>(0x1480 + 8 * s.tls));
            jrcxz();  // mov rcx, gs:[TlsSlots[idx]]
        } else {
            e.b(0x65), e.b(0x48), e.b(0x8B), e.b(0x0C), e.b(0x25), e.d32(0x1780);
            jrcxz();  // mov rcx, gs:[TlsExpansionSlots]
            e.b(0x48), e.b(0x8B), e.b(0x89), e.d32(static_cast<int32_t>(8 * (s.tls - 64)));
            jrcxz();  // mov rcx, [rcx + 8*(idx-64)]
        }
        uint8_t* fast = e.p;
        e.b(0x41), e.b(0x52);                                              // push r10
        e.b(0x4C), e.b(0x8B), e.b(0x54), e.b(0x24), e.b(0x10);             // mov r10, [rsp+16]  (return address)
        e.b(0x4C), e.b(0x89), e.b(0x91), e.d32(static_cast<int32_t>(8 * t->slot));  // mov [rcx+slot*8], r10
        e.b(0x41), e.b(0x5A);                                              // pop r10
        e.b(0x59);                                                         // pop rcx
        e.jmp_cell(t->head);
        uint8_t* slow = e.p;
        e.b(0x9C);                                                         // pushfq (the C++ side clobbers flags)
        e.call_cell(s.cell_slow);                                          // rcx = this thread's table
        e.b(0x9D);                                                         // popfq
        e.b(0xEB), e.b(static_cast<uint8_t>(fast - (e.p + 1)));            // jmp fast
        for (uint8_t* j : to_slow) *j = static_cast<uint8_t>(slow - (j + 1));
        flush(t->entry_stub, e.size());
    }

    // The one physical detour. Created disabled so the head cell can name the trampoline before a thread can arrive.
    auto hook = safetyhook::InlineHook::create(reinterpret_cast<void*>(addr), t->entry_stub,
                                               safetyhook::InlineHook::StartDisabled);
    if (!hook) {
        KLOG_E("hooks: safetyhook could not detour %s (error %d); later requests for it are refused while its bytes "
               "stay the same", where.text.c_str(), static_cast<int>(hook.error().type));
        // An allocation failure (no memory near the target) is not the bytes' fault: not remembered.
        return fail(hook.error().type != safetyhook::InlineHook::Error::BAD_ALLOCATION);
    }
    t->hook = std::move(*hook);
    t->trampoline = t->hook.target_address() ? t->hook.trampoline().address() : 0;
    t->head->store(t->trampoline, std::memory_order_release);
    // What the detour writes for code_state: exactly the instructions it overwrites, nop padding included (not the 5 or
    // 14 bytes the map's foreign check reads).
    PatchBytes physical;
    const bool physical_known = make_patch(*t, physical);
    const auto& saved = t->hook.original_bytes();
    // The detour writes exactly these bytes (enable_detour's patch and safetyhook's enable() alike): refused when they
    // overlap protected code. Not remembered as a refused address: the protection may go with its owner.
    if (protected_refusal(addr, saved.empty() ? kFootprint : saved.size(), where, kind, owner, who)) {
        t->hook = {};  // frees the trampoline; nothing was written
        return fail(false);
    }
    const std::vector<uint8_t> expected = physical_known
        ? std::vector<uint8_t>(physical.b, physical.b + physical.len) : std::vector<uint8_t>(saved.size());
    const auto code_token = code::registry().add_locked(addr, saved, expected, physical_known && t->trampoline);
    // An install that writes nothing (refused, or a checked install that could not check every thread) owns nothing:
    // the record goes again unless the detour was written.
    struct CodeAdmission {
        uint64_t token;
        bool committed = false;
        ~CodeAdmission() { if (!committed) code::registry().remove_locked(token); }
    } admission{code_token};
    FreezeReport rep;
    if (enable_detour(*t, rep, unchecked)) {
        KLOG_D("hooks: detour on %s written with %zu other thread(s) stopped (of %zu listed) for %.2f ms, %.2f ms to "
               "list and open them (%zu not openable, %zu moved out of the replaced bytes, %zu without a context, %zu "
               "ended, %zu not started yet)",
               where.text.c_str(), rep.stopped, rep.threads, rep.stopped_ms, rep.list_ms, rep.unopened, rep.moved,
               rep.no_context, rep.exited, rep.unstarted);
        if (rep.stopped_ms > 50)
            KLOG_W("hooks: the other threads stood still for %.1f ms while the detour on %s was written",
                   rep.stopped_ms, where.text.c_str());
        if (rep.moved)
            KLOG_I("hooks: %zu thread(s) were paused inside the first bytes of %s and were moved to the trampoline",
                   rep.moved, where.text.c_str());
        if (rep.unopened || rep.unstopped || rep.no_context)
            KLOG_W("hooks: %s: %zu thread(s) could not be opened or stopped and %zu stopped one(s) gave no context "
                   "while the detour was written; they were not checked for the replaced bytes",
                   where.text.c_str(), rep.unopened + rep.unstopped, rep.no_context);
        if (rep.moved != rep.in_range)
            KLOG_E("hooks: %zu thread(s) paused inside the first bytes of %s could not be moved; they may crash when they "
                   "run on", rep.in_range - rep.moved, where.text.c_str());
    } else {
        if (unchecked) {  // a checked installation never falls back to an unchecked patch
            if (rep.why_n)
                KLOG_W("hooks: %s: checked installation refused, nothing written: %zu thread(s) could not be checked "
                       "(%zu not opened, %zu not stopped, %zu without an id or a context; %zu ended ones not counted); the "
                       "first: thread %lu, stop error %lu, exit code %lu%s",
                       where.text.c_str(), rep.unopened + rep.unstopped + rep.no_context, rep.unopened, rep.unstopped,
                       rep.no_context, rep.exited, static_cast<unsigned long>(rep.why[0].tid),
                       static_cast<unsigned long>(rep.why[0].error), static_cast<unsigned long>(rep.why[0].exit_code),
                       rep.why[0].no_id ? " (its id could not be read)" : "");
            else if (rep.in_range || rep.no_context || rep.unopened)
                KLOG_W("hooks: %s: checked installation refused, nothing written: %zu thread(s) paused inside the bytes "
                       "to replace, %zu stopped one(s) without a context, %zu not opened",
                       where.text.c_str(), rep.in_range, rep.no_context, rep.unopened);
            else
                KLOG_W("hooks: %s: checked installation refused, nothing written: %s", where.text.c_str(),
                       *unchecked ? "the process's threads could not be listed" : "the detour's bytes could not be prepared");
            return fail(false);
        }
        // No thread list, or a trampoline of a shape we don't know: safetyhook's own way (page trap, no thread stops).
        KLOG_W("hooks: %s: could not stop the other threads; using safetyhook's enable", where.text.c_str());
        if (!t->hook.enable()) {
            KLOG_E("hooks: safetyhook could not enable the detour on %s", where.text.c_str());
            t->hook = {};  // frees the trampoline; nothing was written
            return fail(true);
        }
    }
    read_guarded(addr, t->own, sizeof t->own);
    t->own_len = t->own[0] == 0xE9 ? 5 : 14;

    Target* raw = t.release();
    s.targets.push_back(raw);
    s.by_addr[addr] = raw;
    admission.committed = true;
    return raw;
}

Link* lookup(KilnHandle h) {
    const uint64_t hi = h >> 32;
    if (hi == 0 || hi > kMaxLinks) return nullptr;
    Link* l = S().links[hi - 1].load(std::memory_order_acquire);
    return l && l->h() == h ? l : nullptr;
}

KilnHandle make_handle(uint32_t index, uint64_t seq) {
    return (static_cast<uint64_t>(index + 1) << 32) | static_cast<uint32_t>(seq);
}

// g_mutex held. One warning when 75% of the link slots are taken and one when the last is.
void note_slot_use() {
    State& s = S();
    if (!s.warned_75 && s.next_link >= kMaxLinks / 4 * 3) {
        s.warned_75 = true;
        KLOG_W("hooks: %u of %zu link slots are used (links are never freed; a revoked link's slot is taken again only by "
               "the same handler on the same target). See hooks.json \"linkSlots\"", s.next_link, kMaxLinks);
    }
    if (!s.warned_full && s.next_link >= kMaxLinks) {
        s.warned_full = true;
        KLOG_W("hooks: all %zu link slots are used: new hooks are refused until the game restarts (re-installing a "
               "revoked handler still works)", kMaxLinks);
    }
}

// Installs a link. Three cases, all published in one plan under the mutex:
//  - new: a fresh slot, stubs and cells.
//  - revived: a revoked link of this target with the same kind, handler, user data, argument count, owner and label
//    takes its slot again (a new handle; order fields from this call). Why a call still in flight through the old
//    incarnation stays correct: it is inside the same stubs and the same handler (fn and user are what made it a
//    match), and whatever it continues through (a raw link's continuation `jmp [next]`, a structured link's
//    run_rest -> cont, a mid link's continuation pushed from the same cell) reads the link's one next cell when it gets
//    there, which names the next link of the current chain. Structured and mid dispatch read `live` on entry: a
//    thread that reached the adapter while the link was dead forwards, one that reaches it after the revival runs the
//    handler, as for any link added while threads run. The fields dispatch reads (kind, fn, user, arg_count, slot,
//    target, entry, cont, next, label, owner name) are identical by the match and never written; only handle (atomic),
//    priority, before/after, seq and warned (read under the mutex only) change.
//  - a raw link whose handler already has a live raw link on this target replaces it: a raw handler reads one
//    continuation variable, so two live links with one handler always loop or run it twice (RawHook::install on a
//    live hook, `g = RawHook::create(...)`). The old link leaves the plan in the same publish, and its cell follows
//    the new link's (plan_chain), so a call that already ran the handler as the old link goes on after the new link's
//    place: no recursion, no second run. If the old and new links are otherwise equal, the old one is simply kept
//    (revived in place).
std::atomic<EntryCheck> g_entry_check{nullptr};
std::atomic<EntryCheck> g_site_check{nullptr};
std::string& entry_refusal_text() {
    static thread_local std::string text;
    return text;
}

// The host's entry check (set_entry_check) on an entry link inside the exe, and its site check (set_site_check) on a
// mid link there. False: refused, nothing may be written; the reason is the thread's and is logged once per address.
bool entry_allowed(Kind kind, KilnOwner owner, uintptr_t addr, const Order& order) {
    State& s = S();
    if (addr < s.env.image_lo || addr >= s.env.image_hi) return true;
    const EntryCheck check = (kind == Kind::Mid ? g_site_check : g_entry_check).load(std::memory_order_acquire);
    if (!check) return true;
    std::string why;
    if (check(owner, addr, &why)) return true;
    if (why.empty()) why = kind == Kind::Mid ? "the mid-link site contract does not hold" : "not where a function starts";
    entry_refusal_text() = why;
    static std::mutex m;
    static std::set<uintptr_t> logged;
    bool first = false;
    {
        std::lock_guard lock(m);
        first = logged.size() < kMaxTargets * 4 && logged.insert(addr).second;
    }
    if (first) {
        const std::string owner_name =
            s.env.owner_name ? s.env.owner_name(owner) : std::string("owner ") + std::to_string(owner);
        const std::string label = !order.label.empty() ? order.label : s.env.symbol_at ? s.env.symbol_at(addr) : std::string();
        KLOG_W("hooks: %s hook \"%s\" by %s on rva 0x%llx refused, nothing written: %s", kind_name(kind), label.c_str(),
               owner_name.c_str(), static_cast<unsigned long long>(addr - s.env.image_lo), why.c_str());
    }
    return false;
}

KilnResult install(Kind kind, KilnOwner owner, uintptr_t addr, const Order& order, void* fn, void* user,
                   uint32_t arg_count, void** original, KilnHandle* out, uint32_t* unchecked = nullptr,
                   uint32_t sret_size = 0) {
    State& s = S();
    entry_refusal_text().clear();
    if (!fn || !addr) return KILN_ERR_INVALID_ARGUMENT;
    if (!s.ready) return KILN_ERR_UNAVAILABLE;
    // A revoked owner installs nothing (bugs-1206: a thread of a stopped Greeneye generation, say). Asked here so the
    // refusal says why, and again under the mutex below, where it decides.
    const auto alive = [&] { return !s.env.owner_alive || s.env.owner_alive(owner); };
    if (!alive()) return KILN_ERR_REVOKED;
    if (!entry_allowed(kind, owner, addr, order)) return KILN_ERR_UNAVAILABLE;  // before the mutex: the host takes locks
    const Place where = place_of(addr);  // before the mutex (see Place)
    std::lock_guard lock(s.mutex);
    if (!alive()) return KILN_ERR_REVOKED;  // under the mutex revoke_owner takes: no link outlives its owner's revoke
    auto code_guard = code::registry().lock();
    const bool had_target = s.by_addr.count(addr) != 0;
    if (!had_target && s.next_link >= kMaxLinks) return KILN_ERR_UNAVAILABLE;  // a new target has nothing to revive
    const std::string owner_name =
        s.env.owner_name ? s.env.owner_name(owner) : std::string("owner ") + std::to_string(owner);
    bool quiet = false;
    Target* t = target_for(addr, where, &quiet, unchecked, kind, owner, owner_name);
    if (!t) return KILN_ERR_UNAVAILABLE;
    normalize(*t);
    std::string label = order.label;
    if (label.empty()) {
        const std::string& sym = target_symbol(*t);
        label = sym.empty() ? owner_name + "@" + t->where.short_text : sym;
    }
    auto same = [&](const Link* x) {
        return x->kind == kind && x->fn == fn && x->user == user && x->arg_count == arg_count && x->sret_size == sret_size && x->owner == owner &&
               x->label == label;
    };
    Link* replaced = nullptr;
    if (kind == Kind::Raw)
        for (Link* x : t->order)
            if (x->kind == Kind::Raw && x->fn == fn) {
                replaced = x;
                break;
            }
    Link* link = nullptr;
    if (replaced && same(replaced)) {
        link = replaced;  // kept: re-ordered and given a new handle
        replaced = nullptr;
    }
    for (size_t i = 0; i < t->dead.size() && !link; ++i)
        if (same(t->dead[i])) link = t->dead[i];
    const bool fresh = link == nullptr;
    const bool kept = !fresh && link->live.load(std::memory_order_acquire);
    uint32_t index = 0;
    uint8_t* stub = nullptr;
    std::atomic<uintptr_t>* cells = nullptr;
    std::unique_ptr<Link> made;
    if (fresh) {
        if (s.next_link >= kMaxLinks) {
            KLOG_D("hooks: no free link slot for \"%s\"", label.c_str());
            return KILN_ERR_UNAVAILABLE;
        }
        cells = alloc_cells(2);  // [0] = next, [1] = self (the mid stub pushes it)
        stub = alloc_code(48);
        if (!cells || !stub) {
            KLOG_E("hooks: out of stub memory");
            return KILN_ERR_UNAVAILABLE;
        }
        made = std::make_unique<Link>();
        made->owner = owner;
        made->owner_name = owner_name;
        made->owner_key = norm_owner(owner_name);
        made->label = label;
        made->kind = kind;
        made->target = t;
        made->slot = t->slot;
        made->fn = fn;
        made->user = user;
        made->arg_count = arg_count;
        made->sret_size = sret_size;
        if (kind != Kind::Raw) {
            auto& account = t->handler_accounts[owner];
            if (!account) {
                auto next = std::make_unique<HandlerAccount>();
                next->target = t;
                next->mod = owner_name;
                next->hook = label;
                account = std::move(next);
                const size_t n = s.timing_count.load(std::memory_order_relaxed);
                s.timing_accounts[n] = account.get();
                s.timing_count.store(n + 1, std::memory_order_release);
            }
            made->handler_time = &account->counter;
        }
        index = s.next_link;
    }
    // ---- from here nothing fails before the publish ----
    const uint64_t seq = s.next_seq++;
    KilnHandle old_handle = 0;
    if (replaced) {
        old_handle = replaced->h();
        replaced->live.store(false, std::memory_order_release);
        retire(*t, replaced);
    }
    if (fresh) {
        made->seq = seq;
        made->handle.store(make_handle(index, seq), std::memory_order_relaxed);
        made->next = &cells[0];
        // The cell is never 0 (the real function until the plan below fills in the right entry).
        cells[0].store(t->trampoline, std::memory_order_relaxed);
        cells[1].store(reinterpret_cast<uintptr_t>(made.get()), std::memory_order_relaxed);
        Em e(stub);
        if (kind == Kind::Raw) {
            made->entry = static_cast<uint8_t*>(fn);
            e.jmp_cell(made->next);  // continuation
            made->cont = stub;
        } else if (kind == Kind::Mid) {
            made->entry = stub;
            e.push_cell(made->next);  // ctx.rip: the continuation
            e.push_cell(&cells[1]);   // the Link* (kiln_hk_mid moves it out; the slot becomes ctx.trampoline_rsp)
            e.jmp_cell(s.cell_mid);
        } else {  // structured, v1, typed
            made->entry = stub;  // adapter
            e.b(0x49), e.b(0xBB), e.q(reinterpret_cast<uint64_t>(made.get()));  // mov r11, Link
            e.jmp_cell(kind == Kind::Typed ? s.cell_typed : s.cell_structured);
            uint8_t* cont = stub + ((e.size() + 15) & ~size_t{15});
            Em c(cont);
            c.jmp_cell(made->next);
            made->cont = cont;
        }
        flush(stub, 48);
        link = made.release();
        t->order.push_back(link);
    } else {
        if (!kept) {
            t->dead.erase(std::find(t->dead.begin(), t->dead.end(), link));
            t->order.push_back(link);
        }
        old_handle = kept ? link->h() : old_handle;
        link->seq = seq;
        link->priority = order.priority;
        link->newest_first = order.newest_first;
        link->before = order.before;
        link->after = order.after;
        link->warned.clear();
        link->anchor = nullptr;
    }
    if (fresh) {
        link->before = order.before;
        link->after = order.after;
        link->priority = order.priority;
        link->newest_first = order.newest_first;
    }
    t->label_cache.clear();
    // Place the link on paper first. `*original` is the continuation of the handler and may be shared with a link this
    // install replaced or revived (RawHook installed again in place, or after a revoke): a thread still inside that
    // link's handler jumps through this link's cell the moment the variable changes, before the cells are published.
    // So the cell gets the entry the link will really lead to (the link after it in the new chain, else the real
    // function) first, then `*original`, then the chain itself. That entry is never the handler again: the plan holds
    // one live raw link per handler and the replaced one is out of it, so the thread goes on after this link's place.
    // A revived structured/mid link is live from here: a thread still inside its adapter from the old incarnation runs
    // the handler and continues through its cell, which names a valid entry at every moment.
    if (!fresh && !kept) link->live.store(true, std::memory_order_release);
    Plan plan = plan_chain(*t);
    link->next->store(plan.next_of(link), std::memory_order_release);
    if (original && kind == Kind::Raw) *original = link->cont;
    if (!fresh) link->handle.store(make_handle(static_cast<uint32_t>((link->h() >> 32) - 1), seq), std::memory_order_relaxed);
    if (fresh) {
        s.links[index].store(link, std::memory_order_release);
        ++s.next_link;
        note_slot_use();
    }
    apply_plan(*t, plan);
    if (out) *out = link->h();
    const char* how = fresh ? "" : kept ? ", kept in place" : ", revived";
    if (old_handle)
        KLOG_I("hooks: %s link \"%s\" on %s prio %d (handle %llu, owner %s, %zu on target%s, replaces handle %llu)",
               kind_name(kind), link->label.c_str(), t->where.text.c_str(), link->priority,
               static_cast<unsigned long long>(link->h()), link->owner_name.c_str(), t->order.size(), how,
               static_cast<unsigned long long>(old_handle));
    else
        KLOG_I("hooks: %s link \"%s\" on %s prio %d (handle %llu, owner %s, %zu on target%s%s)", kind_name(kind),
               link->label.c_str(), t->where.text.c_str(), link->priority, static_cast<unsigned long long>(link->h()),
               link->owner_name.c_str(), t->order.size(), had_target ? "" : ", new detour", how);
    if (!had_target && t->before_present) {
        if (!t->before.module.empty() || t->before.address)
            KLOG_I("hooks: %s chained over %s", links_text(*t).c_str(), dest_text(t->before).c_str());
        else
            KLOG_I("hooks: %s: the bytes at %s differ from the exe file's (patched in place by someone else)",
                   links_text(*t).c_str(), t->where.text.c_str());
    }
    notify_changed();
    return KILN_OK;
}

}  // namespace

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Raw: return "raw";
        case Kind::Structured: return "structured";
        case Kind::V1: return "v1";
        case Kind::Mid: return "mid";
        case Kind::Typed: return "typed";
    }
    return "?";
}

// Same calibration technique as kiln.creatures' job timer: sample RDTSC against QPC once over at least 10 ms.
// Those services' calibrations live in their own DLLs; core cannot use their private state. QPF alone cannot convert
// RDTSC deltas (Windows commonly reports 10 MHz for QPC, independently of the CPU's invariant TSC frequency).
double calibrate_handler_ticks() {
    LARGE_INTEGER freq{}, begin{}, end{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0 || !QueryPerformanceCounter(&begin)) return 0;
    const uint64_t start = __rdtsc();
    do {
        if (!QueryPerformanceCounter(&end)) return 0;
    } while (end.QuadPart - begin.QuadPart < std::max<LONGLONG>(1, freq.QuadPart / 100));
    const uint64_t ticks = __rdtsc() - start;
    return ticks ? (static_cast<double>(end.QuadPart - begin.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart)) /
                       static_cast<double>(ticks) : 0;
}

bool init(const Env& env) {
    State& s = S();
    if (s.ready) return true;
    s.env = env;
    s.tls = TlsAlloc();
    if (s.tls == TLS_OUT_OF_INDEXES) {
        KLOG_E("hooks: no thread-local slot for the caller table; the v2 registry is unavailable");
        return false;
    }
    if (!arena_init()) {
        KLOG_E("hooks: cannot reserve stub memory");
        return false;
    }
    s.cell_slow = alloc_cells(1, reinterpret_cast<uintptr_t>(&kiln_hk_slow));
    s.cell_structured = alloc_cells(1, reinterpret_cast<uintptr_t>(&kiln_hk_structured));
    s.cell_mid = alloc_cells(1, reinterpret_cast<uintptr_t>(&kiln_hk_mid));
    s.cell_typed = alloc_cells(1, reinterpret_cast<uintptr_t>(&kiln_hk_typed));
    if (!s.cell_slow || !s.cell_structured || !s.cell_mid || !s.cell_typed) return false;
    s.handler_ms_per_tick = calibrate_handler_ticks();
    s.ready = true;
    return true;
}

bool ready() { return S().ready; }

void set_entry_check(EntryCheck check) { g_entry_check.store(check, std::memory_order_release); }
void set_site_check(EntryCheck check) { g_site_check.store(check, std::memory_order_release); }
const std::string& entry_refusal() { return entry_refusal_text(); }

void timing_snapshot(timing::Snapshot& out) {
    State& s = S();
    const size_t count = s.timing_count.load(std::memory_order_acquire);
    timing::snapshot(out, count, [&](size_t i) { return s.timing_accounts[i]->counter.read(); });
}

std::vector<timing::SlowHook> slow_handlers(const timing::Snapshot& before, float step_ms) {
    if (!(step_ms > timing::kSlowStepMs)) return {};  // no lock, names or sorting on a normal step
    timing::Snapshot end;
    timing_snapshot(end);  // close the interval before any metadata lookup, lock wait or sorting
    State& s = S();
    std::lock_guard lock(s.mutex);  // target_symbol can refresh the registry's string caches
    return timing::slow_hooks(step_ms, before, end.size(),
        [&](size_t i) { return end[i]; },
        [&](size_t i) {
            const auto& a = *s.timing_accounts[i];
            const std::string& symbol = target_symbol(*a.target);
            return timing::Identity{a.target->slot, symbol.empty() ? a.hook : symbol, a.mod};
        }, s.handler_ms_per_tick);
}

KilnResult install_raw(KilnOwner owner, uintptr_t target, const Order& order, void* fn, void** original,
                       KilnHandle* out) {
    return install(Kind::Raw, owner, target, order, fn, nullptr, 0, original, out);
}
KilnResult install_structured(KilnOwner owner, uintptr_t target, const Order& order, uint32_t arg_count,
                              KilnDetourFn2 fn, void* user, KilnHandle* out) {
    if (arg_count > 12) return KILN_ERR_INVALID_ARGUMENT;
    return install(Kind::Structured, owner, target, order, reinterpret_cast<void*>(fn), user, arg_count, nullptr, out);
}
KilnResult install_v1(KilnOwner owner, uintptr_t target, int32_t priority, KilnDetourFn fn, void* user,
                      KilnHandle* out) {
    Order o;
    o.priority = priority;
    return install(Kind::V1, owner, target, o, reinterpret_cast<void*>(fn), user, 4, nullptr, out);
}
KilnResult install_mid(KilnOwner owner, uintptr_t target, const Order& order, KilnMidFn fn, void* user,
                       KilnHandle* out, uint32_t* unchecked) {
    if (unchecked) *unchecked = 0;
    return install(Kind::Mid, owner, target, order, reinterpret_cast<void*>(fn), user, 0, nullptr, out, unchecked);
}

KilnResult install_typed(KilnOwner owner, uintptr_t target, const Order& order, uint32_t nstack, KilnTypedFn fn,
                         void* user, KilnHandle* out, uint32_t sret_size, uint32_t* unchecked) {
    if (unchecked) *unchecked = 0;
    if (nstack + 4 > KILN_SIG_MAX_ARGS) return KILN_ERR_INVALID_ARGUMENT;
    return install(Kind::Typed, owner, target, order, reinterpret_cast<void*>(fn), user, nstack, nullptr, out, unchecked,
                   sret_size);
}

// ---------------------------------------------------------------------------------------------------------------------
// Structured dispatch

namespace {

using Fn12 = uintptr_t(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                    uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

struct Frame {
    uint32_t magic = kFrameMagic;
    Link* link = nullptr;
    uintptr_t args[12] = {};
    uintptr_t caller = 0;
    bool in_original = false;  // read by the SEH filter: a fault inside the rest of the chain is not this handler's
    bool called = false;
    uintptr_t original_ret = 0;
};

uintptr_t run_rest(Frame* f) {
    HandlerPause pause;
    f->in_original = true;
    f->called = true;
    const uintptr_t* a = f->args;
    const uintptr_t r = reinterpret_cast<Fn12>(f->link->cont)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8],
                                                              a[9], a[10], a[11]);
    f->in_original = false;
    f->original_ret = r;
    return r;
}

}  // namespace
}  // namespace kiln::hooks::chain

extern "C" uintptr_t kiln_hk_structured_dispatch(const uintptr_t* regs, const uintptr_t* stack, void* lp) {
    using namespace kiln::hooks::chain;
    auto* link = static_cast<Link*>(lp);
    Frame f;
    f.link = link;
    for (int i = 0; i < 4; ++i) f.args[i] = regs[i];
    for (int i = 0; i < 8; ++i) f.args[4 + i] = stack[i];
    if (!link->live.load(std::memory_order_acquire)) return run_rest(&f);  // revoked or disabled: just forward
    if (Block* b = current_block()) {
        f.caller = b->caller[link->slot];
        // this thread's own count (no read-modify-write on a shared line)
        b->detour_calls.store(b->detour_calls.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
    uintptr_t ret = 0;
    unsigned long code = 0;
    bool ok;
    if (link->kind == Kind::V1) {
        KilnHookCall c{};
        c.size = sizeof c;
        c.arg_count = 4;
        c.hook = link->h();
        for (int i = 0; i < 4; ++i) c.args[i] = f.args[i];
        c.reserved = &f;
        HandlerTimer timer(*link->handler_time);
        ok = kiln::hooks::seh::call_detour(reinterpret_cast<KilnDetourFn>(link->fn), &c, link->user, &ret, &code,
                                           &f.in_original);
    } else {
        KilnHookCall2 c{};
        c.size = sizeof c;
        c.arg_count = link->arg_count;
        c.hook = link->h();
        for (int i = 0; i < 12; ++i) c.args[i] = f.args[i];
        c.caller = f.caller;
        c.reserved = &f;
        HandlerTimer timer(*link->handler_time);
        ok = kiln::hooks::seh::call_detour2(reinterpret_cast<KilnDetourFn2>(link->fn), &c, link->user, &ret, &code,
                                            &f.in_original);
    }
    if (ok) return ret;
    link->live.store(false, std::memory_order_release);
    link->target->dirty.store(true, std::memory_order_release);
    kiln::hooks::code::registry().note_chain_fault();
    KLOG_E("hooks: %s link \"%s\" (handle %llu, owner %s) faulted (0x%08lx) and was disabled",
           kind_name(link->kind), link->label.c_str(), static_cast<unsigned long long>(link->h()),
           link->owner_name.c_str(), code);
    if (S().env.changed) S().env.changed();
    return f.called ? f.original_ret : run_rest(&f);
}

// ---------------------------------------------------------------------------------------------------------------------
// Typed dispatch (dev.28). The frame is kiln_hk_typed's, on this thread's stack; TypedState lives next to it for the
// length of the handler. Nothing here allocates or locks.
namespace kiln::hooks::chain {
namespace {

struct TypedState : TypedResult {
    uint32_t magic = kTypedMagic;
    Link* link = nullptr;
    bool in_original = false;

};

void typed_rest(KilnCallFrame* frame, TypedState* st) {
    HandlerPause pause;
    st->original(*frame, [&] {
        st->in_original = true;
        kiln_hk_call_frame(st->link->cont, frame, st->link->arg_count);
        st->in_original = false;
    });
}

}  // namespace

KilnResult call_original_frame(KilnCallFrame* frame) {
    if (!frame || !frame->reserved) return KILN_ERR_INVALID_ARGUMENT;
    auto* st = reinterpret_cast<TypedState*>(frame->reserved);
    if (st->magic != kTypedMagic) return KILN_ERR_INVALID_ARGUMENT;
    if (!st->called) typed_rest(frame, st);
    return KILN_OK;
}

}  // namespace kiln::hooks::chain

extern "C" void kiln_hk_typed_dispatch(KilnCallFrame* frame, void* lp) {
    using namespace kiln::hooks::chain;
    auto* link = static_cast<Link*>(lp);
    TypedState st;
    st.link = link;
    try {
        st.prepare(link->sret_size ? reinterpret_cast<void*>(frame->gpr[0]) : nullptr, link->sret_size);
    } catch (...) { // allocation failed before any handler ran: pass straight through, with no snapshot needed
        HandlerPause pause;  // this may be a nested dispatch: do not charge the original to its enclosing handler
        kiln_hk_call_frame(link->cont, frame, link->arg_count);
        return;
    }
    if (!link->live.load(std::memory_order_acquire)) {  // revoked or disabled: just forward
        typed_rest(frame, &st);
        return;
    }
    if (Block* b = current_block())  // this thread's own count (no read-modify-write on a shared line)
        b->detour_calls.store(b->detour_calls.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    frame->slot = link->h();
    frame->reserved = reinterpret_cast<uint64_t>(&st);
    uintptr_t verdict = KILN_TYPED_CONTINUE;
    unsigned long code = 0;
    bool ok;
    {
        HandlerTimer timer(*link->handler_time);
        ok = kiln::hooks::seh::call_typed(reinterpret_cast<KilnTypedFn>(link->fn), frame, link->user, &verdict,
                                         &code, &st.in_original);
    }
    frame->reserved = 0;  // the state dies with this function: a frame pointer kept by the handler finds nothing
    if (!ok) {
        link->live.store(false, std::memory_order_release);
        link->target->dirty.store(true, std::memory_order_release);
        kiln::hooks::code::registry().note_chain_fault();
        KLOG_E("hooks: typed link \"%s\" (handle %llu, owner %s) faulted (0x%08lx) and was disabled",
               link->label.c_str(), static_cast<unsigned long long>(link->h()), link->owner_name.c_str(), code);
        if (S().env.changed) S().env.changed();
        if (st.called) {  // the original ran once: the caller gets what it returned, whatever the handler wrote since
            st.restore(*frame);
            return;
        }
        verdict = KILN_TYPED_CONTINUE;  // a handler that faulted decides nothing: the original runs
    }
    if (!st.called && verdict != KILN_TYPED_SKIP) typed_rest(frame, &st);
}

extern "C" void kiln_hk_mid_dispatch(void* ctx, void* lp) {
    using namespace kiln::hooks::chain;
    auto* regs = static_cast<KilnRegisters*>(ctx);
    auto* link = static_cast<Link*>(lp);  // kiln_hk_mid took it from the stub's slot before that became trampoline_rsp
    if (!link->live.load(std::memory_order_acquire)) return;
    if (Block* b = current_block())  // this thread's own count (no read-modify-write on a shared line)
        b->mid_calls.store(b->mid_calls.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    unsigned long code = 0;
    bool ok;
    {
        HandlerTimer timer(*link->handler_time);
        ok = kiln::hooks::seh::call_mid(reinterpret_cast<KilnMidFn>(link->fn), regs, link->user, &code);
    }
    if (!ok) {
        link->live.store(false, std::memory_order_release);
        link->target->dirty.store(true, std::memory_order_release);
        kiln::hooks::code::registry().note_chain_fault();
        KLOG_E("hooks: mid link \"%s\" (handle %llu, owner %s) faulted (0x%08lx) and was disabled",
               link->label.c_str(), static_cast<unsigned long long>(link->h()), link->owner_name.c_str(), code);
        if (S().env.changed) S().env.changed();
    }
}

namespace kiln::hooks::chain {

uintptr_t call_original2(KilnHookCall2* call) {
    if (!call || !call->reserved) return 0;
    auto* f = static_cast<Frame*>(call->reserved);
    if (f->magic != kFrameMagic) return 0;
    std::memcpy(f->args, call->args, sizeof f->args);
    return run_rest(f);
}

uintptr_t call_original_v1(KilnHookCall* call) {
    if (!call || !call->reserved) return 0;
    auto* f = static_cast<Frame*>(call->reserved);
    if (f->magic != kFrameMagic) return 0;
    for (int i = 0; i < 4; ++i) f->args[i] = call->args[i];
    return run_rest(f);
}

uintptr_t caller_of(KilnHandle h) {
    Link* l = lookup(h);
    if (!l) return 0;
    Block* b = current_block();
    return b ? b->caller[l->slot] : 0;
}

bool is_link_handle(KilnHandle h) { return lookup(h) != nullptr; }

KilnResult revoke(KilnHandle h) {
    State& s = S();
    Link* l = lookup(h);
    if (!l) return KILN_ERR_NOT_FOUND;
    std::lock_guard lock(s.mutex);
    auto code_guard = code::registry().lock();
    if (l->h() != h) return KILN_ERR_NOT_FOUND;  // revived meanwhile under a new handle
    if (!l->live.exchange(false, std::memory_order_acq_rel)) return KILN_ERR_NOT_FOUND;
    rebuild(*l->target);
    KLOG_D("hooks: revoked %s link \"%s\" on %s (handle %llu)", kind_name(l->kind), l->label.c_str(),
           l->target->where.text.c_str(), static_cast<unsigned long long>(h));
    notify_changed();
    return KILN_OK;
}

size_t revoke_owner(KilnOwner owner) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    auto code_guard = code::registry().lock();
    size_t removed = 0;
    for (Target* t : s.targets) {
        bool any = false;
        for (Link* l : t->order)  // live links only (a faulted one is retired by the rebuild either way)
            if (l->owner == owner && l->live.exchange(false, std::memory_order_acq_rel)) any = true, ++removed;
        if (any) rebuild(*t);
    }
    if (removed) notify_changed();
    return removed;
}

Stats stats() {
    State& s = S();
    Stats r;
    std::lock_guard lock(s.mutex);
    r.targets = static_cast<uint32_t>(s.targets.size());
    for (Target* t : s.targets) {
        bool detour = false, mid = false;
        for (Link* l : t->order) {
            if (!l->live.load()) continue;
            ++r.links;
            if (l->kind == Kind::Mid) mid = true;
            else detour = true;
            if (l->kind == Kind::Raw) ++r.raw_links;
        }
        r.detour_targets += detour;
        r.mid_targets += mid;
        if (t->before_present) (t->before.own ? r.own_before : r.foreign_before)++;
        if (t->over_present) (t->over.own ? r.own_over : r.foreign_over)++;
    }
    r.links_used = s.next_link;
    r.links_cap = static_cast<uint32_t>(kMaxLinks);
    r.targets_cap = static_cast<uint32_t>(kMaxTargets);
    AcquireSRWLockShared(&s.block_lock);
    for (size_t i = 0; i < s.block_count; ++i) {
        r.detour_calls += s.blocks[i]->detour_calls.load(std::memory_order_relaxed);
        r.mid_calls += s.blocks[i]->mid_calls.load(std::memory_order_relaxed);
    }
    ReleaseSRWLockShared(&s.block_lock);
    r.detour_calls += s.overflow.detour_calls.load(std::memory_order_relaxed);
    r.mid_calls += s.overflow.mid_calls.load(std::memory_order_relaxed);
    return r;
}

void note_world_checked() { S().world_checked.store(true, std::memory_order_release); }

void sweep() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    auto code_guard = code::registry().lock();
    for (Target* t : s.targets)
        if (t->dirty.exchange(false, std::memory_order_acq_rel)) rebuild(*t);
}

size_t check_foreign() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    size_t over = 0;
    bool changed = false;
    for (Target* t : s.targets) {
        uint8_t now[kFootprint] = {};
        if (!read_guarded(t->addr, now, sizeof now)) continue;
        const bool differs = std::memcmp(now, t->own, t->own_len) != 0;
        if (differs && !t->over_present) {
            t->over = analyze(t->addr, now);
            t->over_present = true;
            changed = true;
            if (t->over.own)
                KLOG_I("hooks: %s (a Kiln module) also hooks %s and sits in front of the registry's detour; both run",
                       dest_text(t->over).c_str(), links_text(*t).c_str());
            // The entry jump identifies the foreign detour, not its continuation. A trampoline created
            // before Kiln patched the entry can contain the original prologue and bypass every Kiln link.
            else if (!t->over.module.empty())
                KLOG_W("hooks: %s hooked over Kiln's %s (reachability is unknown: their trampoline may bypass Kiln)",
                       dest_text(t->over).c_str(), links_text(*t).c_str());
            else
                KLOG_W("hooks: something patched over Kiln's %s at %s (%s)", links_text(*t).c_str(),
                       t->where.text.c_str(), dest_text(t->over).c_str());
        } else if (!differs && t->over_present) {
            t->over_present = false;
            t->over = {};
            changed = true;
            KLOG_I("hooks: Kiln's detour on %s is no longer hooked over", links_text(*t).c_str());
        }
        over += t->over_present && !t->over.own;
    }
    if (changed) notify_changed();
    return over;
}

// ---------------------------------------------------------------------------------------------------------------------
// The hook map

void add_map_extension(MapExtension fn) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.extensions.push_back(fn);
}

std::vector<TargetInfo> targets() {
    State& s = S();
    std::vector<TargetInfo> out;
    std::lock_guard lock(s.mutex);
    for (Target* t : s.targets) {
        TargetInfo ti;
        ti.address = t->addr;
        ti.rva = t->where.module.empty() ? rva_of(t->addr) : 0;
        ti.module = t->where.module;
        ti.offset = t->where.offset;
        ti.path = t->where.path;
        ti.symbol = target_symbol(*t);
        ti.label = target_label(*t);
        for (Link* l : t->order)
            if (l->live.load(std::memory_order_acquire))
                ti.links.push_back({l->owner_name, l->label, l->kind, l->priority});
        ti.has_before = t->before_present;
        ti.before = t->before;
        ti.has_over = t->over_present;
        ti.over = t->over;
        out.push_back(std::move(ti));
    }
    return out;
}

std::string map_text(const std::vector<ForeignSym>& foreign, const char* phase) {
    State& s = S();
    json doc;
    doc["format"] = 1;
    doc["kiln"] = std::string(kVersion);
    doc["phase"] = phase ? phase : "";
    doc["worldChecked"] = s.world_checked.load(std::memory_order_acquire);
    doc["generated"] = utc_now();
    {
        std::lock_guard lock(s.mutex);
        json slots;
        slots["used"] = s.next_link;
        slots["cap"] = kMaxLinks;
        doc["linkSlots"] = std::move(slots);
    }
    json jts = json::array();
    for (const TargetInfo& t : targets()) {
        json jt;
        if (t.module.empty()) {
            jt["rva"] = hex(t.rva);
        } else {  // a target inside another module (open_module): where it is in that module
            jt["rva"] = nullptr;
            jt["module"] = t.module;
            jt["offset"] = hex(t.offset);
            jt["path"] = t.path;
        }
        jt["symbol"] = t.symbol.empty() ? json(nullptr) : json(t.symbol);
        jt["label"] = t.label;
        json links = json::array();
        for (const auto& l : t.links) {
            json jl;
            jl["owner"] = l.owner;
            jl["kind"] = kind_name(l.kind);
            jl["priority"] = l.priority;
            jl["label"] = l.label;
            links.push_back(std::move(jl));
        }
        jt["links"] = std::move(links);
        jt["foreignBefore"] = t.has_before ? dest_json(t.before) : json(nullptr);
        jt["foreignOver"] = t.has_over ? dest_json(t.over) : json(nullptr);
        jts.push_back(std::move(jt));
    }
    doc["targets"] = std::move(jts);
    json fs = json::array();
    for (const ForeignSym& f : foreign) {
        json row;
        row["symbol"] = f.symbol;
        row["rva"] = hex(f.rva);
        const json jf = dest_json(f.dest);
        for (auto it = jf.begin(); it != jf.end(); ++it) row[it.key()] = it.value();
        fs.push_back(std::move(row));
    }
    doc["foreign"] = std::move(fs);
    std::vector<MapExtension> ext;
    {
        std::lock_guard lock(s.mutex);
        ext = s.extensions;
    }
    for (MapExtension fn : ext) {
        // An extension's error (a json type error, bad_alloc) costs its section, never the map or the caller's thread.
        try {
            fn(&doc, phase);
        } catch (const std::exception& e) {
            static std::atomic<bool> once{false};
            if (!once.exchange(true)) KLOG_W("hooks: a hook-map extension failed (%s); its section is left out", e.what());
        } catch (...) {
            static std::atomic<bool> once{false};
            if (!once.exchange(true)) KLOG_W("hooks: a hook-map extension failed; its section is left out");
        }
    }
    return doc.dump(2, ' ', false, json::error_handler_t::replace) + "\n";  // never throw on a bad label
}

// ---------------------------------------------------------------------------------------------------------------------
// Introspection for the test and the map

size_t link_count() { return S().next_link; }
size_t code_bytes_used() { return S().arena.code_used; }

void refresh_symbols() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    ++s.symbol_gen;
}

size_t thread_tables() {
    State& s = S();
    AcquireSRWLockShared(&s.block_lock);
    const size_t n = s.block_count;
    ReleaseSRWLockShared(&s.block_lock);
    return n;
}

bool link_info(KilnHandle h, LinkInfo* out) {
    Link* l = lookup(h);
    if (!l) return false;
    if (out) {
        out->live = l->live.load();
        out->kind = l->kind;
        out->entry = reinterpret_cast<uintptr_t>(l->entry);
        out->cont = reinterpret_cast<uintptr_t>(l->cont);
        out->target = l->target->addr;
        out->owner = l->owner_name;
        out->label = l->label;
        out->priority = l->priority;
    }
    return true;
}

std::vector<KilnHandle> chain_of(uintptr_t target) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    std::vector<KilnHandle> out;
    auto it = s.by_addr.find(target);
    if (it == s.by_addr.end()) return out;
    for (Link* l : it->second->order)
        if (l->live.load()) out.push_back(l->h());
    return out;
}

}  // namespace kiln::hooks::chain
