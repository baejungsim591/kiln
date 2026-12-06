/* SPDX-License-Identifier: MIT
 * kiln.hooks (in-core service): the lowest tier of Forge parity — detour and patch arbitrary game code safely.
 *
 * This is Kiln's Mixin/coremod/access-transformer layer. A consumer (a native plugin, or managed Kiln.Hooks on a
 * mod's behalf) can:
 *   - install an inline detour with a callable original and a priority chain on one target (like a Mixin @Inject
 *     head/tail with cancellation), or a mid-function hook with full register context (like a bytecode @At),
 *   - read and write process memory under a structured-exception guard, and apply byte patches that are restored
 *     automatically when their owner is revoked (access transformers),
 *   - scan the image with sigdb pattern syntax (holes included) and look up sigdb symbols/constants (core and
 *     mod-shipped fragments) plus the image base.
 *
 * Everything is owner-scoped. revoke_owner(owner) removes every hook the owner installed (the detour stays in place
 * but the owner's handlers leave the chain atomically, so a dead mod is never called) and restores every byte patch.
 * Managed Kiln.Hooks calls revoke_owner from a mod's Retiring event. Since 0.2.0-dev.32.25 (bugs-1206) an owner the core
 * has revoked (KilnApi.owner_revoke) cannot install: detour, mid, their v2 and checked forms, the typed ones and patch
 * answer KILN_ERR_REVOKED and change nothing (an install racing the revoke either lands first and goes with the
 * revoke_owner that follows it, or is refused).
 *
 * Threads: a detour/mid handler runs on whatever thread the target runs on (often the tick thread, but job threads
 * too). The first hook on a target freezes the other threads briefly (safetyhook); do it on the tick thread or at mod
 * load. Adding or revoking further links on that target freezes nothing.
 *
 * v2 (dev.21): see the "v2" block at the end of KilnHooksApi and native/core/abi/kiln_hook.hpp (a header-only C++
 * client with a safetyhook-like surface).
 *
 * The Native tier through the Gate (0.2.0-dev.32 round 3, owner decision D7; docs/kiln/services/gate.md "The raw tier"):
 * read, write, patch and unpatch keep their signatures and what they do, and answer through kiln.gate's raw tier. A write
 * or patch still lands when it is made, on any thread, and becomes a raw entry of kiln.gate (its owner, the bytes before
 * and after, the memory's class, the Kiln field it falls in, Conflicts); read_owned is a Gate raw view (classified,
 * counted against the owner's frame-read budget).
 * The old write and read take no owner: the write's raw entries are filed under the module that called it ("hooks:<dll>",
 * kept when that module goes, as before the Gate), the read stays a plain guarded copy counted per module. write_owned and read_owned (at the end) take the owner: an owned write
 * is reverted when its owner goes (compare-before-write: a value the game or another mod changed since stays, reported
 * "drifted"), and a patch is restored by revoke_owner as before. Hooks stay behaviour: detours and mid hooks are not
 * raw entries; a handler that writes game memory (not its call frame) uses kiln.gate.
 * gate: binder raw (the Native tier's ABI; its literals are labels like "chat/ChatLogAdd", no game access)
 */
#ifndef KILN_HOOKS_H
#define KILN_HOOKS_H

#include "../kiln_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KILN_HOOKS_SERVICE "kiln.hooks"
/* 2 (dev.21) = one registry that owns a single physical detour per target for every kind of handler: native-signature
 * "raw" links with continuations, structured 12-argument detours, ordered mid hooks, caller(), ordering constraints,
 * foreign-hook detection and the hook map. Appended after the v1 functions; v1 callers are unchanged. */
#define KILN_HOOKS_VERSION 2u

/* A detour call in progress. Passed to every detour handler and back to call_original. The handler may change args
 * before calling the original, and may change the return value after. `reserved` is the native chain cursor: do not
 * touch it, just pass the same KilnHookCall* to call_original. */
typedef struct KilnHookCall {
    uint32_t size;
    uint32_t arg_count;   /* number of valid entries in args (4 on x64) */
    uint64_t hook;        /* the KilnHandle of the hook whose handler is running */
    uintptr_t args[4];    /* integer/pointer args: rcx, rdx, r8, r9 — read/write */
    void* reserved;       /* opaque: the chain cursor */
} KilnHookCall;

/* Detour handler. Return the value the hooked function should yield. Call api->call_original(call) to run the rest
 * of the chain and then the real function (optionally after changing call->args); skip it to replace the function
 * entirely. Runs under an SEH guard: a fault disables this handler, the chain continues. */
typedef uintptr_t(KILN_CALL* KilnDetourFn)(KilnHookCall* call, void* user);

/* v2 structured detour call: up to 12 integer/pointer arguments (rcx, rdx, r8, r9, then the stack arguments) plus the
 * address the game call returns to. `arg_count` is the count the hook declared (<= 12); args beyond it are copied
 * through to the original as the caller left them. `reserved` is opaque: pass the same pointer to call_original2. */
typedef struct KilnHookCall2 {
    uint32_t size;
    uint32_t arg_count;
    uint64_t hook;        /* KilnHandle of the hook whose handler is running */
    uintptr_t args[12];   /* read/write: changes reach the rest of the chain and the real function */
    uintptr_t caller;     /* return address of the game call that entered the target on this thread */
    void* reserved;
} KilnHookCall2;

typedef uintptr_t(KILN_CALL* KilnDetourFn2)(KilnHookCall2* call, void* user);

