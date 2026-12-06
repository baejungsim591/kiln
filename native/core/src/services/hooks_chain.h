// SPDX-License-Identifier: MIT
// kiln.hooks v2 registry engine: one physical detour per target for every kind of Kiln handler.
//
// This header is internal to kiln-core (the service in hooks.cpp is its only client). hooks_chain.cpp holds the engine,
// hooks_chain_asm.cpp the static machine code it jumps through; the test native/core/tests/hooks_v2_test.cpp builds
// both with a few stubs and runs them under Wine.
//
// Shape of a target (see docs/kiln/services/hooks.md for the user-facing description):
//
//   game call -> [inline hook at the target] -> entry stub -> head cell -> link 1 entry -> ... -> real function
//
//  - The entry stub records the game's return address in a per-thread table (caller()), preserving every register
//    and the flags, then jumps through the head cell.
//  - Every link owns a "next cell" holding the entry of the link after it (or the safetyhook trampoline of the real
//    function when it is the last live one). A raw link's continuation is a 6-byte `jmp [next cell]`; a structured
//    link reaches its continuation from C++; a mid link captures a register context (safetyhook's Context64 layout and
//    trampoline_rsp rules) and continues through the cell.
//  - Adding, ordering and revoking links only rewrites 8-byte cells (atomic on x64). Links, stubs and cells are never
//    freed: a revoked link's continuation keeps forwarding to the next live link, so stale callers stay safe. A
//    revoked link leaves the chain order (map, stats and lookups walk live links only); installing the same handler
//    again on the same target (same kind, user data, owner and label) revives it in its old slot.
//  - A target holds at most one live raw link per handler function: installing it again replaces the earlier link.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "services/kiln_hooks.h"
#include "hooks_foreign.h"
#include "hooks_timing.h"