/* Full register context of a mid-function hook. Field order mirrors safetyhook's Context64 exactly, so there is no
 * copy; writing a field changes the register when execution resumes. rsp is the hooked code's rsp and is read-only.
 * rip is where execution continues (the next link, or a trampoline of the overwritten instruction(s)). trampoline_rsp
 * follows safetyhook's rules: it starts at rsp - 8 (it points at the rip slot) and execution resumes with
 * `rsp = trampoline_rsp; ret`, so the top of that stack must be the address to resume at. A handler at a function's
 * first instruction returns early to the game's caller by setting rax and trampoline_rsp = rsp. Each xmm is 16 bytes.
 * (An early dev.21 build started trampoline_rsp at rsp - 16; that was a defect and the released dev.21 does not.) */
typedef struct KilnXmm {
    uint8_t bytes[16];
} KilnXmm;

typedef struct KilnRegisters {
    KilnXmm xmm0, xmm1, xmm2, xmm3, xmm4, xmm5, xmm6, xmm7;
    KilnXmm xmm8, xmm9, xmm10, xmm11, xmm12, xmm13, xmm14, xmm15;
    uintptr_t rflags, r15, r14, r13, r12, r11, r10, r9, r8, rdi, rsi, rdx, rcx, rbx, rax, rbp, rsp, trampoline_rsp,
        rip;
} KilnRegisters;

/* Mid-hook handler. Reads and writes registers in place; chained by priority (every handler on the target sees the
 * same registers in turn). Runs under an SEH guard. */
typedef void(KILN_CALL* KilnMidFn)(KilnRegisters* regs, void* user);

/* Result of resolving a mod-shipped symbol fragment against the running exe. */
typedef struct KilnHooksSigSummary {
    uint32_t size;
    uint32_t symbols, symbols_ok;
    uint32_t constants, constants_ok;
    uint32_t features, features_ok;
} KilnHooksSigSummary;

/* Where a link goes in a target's chain (v2). Order on a target: constraints, then priority (higher first), then
 * registration order. `before` / `after` are comma-separated owner names (a plugin's or mod's id: "kiln.chat",
 * "emf:coolmod", "native:foo"; the kind prefix and a ".dll" suffix are optional, '-' and '.' are alike). An
 * unsatisfiable constraint is dropped with a warning in kiln.log. `label` names the link in kiln.log and the hook map.
 * `flags` (appended in dev.21, read only when `size` covers it; an older caller's size leaves it 0):
 * KILN_HOOK_NEWEST_FIRST makes the link run before the other links of its priority, the newest one first. Hook engines
 * that stack their mods' detours (EMF, Shroudtopia) use one priority and this flag, so across engines the latest
 * detour sees the game's call first, as layered inline hooks did. Every (re)install counts as the newest. Links without
 * the flag at that priority keep registration order and come after the flagged ones. */
typedef struct KilnHookOrder {
    uint32_t size;       /* sizeof(KilnHookOrder) */
    int32_t priority;    /* higher runs first */
    KilnStr label;       /* e.g. "chat/ChatLogAdd" */
    KilnStr before;      /* owners this link must run before */
    KilnStr after;       /* owners this link must run after */
    /* ---- appended in dev.21 ---- */
    uint32_t flags;      /* KILN_HOOK_* below */
} KilnHookOrder;

#define KILN_HOOK_NEWEST_FIRST 1u  /* among links of the same priority: newest first, before those without the flag */

/* A loaded module opened for hooks (open_module, since 0.2.0-dev.29.19): another mod's DLL or a loader's DLL whose
 * executable code may then be the target of every hook kind but typed links, like the game's own code. */
typedef struct KilnHooksModule {
    uint32_t size;          /* sizeof(KilnHooksModule): set by the caller */
    uint32_t flags;         /* KILN_HOOKS_MODULE_* below */
    uintptr_t base;         /* where the module is loaded (its HMODULE) */
    uint64_t image_size;    /* SizeOfImage */
    uintptr_t code_lo;      /* start of its first executable section */
    uintptr_t code_hi;      /* end of its last executable section (exclusive); a hook target must lie in an executable
                               section, which kiln.hooks checks against each section, not only this span */
    uint32_t code_sections; /* how many executable sections it has */
    uint32_t reserved;
} KilnHooksModule;

#define KILN_HOOKS_MODULE_GAME 1u    /* the game's exe: its code was a hook target already */
#define KILN_HOOKS_MODULE_PINNED 2u  /* pinned by kiln.hooks: it stays loaded until the process ends */

typedef struct KilnHooksStats {
    uint32_t size;
    uint32_t detour_targets;   /* distinct addresses with a detour (raw, structured or v1) link */
    uint32_t mid_targets;      /* distinct addresses with a mid link */
    uint32_t handlers;         /* live links of every kind across all chains */
    uint32_t patches;          /* live byte patches */
    uint64_t detour_calls;     /* structured + v1 detour dispatches since boot (raw links are not counted); each
                                  thread counts its own, the sum is read when stats() is called */
    uint64_t mid_calls;        /* mid dispatches since boot (counted the same way) */
    /* ---- appended in v2: filled only when `size` covers them ---- */
    uint32_t raw_links;        /* live raw links */
    uint32_t foreign_before;   /* targets that were already hooked/patched by someone else when Kiln hooked them */
    uint32_t foreign_over;     /* targets someone else hooked over Kiln's detour afterwards */
    uint32_t targets;          /* distinct hooked addresses */
    /* ---- appended in dev.21: filled only when `size` covers them ---- */
    uint32_t links_used;       /* link slots taken since boot (a revoked link keeps its slot; re-installing the same
                                  handler on the same target takes it again) */
    uint32_t links_cap;        /* link slots there are (65536); new hooks are refused when links_used reaches it */
    /* ---- appended in dev.21: filled only when `size` covers them ---- */
    uint32_t targets_cap;      /* distinct addresses kiln.hooks can hook (512); a new address is refused (KILN_ERR_UNAVAILABLE)
                                  when `targets` reaches it. Addresses already hooked still take links. 0 = not reported */
} KilnHooksStats;

/* ---- typed links (since 0.2.0-dev.28): hook or call a game function as a function, floats, stack arguments and
 * struct returns included ----
 *
 * KilnCallFrame is one Win64 call laid out as data. Position k of a call (k = 0..3) is in gpr[k] when it is an
 * integer or pointer and in xmm[k] (low 4 or 8 bytes) when it is a float or double; position 4 and later are
 * stack[k - 4] (8 bytes each; a narrow integer's upper bytes are garbage, mask by type). A function that returns a
 * struct through a hidden buffer ("sret") has the buffer pointer at position 0 and its declared arguments from
 * position 1. The return value is `rax` (integers, pointers, the sret buffer) or the low bytes of `xmm0r` (float,
 * double).
 *
 * In a typed handler the frame lives on the hook's own stack (16-aligned) and `stack` points at the caller's stack
 * arguments: valid during the call only. `rax` and `xmm0r` are zero when the first handler starts. `slot` is the
 * KilnHandle of the link whose handler runs; `reserved` is the chain cursor: do not touch it. */
typedef struct KilnCallFrame {            /* 0x90 bytes */
    uint64_t gpr[4];                      /* +0x00 rcx rdx r8 r9 */
    uint8_t xmm[4][16];                   /* +0x20 xmm0..3 */
    uint64_t* stack;                      /* +0x60 the 5th and later arguments */
    uint64_t rax;                         /* +0x68 integer / pointer return */
    uint8_t xmm0r[16];                    /* +0x70 float / double return */
    uint64_t slot;                        /* +0x80 handle of the running link (0 outside a handler) */
    uint64_t reserved;                    /* +0x88 opaque */
} KilnCallFrame;