namespace kiln::hooks::chain {

enum class Kind : uint8_t { Raw, Structured, V1, Mid, Typed };
const char* kind_name(Kind k);  // "raw" | "structured" | "v1" | "mid" | "typed"

constexpr size_t kMaxTargets = 512;      // distinct hooked addresses (one caller-table slot each)
constexpr size_t kMaxLinks = 1u << 16;   // link slots ever taken (stubs are never freed; revivals reuse a slot)

struct Order {
    int32_t priority = 0;
    bool newest_first = false;  // KILN_HOOK_NEWEST_FIRST: before the other links of this priority, the newest first
    std::string label, before, after;
};

// Dest (where a foreign hook goes) and the analysis behind it: hooks_foreign.h.

// Everything the engine takes from its host. Production wires these to sigdb and the owner registry; the test fakes
// them. All may be null (the feature just reports nothing).
struct Env {
    // Copies n bytes of the exe *file's* code (relocated like the live image) at live address `a`. False when the file
    // view is unusable or `a` is outside .text.
    bool (*file_bytes)(uintptr_t a, uint8_t* out, size_t n) = nullptr;
    std::string (*symbol_at)(uintptr_t a) = nullptr;     // sigdb symbol name of an address ("" = none)
    std::string (*owner_name)(KilnOwner o) = nullptr;     // registry name of an owner
    // False when the owner was revoked (bugs-1206): its installs are refused with KILN_ERR_REVOKED. Asked under the
    // registry mutex, which revoke_owner takes too, so an install racing its owner's revoke either lands before the
    // revoke_owner that follows the revoke (and goes with it) or is refused. Null: every owner counts as alive.
    bool (*owner_alive)(KilnOwner o) = nullptr;
    uintptr_t image_lo = 0, image_hi = 0;                 // the exe's range: jumps ending outside it are "foreign"
    std::string game_dir;                                 // the game folder (UTF-8): Dest::path is relative to it
    void (*changed)() = nullptr;                          // links changed (mutex held: only arm a timer)
};

bool init(const Env& env);   // false: no thread-local slot (the engine stays unavailable)
bool ready();

// Entry detours land where a function starts (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md). The host's check is
// asked before an entry link (raw, structured, v1 or typed; never a mid link) on a target inside the exe
// ([Env::image_lo, image_hi)) is written. False = refused: the install returns KILN_ERR_UNAVAILABLE, nothing is
// written, `why` is this thread's entry_refusal() and is logged once per address. `owner` is the link's. Production
// (boot.cpp, after the resolve): sigdb's exception-table check, which also holds the features of the symbol there that
// belong to the owner's definitions (Kiln's, or the fragments a mod loaded). Null (the default): no check. Any thread;
// the check runs outside the registry mutex and may take other locks.
using EntryCheck = bool (*)(KilnOwner owner, uintptr_t target, std::string* why);
void set_entry_check(EntryCheck check);
// Mid-link site contracts (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md): the host's check asked before a mid link
// on a target inside the exe is written, with the same refusal rules as the entry check. Production (boot.cpp): the
// site contracts of the owner's own definitions (sigdb::site_check), which also hold its features of the symbol there.
// Null (the default): no check.
void set_site_check(EntryCheck check);
// Why this thread's last install was refused by the entry check; empty when it was not (cleared by every install).
const std::string& entry_refusal();

KilnResult install_raw(KilnOwner owner, uintptr_t target, const Order& order, void* fn, void** original,
                       KilnHandle* out);
KilnResult install_structured(KilnOwner owner, uintptr_t target, const Order& order, uint32_t arg_count,
                              KilnDetourFn2 fn, void* user, KilnHandle* out);
KilnResult install_v1(KilnOwner owner, uintptr_t target, int32_t priority, KilnDetourFn fn, void* user,
                      KilnHandle* out);
KilnResult install_mid(KilnOwner owner, uintptr_t target, const Order& order, KilnMidFn fn, void* user,
                       KilnHandle* out, uint32_t* unchecked = nullptr);

// A typed link (dev.28): `fn` gets the call as a KilnCallFrame; `nstack` stack arguments are forwarded to the rest of
// the chain (the caller derived it from the KilnSig and checked the fingerprint).
// `unchecked` (detour_typed_checked): the first detour on the target is written only when every thread could be checked
// and none stands in the bytes, as for install_mid's; *unchecked counts those that could not (0: refused for another
// reason, or installed).
KilnResult install_typed(KilnOwner owner, uintptr_t target, const Order& order, uint32_t nstack, KilnTypedFn fn,
                         void* user, KilnHandle* out, uint32_t sret_size = 0, uint32_t* unchecked = nullptr);
// Inside a typed handler: runs the rest of the chain once. KILN_ERR_INVALID_ARGUMENT when `frame` is not a handler's.
KilnResult call_original_frame(KilnCallFrame* frame);

uintptr_t call_original2(KilnHookCall2* call);
uintptr_t call_original_v1(KilnHookCall* call);
uintptr_t caller_of(KilnHandle h);

// True when `h` is a link handle (revoke() of a patch handle is the caller's business).
bool is_link_handle(KilnHandle h);
KilnResult revoke(KilnHandle h);
size_t revoke_owner(KilnOwner owner);  // returns the number of links removed

struct Stats {
    uint32_t targets = 0, detour_targets = 0, mid_targets = 0, links = 0, raw_links = 0;
    uint32_t foreign_before = 0, foreign_over = 0;   // another module's hook (not Kiln's own kiln-*.dll)
    uint32_t own_before = 0, own_over = 0;           // a Kiln module's own safetyhook hook on a registry target
    uint64_t detour_calls = 0, mid_calls = 0;        // summed from the per-thread tables
    uint32_t links_used = 0, links_cap = 0;          // link slots taken / kMaxLinks
    uint32_t targets_cap = 0;                        // kMaxTargets
};
Stats stats();

// Per-step numeric snapshot (no registry lock); only a slow step resolves target/mod names under the registry mutex.
// Global counters include concurrent handlers on worker/world threads during the step's wall-time interval.
void timing_snapshot(timing::Snapshot& out);
std::vector<timing::SlowHook> slow_handlers(const timing::Snapshot& before, float step_ms);

// ---- foreign hooks ----
// Follows a jump written over `at`: `bytes` are the 16 bytes found there. Pure analysis; reads memory it follows
// through guarded copies.
Dest analyze(uintptr_t at, const uint8_t* bytes);
// Takes the links that faulted and were disabled out of their chains (they already forward; this saves the hop).
void sweep();
// The first-world check has run: hooks.json says so ("worldChecked").
void note_world_checked();
// Re-reads every target's first bytes; records (and logs) the ones another module hooked over. Never unhooks.
// Returns the number of targets currently hooked over.
size_t check_foreign();

// A sigdb symbol whose live bytes differed from the exe file's before Kiln hooked (hooks.json "foreign").
struct ForeignSym {
    std::string symbol;
    uintptr_t rva = 0;
    Dest dest;
};

// ---- what is hooked ----
// A copy of one target's state for the map writer and for core code that reasons about overlaps (WP-G1).
struct TargetInfo {
    struct LinkRow {
        std::string owner, label;
        Kind kind = Kind::Raw;
        int32_t priority = 0;
    };
    uintptr_t address = 0, rva = 0;   // rva: 0 for a target in another module
    std::string module;               // a target inside another module (open_module): its file name; "" in the exe
    uintptr_t offset = 0;             // ... and the target's offset from that module's base
    std::string path;                 // ... and its file (module_place.h), as foreign-hook records give it
    std::string symbol;               // sigdb name of the address ("" = none)
    std::string label;                // symbol, else the first link's label, else "rva 0x..."
    std::vector<LinkRow> links;       // live links in chain order (the first one runs first)
    bool has_before = false, has_over = false;
    Dest before;                      // a foreign hook was on the function when Kiln hooked it
    Dest over;                        // a foreign hook was found on top of Kiln's detour at the last check
};
std::vector<TargetInfo> targets();

// ---- the hook map ----
// Extensions append sections to the document (WP-G1: "overlaps", "rules"). Called with the registry mutex NOT held,
// in registration order, after the base sections are built.
using MapExtension = void (*)(void* json /* nlohmann::json* */, const char* phase);
void add_map_extension(MapExtension fn);
std::string map_text(const std::vector<ForeignSym>& foreign, const char* phase);

// sigdb's names may have changed (core resolve, a fragment loaded or unloaded): targets look their symbol up again.
void refresh_symbols();

// For tests: number of link slots taken, per-thread caller tables allocated, and a link's continuation / entry
// addresses.
size_t link_count();
size_t code_bytes_used();  // stub memory taken from the arena
size_t thread_tables();
struct LinkInfo {
    bool live = false;
    Kind kind = Kind::Raw;
    uintptr_t entry = 0, cont = 0;
    uintptr_t target = 0;
    std::string owner, label;
    int32_t priority = 0;
};
bool link_info(KilnHandle h, LinkInfo* out);
// The live links of a target in chain order (handles), for tests and the map.
std::vector<KilnHandle> chain_of(uintptr_t target);

}  // namespace kiln::hooks::chain

// Called from the static machine code (hooks_chain_asm.cpp); defined in hooks_chain.cpp.
extern "C" {
void* kiln_hk_alloc_block(void);
uintptr_t kiln_hk_structured_dispatch(const uintptr_t* regs, const uintptr_t* stack, void* link);
void kiln_hk_mid_dispatch(void* regs, void* link);
void kiln_hk_typed_dispatch(KilnCallFrame* frame, void* link);
// The machine code itself (hooks_chain_asm.cpp).
void kiln_hk_slow(void);
void kiln_hk_structured(void);
void kiln_hk_mid(void);
void kiln_hk_typed(void);
// Calls fn with the frame's argument registers and nstack stack arguments; stores rax and xmm0 in the frame.
void kiln_hk_call_frame(void* fn, KilnCallFrame* frame, uint64_t nstack);
}