/* Argument and return kinds of a KilnSig. */
#define KILN_SIG_VOID 0u    /* return only */
#define KILN_SIG_S8 1u
#define KILN_SIG_U8 2u
#define KILN_SIG_S16 3u
#define KILN_SIG_U16 4u
#define KILN_SIG_S32 5u
#define KILN_SIG_U32 6u
#define KILN_SIG_S64 7u
#define KILN_SIG_U64 8u
#define KILN_SIG_F32 9u
#define KILN_SIG_F64 10u
#define KILN_SIG_BOOL 11u
#define KILN_SIG_PTR 12u
#define KILN_SIG_BYVAL 13u  /* a struct by value: `size` 1/2/4/8 travels in the integer position, any other size by
                               reference (the position holds a pointer to the caller's copy) */
#define KILN_SIG_STRUCT 14u /* return only: a struct. With sret = 1 through the hidden buffer (ret_size = its size);
                               with sret = 0 in rax (ret_size 1/2/4/8) */
#define KILN_SIG_MAX_ARGS 20u /* positions a typed link forwards (the sret buffer included): 4 registers + 16 stack */

typedef struct KilnSigArg {
    KilnStr name;      /* for messages; may be empty */
    uint32_t kind;     /* KILN_SIG_S8..KILN_SIG_BYVAL */
    uint32_t size;     /* bytes (KILN_SIG_BYVAL: the struct's size; else the kind's own size or 0) */
} KilnSigArg;

/* The declared shape of a function. `args` lists the declared parameters only: a hidden return buffer is `sret = 1`
 * (ret_kind KILN_SIG_STRUCT, ret_size = sizeof the struct) and is never in `args`. Varargs functions cannot be
 * described. */
typedef struct KilnSig {
    uint32_t size;     /* sizeof(KilnSig) */
    uint32_t argc;
    const KilnSigArg* args;
    uint32_t ret_kind; /* KILN_SIG_VOID..KILN_SIG_STRUCT */
    uint32_t ret_size;
    uint8_t sret;
    uint8_t pad[7];
} KilnSig;

/* Typed handler. It may change the frame's arguments, call api->call_original_frame(frame) at most once (a second
 * call does nothing), and set the return fields. It returns KILN_TYPED_CONTINUE: when it did not call the original,
 * the rest of the chain and the real function run after it with the frame's arguments, and their result is the
 * call's; or KILN_TYPED_SKIP: the real function does not run and the frame's rax / xmm0r (an sret buffer the handler
 * filled) are the result. After call_original_frame the frame's return fields are the call's result either way.
 * Runs on the calling thread (job threads too) under an SEH guard: a fault disables the link; when the original had
 * already run its result is returned, else the original runs with the arguments as the handler left them. */
/* detour_typed's refusals (KilnResult values of this service; the generic codes keep their meaning). */
#define KILN_HOOKS_ERR_SIG_MISMATCH 100 /* the function's code does not fit the descriptor */
#define KILN_HOOKS_ERR_SIG_UNKNOWN 101  /* the function's code could not be followed far enough to say */
/* detour_typed_checked's refusal (since 0.2.0-dev.29): a thread could not be checked, or stood inside the bytes the
 * first detour on the target replaces; nothing was written. A later attempt may succeed. */
#define KILN_HOOKS_ERR_UNCHECKED 102

#define KILN_TYPED_CONTINUE ((uintptr_t)0)
#define KILN_TYPED_SKIP ((uintptr_t)1)
typedef uintptr_t(KILN_CALL* KilnTypedFn)(KilnCallFrame* frame, void* user);

/* Owner-retiring observer (since 0.2.0-dev.28; see subscribe_owner_retiring). */
typedef void(KILN_CALL* KilnOwnerRetiringFn)(KilnOwner retiring, void* user);

/* code_state's *state (since 0.2.0-dev.29.19; not KilnResult codes). */
#define KILN_CODE_ORIGINAL 0u /* the live bytes are the exe file's */
#define KILN_CODE_MANAGED 1u  /* every byte that differs is a kiln.hooks detour's or patch's, over the file's code */
#define KILN_CODE_FOREIGN 2u  /* a byte that differs is not: another module's hook or patch, kiln.hooks' write, or a
                                 Kiln detour placed over another module's bytes */
#define KILN_CODE_UNKNOWN 3u  /* the live bytes could not be read or changed while they were read, or Kiln's record of
                                 what it wrote there does not lead back to the file's bytes */
/* read_original's and code_state's largest range, in bytes (since 0.2.0-dev.29.19): a larger size is refused. */
#define KILN_HOOKS_CODE_RANGE_MAX 65536u

typedef struct KilnHooksApi {
    KilnServiceHeader header;

    /* ---- image ---- */
    uintptr_t(KILN_CALL* image_base)(void);
    size_t(KILN_CALL* image_size)(void);

    /* ---- sigdb (core definitions, then the fragment named by the "<modid>/" prefix) ---- */
    KilnResult(KILN_CALL* symbol)(KilnStr name, uintptr_t* out);
    KilnResult(KILN_CALL* constant)(KilnStr name, int64_t* out);
    /* Scans the image's .text with sigdb pattern syntax (holes act as wildcards). Writes up to `cap` match
     * addresses into `out`; *count receives the total number found (which can exceed cap — then KILN_ERR_BUFFER_
     * TOO_SMALL and out holds the first cap). KILN_ERR_NOT_FOUND when there are none. */
    KilnResult(KILN_CALL* scan)(KilnStr pattern, uintptr_t* out, uint32_t cap, uint32_t* count);
    /* Reads a named hole from a pattern matched at `match` (rel32 holes give the absolute target). */
    KilnResult(KILN_CALL* scan_hole)(KilnStr pattern, uintptr_t match, KilnStr hole, int64_t* out);

    /* ---- mod-shipped symbol fragments ----
     * Loads a JSON sigdb file (same format as sigdb/server.json) as fragment <modid>; every name it defines or
     * captures must be prefixed "<modid>/". Resolved against the running exe with the usual rules (votes,
     * uniqueness) and written to kiln/logs/sigdb-<modid>.json. Look its names up with symbol()/constant().
     * unload_symbols drops the fragment (call when the mod unloads). */
    KilnResult(KILN_CALL* load_symbols)(KilnOwner owner, KilnStr modid, KilnStr json_path,
                                        KilnHooksSigSummary* summary);
    KilnResult(KILN_CALL* unload_symbols)(KilnStr modid);

    /* ---- memory (SEH-guarded; through kiln.gate's raw tier since 0.2.0-dev.32, see the top of this file) ----
     * read: as before (unreadable memory: KILN_ERR_NOT_FOUND), counted per calling module. write: lands now, recorded as
     * the calling module's raw entry, kept when it goes. Prefer write_owned / read_owned below (owned, a Gate raw view). */
    KilnResult(KILN_CALL* read)(uintptr_t addr, void* dst, size_t n);
    KilnResult(KILN_CALL* write)(uintptr_t addr, const void* src, size_t n);
    /* Overwrites n bytes at addr, remembering the originals; restored on unpatch, revoke or revoke_owner. Recorded as the
     * owner's raw entry (a patch) since 0.2.0-dev.32. */
    KilnResult(KILN_CALL* patch)(KilnOwner owner, uintptr_t addr, const void* bytes, size_t n, KilnHandle* out);
    KilnResult(KILN_CALL* unpatch)(KilnHandle h);

    /* ---- hooks ----
     * detour: install (or join) an inline detour on `target`; higher priority runs first. mid: a mid-function hook
     * at `target`. Both are owner-scoped. call_original runs the rest of a detour's chain and then the real
     * function. revoke removes one hook or patch; revoke_owner removes everything an owner installed. */
    KilnResult(KILN_CALL* detour)(KilnOwner owner, uintptr_t target, int32_t priority, KilnDetourFn fn, void* user,
                                  KilnHandle* out);
    KilnResult(KILN_CALL* mid)(KilnOwner owner, uintptr_t target, int32_t priority, KilnMidFn fn, void* user,
                               KilnHandle* out);
    uintptr_t(KILN_CALL* call_original)(KilnHookCall* call);
    KilnResult(KILN_CALL* revoke)(KilnHandle h);
    KilnResult(KILN_CALL* revoke_owner)(KilnOwner owner);

    /* ---- introspection ---- */
    KilnResult(KILN_CALL* stats)(KilnHooksStats* out);

    /* ======== v2 (KILN_HOOKS_VERSION 2): check header.size covers these before calling ========
     *
     * The registry owns one physical detour per target. Every kind of handler below is a link in that target's chain:
     * raw, structured (detour2 and the v1 detour) and mid. Links run in the order of KilnHookOrder; each one reaches the
     * rest of the chain and then the real function through its own continuation (raw), call_original2 / call_original
     * (structured) or by returning (mid). Adding or revoking a link while other threads call through the chain is safe
     * (cells are retargeted atomically; nothing is frozen after the first install of a target).
     *
     * raw_detour: `fn` has the target's own native signature (any arguments, floats, stack arguments, any return).
     * *original is the continuation with the same signature: it runs the rest of the chain and then the real function.
     * Continuations are never freed (a revoked link's continuation forwards to the next link), so a handler that still
     * holds one after revoke is safe. `order` may be NULL. `original` may be NULL. A raw handler reads one continuation
     * variable, so a target holds at most one live raw link per `fn`: installing the same `fn` again on that target
     * replaces the earlier link (atomically; its handle stops working), as RawHook::install on a live hook needs.
     *
     * Every kind: installing a handler again on a target where the same (kind, fn, user, owner, label[, arg_count]) was
     * revoked takes the revoked link's slot again (with a new handle) instead of a new one. There are 65536 link slots
     * per process (stats links_used / links_cap).
     *
     * caller: the return address of the game call that entered h's target on the current thread. Valid for every link of
     * the chain, when read before the handler calls its original or another hooked function. A recursive entry into the
     * same target on the same thread overwrites the record. 0 when unknown.
     *
     * detour2: structured handler for integer/pointer signatures up to 12 arguments (stack arguments included), with the
     * caller. Float arguments or a float return need raw_detour. It runs under an SEH guard like v1 detour.
     *
     * mid2: ordered mid hook (the existing `mid` is a mid link with default order). A mid hook may share its address with
     * detour links. Registers are those at the hooked instruction as seen by the previous link. rip is where execution
     * continues (the next link or the original code). trampoline_rsp follows safetyhook's rules (see KilnRegisters),
     * for v1 `mid` links too.
     *
     * map_json: the hook map (docs/kiln/services/hooks.md), also written to <kiln>/state/hooks.json. *len receives the
     * text length without the NUL; buf needs *len + 1 bytes (NUL-terminated), else KILN_ERR_BUFFER_TOO_SMALL. buf may be
     * NULL to ask for the length. */
    KilnResult(KILN_CALL* raw_detour)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, void* fn,
                                      void** original, KilnHandle* out);
    uintptr_t(KILN_CALL* caller)(KilnHandle h);
    KilnResult(KILN_CALL* detour2)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, uint32_t arg_count,
                                   KilnDetourFn2 fn, void* user, KilnHandle* out);
    uintptr_t(KILN_CALL* call_original2)(KilnHookCall2* call);
    KilnResult(KILN_CALL* mid2)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, KilnMidFn fn, void* user,
                                KilnHandle* out);
    KilnResult(KILN_CALL* map_json)(char* buf, size_t cap, size_t* len);

    /* ======== typed links (since 0.2.0-dev.28): check header.size covers these before calling ========
     *
     * detour_typed: a link of the fourth kind on `target`. `fn` receives the call as a KilnCallFrame (see there and
     * KilnTypedFn). Ordering, owner revocation, slot reuse, the caps and caller() are the chain's, as for every link.
     * `sig` says how many positions the call has (stack arguments are forwarded by that count) and is checked against
     * the function's code: when the target is a sigdb symbol with a `sig` block whose fingerprint did not match this
     * build, or the code reads an argument register or stack slot `sig` does not declare (or the reverse), the hook
     * is refused with KILN_HOOKS_ERR_SIG_MISMATCH; when the code could not be followed far enough to say (a jump
     * through a register before an argument is used, or the exe file's code is not in use) with
     * KILN_HOOKS_ERR_SIG_UNKNOWN, unless the target is a symbol of a mod's fragment whose descriptor says
     * "abi": "trust". kiln.log and typed_refusal() name the argument. KILN_ERR_INVALID_ARGUMENT: a malformed `sig`.
     *
     * call_original_frame: inside a typed handler, with the handler's own frame: runs the rest of the chain and the
     * real function once with the frame's arguments and stores rax / xmm0 in the frame. KILN_ERR_INVALID_ARGUMENT
     * when `frame` is not a handler's frame.
     *
     * call_with_frame: calls `fn` (any Win64 function: a game function, or a hooked entry to go through its chain)
     * with the frame's four integer and four xmm registers and `nstack` (<= 16) stack arguments read from
     * frame->stack, and stores rax / xmm0 in the frame. No guard: a fault in `fn` is the caller's. The caller owns
     * the frame (it need not be aligned) and every precondition of `fn` (thread, game state).
     *
     * fingerprint: what the code at `target` does with its arguments, read from the exe file's bytes (never the live,
     * possibly hooked entry), as JSON: {"result":"ok"|"unknown","reads":["rcx","xmm1"],"passes":[..],"indirect":[..],
     * "stack":["0x28"],"ret":"none"|"rax"|"xmm0"|"callee"|a|b,"insns":n}. *len receives the text length without the
     * NUL; buf needs *len + 1 bytes (NUL-terminated), else KILN_ERR_BUFFER_TOO_SMALL; buf may be NULL to ask for the
     * length. KILN_ERR_INVALID_ARGUMENT: `target` is not in the image's code.
     *
     * typed_refusal: why the last detour_typed on the calling thread was refused for its descriptor ("descriptor arg
     * 2 'ecsNow' is rdx, the function reads [rcx, xmm1, r8]"), with the same buffer rules. Empty after a call that
     * was not refused that way. */
    KilnResult(KILN_CALL* detour_typed)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order,
                                        const KilnSig* sig, KilnTypedFn fn, void* user, KilnHandle* out);
    KilnResult(KILN_CALL* call_original_frame)(KilnCallFrame* frame);
    KilnResult(KILN_CALL* call_with_frame)(uintptr_t fn, KilnCallFrame* frame, uint32_t nstack);
    KilnResult(KILN_CALL* fingerprint)(uintptr_t target, char* json, size_t cap, size_t* len);
    KilnResult(KILN_CALL* typed_refusal)(char* buf, size_t cap, size_t* len);

    /* ======== owner cleanup (since 0.2.0-dev.28): check header.size covers these before calling ========
     *
     * A native service that keeps state on behalf of other owners (leases, queued work, callbacks into a mod) is
     * told when one of them goes. subscribe_owner_retiring: `fn(retiring, user)` runs once for every owner that is
     * revoked from now on (a mod unloading, a plugin whose start failed), after the core marked it dead and removed
     * its own subscriptions and tasks, on the thread that revoked it, with no core lock held, under a fault guard (an
     * observer that faults is removed). Not called for owner 0, nor for the observer's own owner (its subscription
     * goes with it). In the callback: drop the retiring owner's state and never call into it again; do not wait,
     * and do not call game code. It prevents future callback starts into the retiring owner; a call of the retiring
     * owner that is already running on another thread is the service's to guard. unsubscribe_owner_retiring may be
     * called from inside the callback. The capability row is `hooks.owner_cleanup`.
     * KILN_ERR_REVOKED: `observer_owner` is gone. */
    KilnResult(KILN_CALL* subscribe_owner_retiring)(KilnOwner observer_owner, KilnOwnerRetiringFn fn, void* user,
                                                    KilnHandle* out);
    KilnResult(KILN_CALL* unsubscribe_owner_retiring)(KilnHandle handle);

    /* ======== checked mid installation (since 0.2.0-dev.29, package 07): check header.size covers it ========
     * Refuses before writing when any thread cannot be checked, or is paused inside the bytes to replace. No unsafe
     * fallback. Existing targets need no physical patch. */
    KilnResult(KILN_CALL* mid2_checked)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order,
        KilnMidFn fn, void* user, KilnHandle* out, uint32_t* unchecked);

    /* ======== typed safety extension (since 0.2.0-dev.29): check header.size covers each member before reading it ========
     * validate_typed checks THIS compiled descriptor against the resolver descriptor and original image bytes.
     * sig_status queries the current resolver (never a report); revision changes at fragment replacement/unload.
     * typed_install_ready permits installation with no live world (2) OR on the current authoritative/joined-client Pre
     * thread (1); 0: not now. On 1 a world is running and each first detour on a target stops the game's other
     * threads for its check: install a few per tick, not a batch. */
    KilnResult(KILN_CALL* validate_typed)(KilnStr symbol, uintptr_t expected_address, uint64_t expected_revision,
                                          const KilnSig* sig);
    KilnResult(KILN_CALL* sig_status)(KilnStr symbol, uintptr_t* address, uint64_t* revision);
    uint32_t(KILN_CALL* typed_install_ready)(void);

    /* ======== checked typed installation (since 0.2.0-dev.29): check header.size covers it before calling ========
     * detour_typed_checked: detour_typed with mid2_checked's patch policy. The descriptor is checked first, exactly as
     * detour_typed does (the same refusals); then, when the target has no detour yet, the first detour is written only
     * when every other thread of the process could be stopped and checked and none stands inside the bytes it
     * replaces. Otherwise nothing is written (no fallback to an unchecked patch) and the result is
     * KILN_HOOKS_ERR_UNCHECKED: a later attempt may succeed (kiln.log names the threads). A target that already has a
     * detour needs no patch: the link joins its chain as with detour_typed. Same arguments as detour_typed. */
    KilnResult(KILN_CALL* detour_typed_checked)(KilnOwner owner, uintptr_t target, const KilnHookOrder* order,
                                                const KilnSig* sig, KilnTypedFn fn, void* user, KilnHandle* out);

    /* ======== original code (since 0.2.0-dev.29.19): check header.size covers each member before reading it ========
     * Both sides, any thread. Neither needs a world, a session or an owner, keeps a pointer or calls back, and neither
     * waits for a game or window thread. Check header.size >= offsetof(KilnHooksApi, member) + sizeof(void*), then
     * that the member is not NULL, then its capability row (hooks.read_original, hooks.code_state); the version stays
     * 2. Both rows are off when Kiln has no verified view of the exe file's code (symbol-missing).
     *
     * read_original: copies `size` bytes of the exe file's code at `address` (relocated to where the exe is loaded)
     * into `out`. Never live memory: a function that Kiln or another module hooked reads as the game shipped it. The
     * whole range must lie inside the exe's executable .text and be at most KILN_HOOKS_CODE_RANGE_MAX (64 KiB) long: a
     * zero `size`, a larger one, a range outside .text or one that wraps, and a NULL `out` are
     * KILN_ERR_INVALID_ARGUMENT, checked before anything is read. KILN_ERR_UNAVAILABLE when the file's bytes are not
     * there. A refusal writes nothing.
     *
     * code_state: whether the live code in [address, address + size) is the file's (the same range rules). It reads the
     * live bytes twice under a fault guard and compares them with the file's and with what Kiln's own detours and
     * patches wrote there: *state is one of KILN_CODE_* above. Live bytes that cannot be read, or that differ between
     * the two reads, are KILN_OK with KILN_CODE_UNKNOWN (never the file's bytes passed off as live ones). A detour owns
     * exactly the instructions it overwrote, padding included, not the whole function, and keeps them after its last
     * link is revoked (the detour stays in place). A patch owns its bytes until unpatch, revoke or revoke_owner.
     * kiln.hooks' `write` owns nothing: its bytes read as FOREIGN.
     * *generation is one counter for the whole process, not per range. It moves when Kiln writes a detour, installs or
     * removes a patch, when a chain's links change (an install, a revoke, a link that faulted), on `write`, and when a
     * call sees other bytes, readability or state than the call before it. Only the last range asked about is
     * remembered (at most 64 KiB, so what Kiln keeps stays small; a refused call changes nothing), so a call for
     * another range (by any mod) moves it too: two callers taking turns with two ranges see it move on every call. The
     * same value as at your last call means nothing changed and no one asked about another range in between; another
     * value means "ask again", not "changed". It is no lock: another module may write the code right after the call
     * returns. A refusal writes neither output.
     *
     * Locking: Kiln's writers of game code (patch, unpatch, write, revoke and revoke_owner of patches, every detour
     * install, revoke and sweep) take the lock code_state reads under; an install takes it before it stops the game's
     * threads. A code_state call therefore never sees a half-written Kiln detour, and a Kiln install never stops it
     * while it holds that lock. Not under the loader lock (DllMain, a TLS callback): an install holds this lock while
     * it looks up modules, which can wait for the loader lock, so code_state, patch, unpatch and write could wait there
     * for good. */
    KilnResult(KILN_CALL* read_original)(uintptr_t address, void* out, size_t size);
    KilnResult(KILN_CALL* code_state)(uintptr_t address, size_t size, uint32_t* state, uint64_t* generation);

    /* ======== hooks inside other modules (since 0.2.0-dev.29.19): check header.size covers each member ========
     *
     * Every hook kind takes addresses in the game exe's image only; anything else is KILN_ERR_INVALID_ARGUMENT. To hook
     * inside another loaded module (another mod's DLL, a loader's DLL: Creative Mode's creative.dll under kiln-flame),
     * open it first:
     *
     * open_module: finds the loaded module `name` (its file name, "creative.dll"; matched like GetModuleHandle, never
     * loaded by this call), pins it (it stays loaded until the process ends: a hook's bytes and trampoline must never
     * outlive the code they replace, and kiln.hooks never removes a physical detour) and from then on accepts addresses
     * inside its executable sections as targets of detour, mid, raw_detour, detour2, mid2 and mid2_checked, for every
     * owner. Typed links stay the game's: their descriptor is checked against the exe's code (KILN_HOOKS_ERR_SIG_UNKNOWN
     * elsewhere). Fills `out` (out->size set by the caller). kiln.log names the module once, and every link on it as
     * "<module>+0x<offset>"; the hook map lists such targets with "module" and "offset" (and "rva": null). The game's
     * exe answers KILN_OK with KILN_HOOKS_MODULE_GAME (nothing pinned). Calling it again is cheap.
     * KILN_ERR_NOT_FOUND: no such module is loaded (it may load later: open it then). KILN_ERR_UNAVAILABLE: one of
     * Kiln's own modules (kiln-core.dll, kiln-*.dll), which mods use through their APIs, or pinning failed.
     * KILN_ERR_INVALID_ARGUMENT: an empty name, a short `out`, or a module without an executable section.
     *
     * module_scan: matches of `pattern` (sigdb syntax, as `scan`) in the executable sections of the module opened at
     * `module_base`, read from the live bytes (another engine's hook there can hide a match), in address order, with
     * `scan`'s results. KILN_ERR_INVALID_ARGUMENT: a bad pattern, or `module_base` is not an opened module (open it
     * first). The capability row is `hooks.foreign_modules`.
     *
     * read_original and code_state stay the game exe's: an address in an opened module is KILN_ERR_INVALID_ARGUMENT
     * there (they compare with the exe file's code, and another module has none Kiln reads). */
    KilnResult(KILN_CALL* open_module)(KilnOwner owner, KilnStr name, KilnHooksModule* out);
    KilnResult(KILN_CALL* module_scan)(uintptr_t module_base, KilnStr pattern, uintptr_t* out, uint32_t cap,
                                       uint32_t* count);

    /* ======== the Native tier through the Gate (since 0.2.0-dev.32): check header.size covers each member ========
     * write_owned: writes n bytes at addr for `owner`, as kiln.gate's raw entry of that owner. For an owner built before
     * the Gate (generation 0, and every owner while kiln.gate is not running) it lands now, on any thread, with write's
     * results (KILN_OK; KILN_ERR_UNAVAILABLE: the range overlaps code a Kiln service protects; KILN_ERR_NOT_FOUND: the
     * memory cannot be written), never refused for the memory's class (recorded with it). When the owner goes it is
     * reverted if the memory still holds these bytes, else kept and reported "drifted"; a hot reload of the same mod keeps
     * it. For an owner built for the Gate (generation 1) it is kiln.gate's RAW_WRITE: on the raw world's thread at once
     * (KILN_ERR_UNAVAILABLE when the Gate refuses it: not game data, gate:raw_unsafe, or inside a Kiln field,
     * gate:raw_covered), elsewhere at the Gate's next turn (KILN_OK; a refusal is in the Gate's report and kiln.log); at
     * most 4096 bytes then (KILN_ERR_INVALID_ARGUMENT). KILN_ERR_INVALID_ARGUMENT: owner 0, src NULL, n 0.
     *
     * read_owned: copies n bytes at addr for `owner`: a Gate raw view (SEH-guarded, classified, counted against the
     * owner's frame-read budget, never journaled). KILN_ERR_NOT_FOUND: unreadable or unmapped memory, or the budget is
     * strict and spent; KILN_ERR_REVOKED: the owner is gone; KILN_ERR_INVALID_ARGUMENT: owner 0, dst NULL, n 0 or over
     * 1 MiB. Any thread. */
    KilnResult(KILN_CALL* write_owned)(KilnOwner owner, uintptr_t addr, const void* src, size_t n);
    KilnResult(KILN_CALL* read_owned)(KilnOwner owner, uintptr_t addr, void* dst, size_t n);

    /* note_owned (since 0.2.0-dev.32 round 3, lane G5b): n bytes the caller ALREADY wrote at addr for `owner`, recorded as
     * kiln.gate's raw entry of that owner with the bytes before and after, as write_owned's write would be; nothing is
     * written. For a host whose own writes must stay its own (a hosted loader that never lifts page protection, SET; one
     * that copies with its own guard, Shroudtopia's memory helpers; an in-place write found afterwards by comparing,
     * EMF's get_component pointers): the value lands exactly as before, and the Gate names, journals and reports it.
     * removal: KILN_GATE_REMOVAL_REVERT (or DEFAULT): when the owner goes the bytes before come back if the memory still
     * holds `after` (compare-before-write; else kept, reported "drifted"); KILN_GATE_REMOVAL_KEEP: they stay (the host
     * puts them back itself). Repeated notes of one owner at one address make one row (the first `before`, the last
     * `after`, a count). source: the report's label for the row ("emf get_component CurrentTransform"), may be empty.
     * KILN_OK: recorded at the raw world's next Gate turn. KILN_ERR_INVALID_ARGUMENT: owner 0, before or after NULL, n 0
     * or over 4096, a bad removal; KILN_ERR_REVOKED: an owner the Gate cannot name; KILN_ERR_BUFFER_TOO_SMALL: the
     * Gate's queue is full; KILN_ERR_UNAVAILABLE: kiln.gate is not running (nothing recorded). The bytes are copied
     * under a fault guard (KILN_ERR_NOT_FOUND when before or after cannot be read). Any thread, never waits for a turn. */
    KilnResult(KILN_CALL* note_owned)(KilnOwner owner, uintptr_t addr, const void* before, const void* after, size_t n,
                                      uint32_t removal, KilnStr source);
} KilnHooksApi;

#ifdef __cplusplus
}
static_assert(offsetof(KilnHooksApi, mid2_checked) == 256, "checked installation is appended at 256");
static_assert(offsetof(KilnHooksApi, validate_typed) == 264, "validate_typed is appended at 264");
static_assert(offsetof(KilnHooksApi, sig_status) == 272, "sig_status is appended at 272");
static_assert(offsetof(KilnHooksApi, typed_install_ready) == 280, "typed_install_ready is appended at 280");
static_assert(offsetof(KilnHooksApi, detour_typed_checked) == 288, "detour_typed_checked is appended at 288");
static_assert(offsetof(KilnHooksApi, read_original) == 296, "read_original is appended at 296");
static_assert(offsetof(KilnHooksApi, code_state) == 304, "code_state is appended at 304");
static_assert(offsetof(KilnHooksApi, open_module) == 312, "open_module is appended at 312");
static_assert(offsetof(KilnHooksApi, module_scan) == 320, "module_scan is appended at 320");
static_assert(offsetof(KilnHooksApi, write_owned) == 328, "write_owned is appended at 328");
static_assert(offsetof(KilnHooksApi, read_owned) == 336, "read_owned is appended at 336");
static_assert(offsetof(KilnHooksApi, note_owned) == 344, "note_owned is appended at 344");
static_assert(sizeof(KilnHooksApi) == 352, "KilnHooksApi is 352 bytes");
static_assert(sizeof(KilnHooksModule) == 48, "KilnHooksModule is 48 bytes");
#else
_Static_assert(offsetof(KilnHooksApi, read_original) == 296, "read_original is appended at 296");
_Static_assert(offsetof(KilnHooksApi, code_state) == 304, "code_state is appended at 304");
_Static_assert(offsetof(KilnHooksApi, open_module) == 312, "open_module is appended at 312");
_Static_assert(offsetof(KilnHooksApi, module_scan) == 320, "module_scan is appended at 320");
_Static_assert(offsetof(KilnHooksApi, write_owned) == 328, "write_owned is appended at 328");
_Static_assert(offsetof(KilnHooksApi, read_owned) == 336, "read_owned is appended at 336");
_Static_assert(offsetof(KilnHooksApi, note_owned) == 344, "note_owned is appended at 344");
_Static_assert(sizeof(KilnHooksApi) == 352, "KilnHooksApi is 352 bytes");
_Static_assert(sizeof(KilnHooksModule) == 48, "KilnHooksModule is 48 bytes");
#endif

#endif /* KILN_HOOKS_H */
