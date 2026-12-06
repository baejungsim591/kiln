// SPDX-License-Identifier: MIT
// kiln.hooks: the v1/v2 service table. Hooks live in the registry engine (hooks_chain.h: one physical detour per
// target, every handler a link in an ordered chain); this file is the C table around it: ABI argument handling, the
// v1 functions on top of the engine, SEH-guarded memory read/write, auto-restoring byte patches, image pattern scan,
// sigdb symbol/constant lookup (core + mod-shipped fragments), and the hook map (state/hooks.json).
// gate: binder raw (the Native tier, D7: read/write/patch answer through kiln.gate's raw tier, hooks_gate.cpp; the chain stays behaviour)
//
// The Native tier (dev.32 round 3, the Gate): read, write, patch, unpatch, write_owned and read_owned keep their
// signatures and answer through the Native tier (NativeTier, hooks_internal.h; hooks_gate.cpp in kiln-core): a write or a
// patch still lands when it is made and is recorded as its owner's raw entry in kiln.gate, a read is a Gate raw view.
// Without the Native tier (host tests, a test build that links kiln.hooks alone) they are what they were before the Gate.
//
// In-core service: registered with KILN_SERVICE, picked up by the CMake glob.
//
// Notes:
//  - The registry never removes a physical detour (removing one while threads run is riskier than an empty chain that
//    just reaches the original): revoking leaves the chain without the owner's links, atomically.
//  - The first link on a target stops the other threads while the detour is written and moves any thread paused inside the
//    replaced bytes (hooks_chain.cpp, enable_detour); later links on it stop nothing.
//  - hooks.json is written at boot end, at the first world, and when links change (at most once per second).
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "../common.h"
#include "../image.h"
#include "../log.h"
#include "../module_place.h"
#include "../registry.h"
#include "../sigdb.h"
#include "../tick.h"
#include "hooks_chain.h"
#include "hooks_code.h"
#include "hooks_patch_policy.h"
#include "hooks_fingerprint.h"
#include "hooks_internal.h"
#include "hooks_modules.h"
#include "service.h"
#include "services/kiln_gate.h"
#include "services/kiln_hooks.h"

// kiln.caps (caps.cpp): a mod fragment's features are capability rows while it is loaded
namespace kiln::caps {
void fragment_rows(std::string_view id);
void fragment_gone(std::string_view id);
}  // namespace kiln::caps

namespace kiln::hooks {
namespace seh {
bool copy(void* dst, const void* src, size_t n);
}  // namespace seh
namespace {

struct Patch {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    uintptr_t addr = 0;
    std::vector<uint8_t> original;
    uint64_t code_token = 0;
    bool via_gate = false;  // made by kiln.gate's raw tier (a RAW_PATCH): restored when its owner retires
};

// Process lifetime, just like the installed detours.
std::vector<Patch>& patches() {
    static auto& p = *new std::vector<Patch>;
    return p;
}
std::mutex g_mutex;  // patches
std::atomic<KilnHandle> g_next_handle{1};  // patch handles: small numbers; link handles carry their index in the high half

// Nothing may escape a C ABI function or a thread-pool callback: runs `f`, and on an exception (bad_alloc, a json error)
// logs once per site and returns `fallback`.
template <class R, class F>
R guarded(const char* what, std::atomic<bool>& once, R fallback, F&& f) noexcept {
    const auto report = [&](const char* detail) noexcept {
        if (once.exchange(true)) return;
        try {
            KLOG_E("hooks: %s failed: %s", what, detail);
        } catch (...) {
            // Logging an allocation failure can itself require memory.
        }
    };
    try {
        return f();
    } catch (const std::exception& e) {
        report(e.what());
    } catch (...) {
        report("unknown exception");
    }
    return fallback;
}
#define KILN_GUARD(what, fallback, ...)                                                                                \
    do {                                                                                                               \
        static std::atomic<bool> once_{false};                                                                         \
        return guarded(what, once_, static_cast<KilnResult>(fallback), [&]() -> KilnResult { __VA_ARGS__ });          \
    } while (0)

// ---- memory ----
bool poke(uintptr_t addr, const void* bytes, size_t n) {
    if (!addr || n == 0) return false;
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), n, PAGE_EXECUTE_READWRITE, &old)) return false;
    const bool ok = seh::copy(reinterpret_cast<void*>(addr), bytes, n);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), n);
    DWORD tmp = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), n, old, &tmp);
    return ok;
}

// write() has no owner: its refusals count as this requester's.
constexpr uint64_t kNoOwner = ~uint64_t{0};

// The code lock held. True when [addr, addr + n) overlaps code a Kiln service protected for its engine calls
// (kiln.internal.hooks, ../hooks_protect_internal.h): the caller refuses with KILN_ERR_UNAVAILABLE before it reads the
// old bytes or writes one. One kiln.log line at the 1st, 2nd, 4th, 8th, ... refusal of one requester over one protected
// range; the requester's name is looked up only for that line.
bool protected_refusal(const char* what, uint64_t requester, uintptr_t addr, size_t n) {
    auto* p = code::registry().protected_overlap_locked(addr, n);
    if (!p) return false;
    const uint64_t count = code::Registry::count_refusal_locked(*p, requester);
    if (!code::Registry::log_refusal(count)) return true;
    const std::string who = requester == kNoOwner ? std::string() : reg::owner_name(requester);
    char at[48];
    if (addr >= image().base && addr - image().base < image().size)
        std::snprintf(at, sizeof at, "rva 0x%llx", static_cast<unsigned long long>(addr - image().base));
    else
        std::snprintf(at, sizeof at, "0x%llx", static_cast<unsigned long long>(addr));
    KLOG_W("hooks: %s of %zu byte(s) at %s%s%s refused, nothing written: it overlaps code that %s protected for an engine "
           "call (%s)%s",
           what, n, at, who.empty() ? "" : " by ", who.c_str(), reg::owner_name(p->owner).c_str(), p->reason.c_str(),
           code::Registry::refusal_tail(count).c_str());
    return true;
}

// ---- table functions ----
uintptr_t KILN_CALL h_image_base(void) { return image().base; }
size_t KILN_CALL h_image_size(void) { return image().size; }

KilnResult KILN_CALL h_symbol(KilnStr name, uintptr_t* out) {
    return sigdb::any_symbol(sv(name), out) ? KILN_OK : KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL h_constant(KilnStr name, int64_t* out) {
    return sigdb::any_constant(sv(name), out) ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL h_scan(KilnStr pattern, uintptr_t* out, uint32_t cap, uint32_t* count) {
    sigdb::Pattern p;
    std::string err;
    if (!sigdb::parse_pattern(sv(pattern), p, err)) return KILN_ERR_INVALID_ARGUMENT;
    // The exe file's code (sigdb.h), so another engine's hooks don't hide a match; the hits are live addresses.
    const auto hits = sigdb::scan_code(p, cap ? size_t{cap} + 1 : 64u);
    if (hits.empty()) {
        if (count) *count = 0;
        return KILN_ERR_NOT_FOUND;
    }
    const uint32_t writable = out ? std::min<uint32_t>(cap, static_cast<uint32_t>(hits.size())) : 0;
    for (uint32_t i = 0; i < writable; ++i) out[i] = hits[i];
    if (count) *count = writable;
    return hits.size() > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnResult KILN_CALL h_scan_hole(KilnStr pattern, uintptr_t match, KilnStr hole, int64_t* out) {
    sigdb::Pattern p;
    std::string err;
    if (!sigdb::parse_pattern(sv(pattern), p, err)) return KILN_ERR_INVALID_ARGUMENT;
    if (match < image().base || match >= image().base + image().size) return KILN_ERR_INVALID_ARGUMENT;
    return sigdb::hole_value_at(p, match, sv(hole), out) ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL h_load_symbols(KilnOwner owner, KilnStr modid, KilnStr json_path, KilnHooksSigSummary* summary) {
    const std::string id(sv(modid));
    const std::string path(sv(json_path));
    if (id.empty() || path.empty()) return KILN_ERR_INVALID_ARGUMENT;
    sigdb::FragmentSummary fs;
    std::string err;
    const auto report = paths().logs / (L"sigdb-" + to_wide(id) + L".json");
    if (!sigdb::load_fragment(id, to_wide(path), report, &fs, &err, owner)) {  // owner: whose entry refusals hold it
        KLOG_W("hooks: mod %s symbols rejected: %s", id.c_str(), err.c_str());
        return KILN_ERR_INVALID_ARGUMENT;
    }
    KLOG_I("hooks: mod %s symbols: %zu/%zu symbols, %zu/%zu constants, %zu/%zu features (%.1f ms)", id.c_str(),
           fs.symbols_ok, fs.symbols, fs.constants_ok, fs.constants, fs.features_ok, fs.features, fs.ms);
    for (const std::string& problem : fs.problems) KLOG_W("hooks: mod %s symbol %s", id.c_str(), problem.c_str());
    chain::refresh_symbols();  // hooked addresses may have a name now
    caps::fragment_rows(id);   // "sig/<id>/<Name>" rows, as Kiln's own described symbols have (Capabilities.Is)
    if (summary && summary->size >= sizeof(KilnHooksSigSummary)) {
        summary->symbols = static_cast<uint32_t>(fs.symbols);
        summary->symbols_ok = static_cast<uint32_t>(fs.symbols_ok);
        summary->constants = static_cast<uint32_t>(fs.constants);
        summary->constants_ok = static_cast<uint32_t>(fs.constants_ok);
        summary->features = static_cast<uint32_t>(fs.features);
        summary->features_ok = static_cast<uint32_t>(fs.features_ok);
    }
    return KILN_OK;
}

KilnResult KILN_CALL h_unload_symbols(KilnStr modid) {
    caps::fragment_gone(sv(modid));
    if (!sigdb::unload_fragment(sv(modid))) return KILN_ERR_NOT_FOUND;
    chain::refresh_symbols();
    return KILN_OK;
}

// The Native tier (hooks_gate.cpp, kiln-core): null in a build that links kiln.hooks alone
std::atomic<const NativeTier*> g_tier{nullptr};
const NativeTier* tier() { return g_tier.load(std::memory_order_acquire); }

// The caller of a table function: the module whose code called it (the old read/write name no owner)
#if defined(_MSC_VER) && !defined(__clang__)
#define KILN_HOOKS_CALLER() _ReturnAddress()
#else
#define KILN_HOOKS_CALLER() __builtin_return_address(0)
#endif

KilnResult KILN_CALL h_read(uintptr_t addr, void* dst, size_t n) {
    const void* caller = KILN_HOOKS_CALLER();
    if (!dst || n == 0) return KILN_ERR_INVALID_ARGUMENT;
    // the Native tier's back-end allocates (a module's first read makes its caller row): guarded like write (review of R1-04)
    KILN_GUARD("read", KILN_ERR_INTERNAL, {
        if (const NativeTier* t = tier()) return t->read(caller, 0, addr, dst, n);
        return copy_bytes(dst, addr, n) ? KILN_OK : KILN_ERR_NOT_FOUND;
    });
}

KilnResult KILN_CALL h_write(uintptr_t addr, const void* src, size_t n) {
    const void* caller = KILN_HOOKS_CALLER();
    if (!src || n == 0) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("write", KILN_ERR_INTERNAL, {
        if (const NativeTier* t = tier()) return t->write(caller, 0, addr, src, n);
        return write_bytes(addr, src, n, 0);
    });
}

// the Native tier through the Gate (0.2.0-dev.32 round 3): the owner's own read and write
KilnResult KILN_CALL h_write_owned(KilnOwner owner, uintptr_t addr, const void* src, size_t n) {
    if (!owner || !src || n == 0) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("write_owned", KILN_ERR_INTERNAL, {
        if (const NativeTier* t = tier()) return t->write(nullptr, owner, addr, src, n);
        return write_bytes(addr, src, n, owner);
    });
}
KilnResult KILN_CALL h_read_owned(KilnOwner owner, uintptr_t addr, void* dst, size_t n) {
    if (!owner || !dst || n == 0 || n > (size_t{1} << 20)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("read_owned", KILN_ERR_INTERNAL, {
        if (const NativeTier* t = tier()) return t->read(nullptr, owner, addr, dst, n);
        return copy_bytes(dst, addr, n) ? KILN_OK : KILN_ERR_NOT_FOUND;
    });
}
// note_owned (G5b): a write the caller already made, recorded as the owner's raw entry; without the Native tier (a test
// build of kiln.hooks alone, a core without kiln.gate) nothing records it
KilnResult KILN_CALL h_note_owned(KilnOwner owner, uintptr_t addr, const void* before, const void* after, size_t n,
                                  uint32_t removal, KilnStr source) {
    if (!owner || !before || !after || n == 0 || n > 4096 || removal > KILN_GATE_REMOVAL_KEEP ||
        (source.len && !source.ptr) || source.len > 256)
        return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("note_owned", KILN_ERR_INTERNAL, {
        if (const NativeTier* t = tier()) return t->noted(owner, addr, before, after, n, removal, source);
        return KILN_ERR_UNAVAILABLE;
    });
}

code::Image code_image() {
    const auto& i = image();
    return {i.base, i.size, reinterpret_cast<uintptr_t>(i.text), i.text_size, &sigdb::file_bytes,
        +[](uintptr_t a, uint8_t* out, size_t n) { return seh::copy(out, reinterpret_cast<const void*>(a), n); }};
}
KilnResult KILN_CALL h_read_original(uintptr_t address, void* out, size_t size) {
    KILN_GUARD("read_original", KILN_ERR_INTERNAL, return code::read_original(code_image(), address, out, size););
}
KilnResult KILN_CALL h_code_state(uintptr_t address, size_t size, uint32_t* state, uint64_t* generation) {
    KILN_GUARD("code_state", KILN_ERR_INTERNAL,
               return code::registry().code_state(code_image(), address, size, state, generation););
}

// restore + drop a patch; g_mutex held
void restore_patch_locked(std::vector<Patch>::iterator it) {
    auto code_guard = code::registry().lock();
    code::registry().remove_locked(it->code_token);  // before the bytes go back (hooks_code.h add_locked)
    poke(it->addr, it->original.data(), it->original.size());
    patches().erase(it);
}

KilnResult KILN_CALL h_patch(KilnOwner owner, uintptr_t addr, const void* bytes, size_t n, KilnHandle* out) {
    if (!bytes || n == 0 || n > 4096) return KILN_ERR_INVALID_ARGUMENT;
    KilnHandle h = 0;
    std::vector<uint8_t> original;
    const KilnResult rc = patch_bytes(owner, addr, bytes, n, &h, false, &original);
    if (rc == KILN_OK) {
        if (out) *out = h;
        // recorded as the owner's raw entry (the patch landed now, as before the Gate). The record allocates (its caller
        // row, the note, the Gate queue): a failure keeps the landed patch's KILN_OK, as a write's after its bytes landed
        // (review of R1-04: nothing escapes the C ABI)
        if (const NativeTier* t = tier()) {
            static std::atomic<bool> once{false};
            guarded("patch record", once, static_cast<KilnResult>(KILN_OK), [&]() -> KilnResult {
                t->patched(owner, addr, original.data(), static_cast<const uint8_t*>(bytes), n, h);
                return KILN_OK;
            });
        }
    }
    return rc;
}

}  // namespace

// ---- the memory members' bodies (hooks_internal.h): the Native tier (hooks_gate.cpp) calls them as its back-end ----
void set_native_tier(const NativeTier* t) { g_tier.store(t, std::memory_order_release); }

bool copy_bytes(void* dst, uintptr_t src, size_t n) { return seh::copy(dst, reinterpret_cast<const void*>(src), n); }

KilnResult write_bytes(uintptr_t addr, const void* src, size_t n, KilnOwner requester, std::string* before) {
    if (!src || n == 0) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("write", KILN_ERR_INTERNAL, {
        if (before) before->resize(n);
        auto code_guard = code::registry().lock();
        if (protected_refusal("write", requester ? requester : kNoOwner, addr, n)) return KILN_ERR_UNAVAILABLE;
        if (before && !copy_bytes(before->data(), addr, n)) before->clear();
        const bool ok = poke(addr, src, n);
        code::registry().touch_locked();  // not a patch: its bytes stay unowned (FOREIGN); a failed copy may have changed some
        return ok ? KILN_OK : KILN_ERR_NOT_FOUND;
    });
}

KilnResult patch_bytes(KilnOwner owner, uintptr_t addr, const void* bytes, size_t n, KilnHandle* out, bool via_gate,
                       std::vector<uint8_t>* original_out) {
    if (!bytes || n == 0 || n > 4096) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("patch", KILN_ERR_INTERNAL, {
        std::vector<uint8_t> original(n), installed(n);
        std::lock_guard lock(g_mutex);
        // A revoked owner patches nothing (bugs-1206). Under g_mutex, which revoke_owner takes for the patches: a patch
        // racing its owner's revoke lands before the revoke_owner that follows the revoke (and is restored by it) or is
        // refused.
        if (!reg::owner_alive(owner)) return KILN_ERR_REVOKED;
        auto code_guard = code::registry().lock();
        if (protected_refusal("patch", owner, addr, n)) return KILN_ERR_UNAVAILABLE;
        if (!seh::copy(original.data(), reinterpret_cast<const void*>(addr), n)) return KILN_ERR_NOT_FOUND;
        if (!seh::copy(installed.data(), bytes, n)) return KILN_ERR_INTERNAL;
        // Everything that can fail to allocate is done before the bytes change.
        if (patches().size() == patches().capacity())
            patches().reserve(std::max<size_t>(1, patches().capacity() * 2));
        const auto token = code::registry().add_locked(addr, original, installed, true);
        if (!poke(addr, installed.data(), n)) {
            code::registry().remove_locked(token);
            return KILN_ERR_INTERNAL;
        }
        const KilnHandle handle = g_next_handle.fetch_add(1);
        if (original_out) *original_out = original;
        patches().push_back(Patch{handle, owner, addr, std::move(original), token, via_gate});
        if (out) *out = handle;
        KLOG_I("hooks: patch %zu bytes at rva 0x%llx (handle %llu, owner %llu)", n,
               static_cast<unsigned long long>(addr - image().base), static_cast<unsigned long long>(handle),
               static_cast<unsigned long long>(owner));
        return KILN_OK;
    });
}

KilnResult unpatch_bytes(KilnHandle h, const char* outcome) {
    {
        std::lock_guard lock(g_mutex);
        auto it = std::find_if(patches().begin(), patches().end(), [&](const Patch& p) { return p.handle == h; });
        if (it == patches().end()) return KILN_ERR_NOT_FOUND;
        restore_patch_locked(it);
    }
    if (const NativeTier* t = tier(); t && outcome) t->restored(h, outcome);
    return KILN_OK;
}

uint64_t code_changes_generation() { return code::registry().changes(); }

size_t code_changes(uint8_t* out, size_t capacity, uint64_t* generation) {
    return code::registry().code_changes(code_image(), out, capacity, generation);
}

size_t restore_gate_patches(KilnOwner owner) {
    std::vector<KilnHandle> gone;
    {
        std::lock_guard lock(g_mutex);
        auto& ps = patches();
        for (auto it = ps.begin(); it != ps.end();) {
            if (it->owner == owner && it->via_gate) {
                gone.push_back(it->handle);
                auto code_guard = code::registry().lock();
                code::registry().remove_locked(it->code_token);  // before the bytes go back (hooks_code.h add_locked)
                poke(it->addr, it->original.data(), it->original.size());
                it = ps.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (const NativeTier* t = tier())
        for (KilnHandle h : gone) t->restored(h, "restored");
    return gone.size();
}
namespace {

KilnResult KILN_CALL h_unpatch(KilnHandle h) { return unpatch_bytes(h, "unpatched"); }

// ---- modules opened for hooks (open_module, since 0.2.0-dev.29.19) ----
// A hook may go into the game's image, or into the executable sections of a module a caller opened: another mod's DLL
// or a loader's DLL (Creative Mode's creative.dll under kiln-flame). An opened module is pinned (GetModuleHandleEx PIN):
// the registry never removes a physical detour, so the code a detour was written into must outlive the process's
// hooks. Process lifetime, like the detours.
struct OpenModule {
    std::string name;  // file name as loaded
    uintptr_t base = 0;
    modules::ModuleCode code;
};
std::mutex g_modules_mutex;  // opened(); never held across a loader call
std::vector<OpenModule>& opened() {
    static auto& v = *new std::vector<OpenModule>;
    return v;
}

bool in_image(uintptr_t a) { return a >= image().base && a < image().base + image().size; }

bool in_opened_code(uintptr_t a) {
    std::lock_guard lock(g_modules_mutex);
    for (const OpenModule& m : opened())
        if (a >= m.base && modules::in_code(m.code, a - m.base)) return true;
    return false;
}

// The module's file name, and in *path_text its file as the overlap lines name it (module_place.h).
std::string module_file_name(HMODULE h, std::string* path_text = nullptr) {
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(h, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    std::wstring w(path, n);
    if (path_text) *path_text = module_path_text(to_utf8(w), u8(paths().game));
    const size_t slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w.erase(0, slash + 1);
    return to_utf8(w);
}

void fill_module(KilnHooksModule* out, uintptr_t base, const modules::ModuleCode& code, uint32_t flags) {
    out->flags = flags;
    out->base = base;
    out->image_size = code.size_of_image;
    out->code_lo = base + code.code.front().rva;
    out->code_hi = out->code_lo;
    for (const modules::CodeRange& r : code.code) {
        out->code_lo = std::min<uintptr_t>(out->code_lo, base + r.rva);
        out->code_hi = std::max<uintptr_t>(out->code_hi, base + r.rva + r.size);
    }
    out->code_sections = static_cast<uint32_t>(code.code.size());
    out->reserved = 0;
}

KilnResult open_module(KilnOwner owner, const std::string& name, KilnHooksModule* out) {
    // Our own reference while we look (given back below), so the module cannot unload under the checks. Never loads it.
    HMODULE h = nullptr;
    if (!GetModuleHandleExW(0, to_wide(name).c_str(), &h) || !h) return KILN_ERR_NOT_FOUND;
    struct Ref {
        HMODULE h;
        ~Ref() { FreeLibrary(h); }
    } ref{h};
    const uintptr_t base = reinterpret_cast<uintptr_t>(h);
    {
        std::lock_guard lock(g_modules_mutex);
        for (const OpenModule& m : opened())
            if (m.base == base) return fill_module(out, base, m.code, KILN_HOOKS_MODULE_PINNED), KILN_OK;
    }
    uint8_t headers[4096];
    modules::ModuleCode code;
    std::string err;
    if (!seh::copy(headers, reinterpret_cast<const void*>(base), sizeof headers) ||
        !modules::parse_code(headers, sizeof headers, code, err)) {
        KLOG_W("hooks: %s cannot be opened for hooks: %s", name.c_str(), err.empty() ? "its headers cannot be read" : err.c_str());
        return KILN_ERR_INVALID_ARGUMENT;
    }
    if (h == GetModuleHandleW(nullptr)) return fill_module(out, base, code, KILN_HOOKS_MODULE_GAME), KILN_OK;
    std::string path_text;
    const std::string file = module_file_name(h, &path_text);
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&in_opened_code), &self);
    if (h == self || modules::kiln_own_name(file)) {
        KLOG_W("hooks: %s asked to open %s for hooks: Kiln's own modules are no hook targets (use their APIs)",
               reg::owner_name(owner).c_str(), file.c_str());
        return KILN_ERR_UNAVAILABLE;
    }
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(base), &pinned) ||
        pinned != h) {
        KLOG_W("hooks: %s cannot be opened for hooks: pinning it failed (error %lu)", file.c_str(),
               static_cast<unsigned long>(GetLastError()));
        return KILN_ERR_UNAVAILABLE;
    }
    bool first = true;
    {
        std::lock_guard lock(g_modules_mutex);
        for (const OpenModule& m : opened()) first = first && m.base != base;  // another thread opened it meanwhile
        if (first) opened().push_back(OpenModule{file, base, code});
    }
    fill_module(out, base, code, KILN_HOOKS_MODULE_PINNED);
    if (first)
        KLOG_I("hooks: %s%s opened for hooks by %s: base 0x%llx, %u bytes, %u code section(s) at 0x%llx..0x%llx; pinned, it "
               "stays loaded until the game exits",
               file.c_str(), module_place_suffix(path_text).c_str(), reg::owner_name(owner).c_str(),
               static_cast<unsigned long long>(base), code.size_of_image,
               out->code_sections, static_cast<unsigned long long>(out->code_lo - base),
               static_cast<unsigned long long>(out->code_hi - base));
    return KILN_OK;
}

KilnResult KILN_CALL h_open_module(KilnOwner owner, KilnStr name, KilnHooksModule* out) {
    if (!out || out->size < sizeof(KilnHooksModule) || !name.ptr || name.len == 0 || name.len > 1024)
        return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("open_module", KILN_ERR_INTERNAL, return open_module(owner, std::string(sv(name)), out););
}

KilnResult KILN_CALL h_module_scan(uintptr_t module_base, KilnStr pattern, uintptr_t* out, uint32_t cap, uint32_t* count) {
    if (count) *count = 0;
    sigdb::Pattern p;
    std::string err;
    if (!sigdb::parse_pattern(sv(pattern), p, err)) return KILN_ERR_INVALID_ARGUMENT;
    modules::ModuleCode code;
    {
        std::lock_guard lock(g_modules_mutex);
        bool found = false;
        for (const OpenModule& m : opened())
            if (m.base == module_base) code = m.code, found = true;
        if (!found) return KILN_ERR_INVALID_ARGUMENT;
    }
    KILN_GUARD("module_scan", KILN_ERR_INTERNAL, {
        const size_t limit = cap ? size_t{cap} + 1 : 64u;
        std::vector<uintptr_t> hits;
        std::vector<uint8_t> bytes;
        for (const modules::CodeRange& r : code.code) {
            // The live bytes, a page at a time: a page that cannot be read stays zero (it matches no literal byte run).
            bytes.assign(r.size, 0);
            const uintptr_t at = module_base + r.rva;
            for (size_t off = 0; off < r.size; off += 4096)
                seh::copy(bytes.data() + off, reinterpret_cast<const void*>(at + off), std::min<size_t>(4096, r.size - off));
            for (const uint8_t* m : sigdb::scan(p, bytes.data(), bytes.data() + bytes.size(), limit - hits.size()))
                hits.push_back(at + static_cast<uintptr_t>(m - bytes.data()));
            if (hits.size() >= limit) break;
        }
        if (hits.empty()) return KILN_ERR_NOT_FOUND;
        const uint32_t writable = out ? std::min<uint32_t>(cap, static_cast<uint32_t>(hits.size())) : 0;
        for (uint32_t i = 0; i < writable; ++i) out[i] = hits[i];
        if (count) *count = writable;
        return hits.size() > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
    });
}

// ---- hooks (the registry engine does the work) ----
// The game's image, or the code of a module opened with open_module; everything else stays refused.
bool valid_target(uintptr_t target) { return in_image(target) || in_opened_code(target); }

chain::Order order_of(const KilnHookOrder* o) {
    chain::Order r;
    // read as far as the caller's `size` covers: a plugin built before `flags` was appended passes the smaller size
    constexpr uint32_t kBase = static_cast<uint32_t>(offsetof(KilnHookOrder, flags));
    if (o && o->size >= kBase) {
        r.priority = o->priority;
        r.label = std::string(sv(o->label));
        r.before = std::string(sv(o->before));
        r.after = std::string(sv(o->after));
        if (o->size >= kBase + sizeof(o->flags)) r.newest_first = (o->flags & KILN_HOOK_NEWEST_FIRST) != 0;
    }
    return r;
}

KilnResult KILN_CALL h_detour(KilnOwner owner, uintptr_t target, int32_t priority, KilnDetourFn fn, void* user,
                              KilnHandle* out) {
    if (!fn || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("detour", KILN_ERR_INTERNAL, return chain::install_v1(owner, target, priority, fn, user, out););
}

KilnResult KILN_CALL h_mid(KilnOwner owner, uintptr_t target, int32_t priority, KilnMidFn fn, void* user,
                           KilnHandle* out) {
    if (!fn || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("mid", KILN_ERR_INTERNAL, chain::Order o; o.priority = priority;
               return chain::install_mid(owner, target, o, fn, user, out););
}

uintptr_t KILN_CALL h_call_original(KilnHookCall* call) { return chain::call_original_v1(call); }

KilnResult KILN_CALL h_raw_detour(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, void* fn,
                                  void** original, KilnHandle* out) {
    if (!fn || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("raw_detour", KILN_ERR_INTERNAL, return chain::install_raw(owner, target, order_of(order), fn, original, out););
}

uintptr_t KILN_CALL h_caller(KilnHandle h) { return chain::caller_of(h); }

KilnResult KILN_CALL h_detour2(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, uint32_t arg_count,
                               KilnDetourFn2 fn, void* user, KilnHandle* out) {
    if (!fn || arg_count > 12 || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("detour2", KILN_ERR_INTERNAL,
               return chain::install_structured(owner, target, order_of(order), arg_count, fn, user, out););
}

uintptr_t KILN_CALL h_call_original2(KilnHookCall2* call) { return chain::call_original2(call); }

KilnResult KILN_CALL h_mid2(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, KilnMidFn fn, void* user,
                            KilnHandle* out) {
    if (!fn || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    KILN_GUARD("mid2", KILN_ERR_INTERNAL, return chain::install_mid(owner, target, order_of(order), fn, user, out););
}

KilnResult KILN_CALL h_mid2_checked(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, KilnMidFn fn, void* user,
                                  KilnHandle* out, uint32_t* unchecked) {
    if (!fn || !unchecked || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    *unchecked = 0;
    KILN_GUARD("mid2_checked", KILN_ERR_INTERNAL, return chain::install_mid(owner, target, order_of(order), fn, user, out, unchecked););
}

// ---- typed links (dev.28) ----
// The positions a KilnSig describes (the sret buffer included), or -1 when it is malformed.
int sig_positions(const KilnSig* sig) {
    if (!sig || sig->size < sizeof(KilnSig)) return -1;
    if (sig->argc > KILN_SIG_MAX_ARGS || (sig->argc && !sig->args)) return -1;
    for (uint32_t i = 0; i < sig->argc; ++i) {
        const KilnSigArg& a = sig->args[i];
        if (a.kind < KILN_SIG_S8 || a.kind > KILN_SIG_BYVAL) return -1;
        if (a.kind == KILN_SIG_BYVAL && a.size == 0) return -1;
        if (a.name.len && !a.name.ptr) return -1;
    }
    if (sig->ret_kind > KILN_SIG_STRUCT) return -1;
    if (sig->sret > 1) return -1;
    if (sig->sret && (sig->ret_kind != KILN_SIG_STRUCT || sig->ret_size == 0)) return -1;
    if (!sig->sret && sig->ret_kind == KILN_SIG_STRUCT && sig->ret_size != 1 && sig->ret_size != 2 &&
        sig->ret_size != 4 && sig->ret_size != 8)
        return -1;
    const uint32_t positions = sig->argc + sig->sret;
    return positions > KILN_SIG_MAX_ARGS ? -1 : static_cast<int>(positions);
}

// Why the last detour_typed of this thread was refused for its descriptor (typed_refusal).
std::string& typed_refusal_text() {
    static thread_local std::string text;
    return text;
}

KilnResult copy_text(const std::string& text, char* buf, size_t cap, size_t* len) {
    if (len) *len = text.size();
    if (!buf || cap < text.size() + 1) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, text.data(), text.size());
    buf[text.size()] = 0;
    return KILN_OK;
}

// The descriptor against the function's code (chapter 06b §4.3, §9.7). KILN_OK when the hook may be installed.
KilnResult typed_check(uintptr_t target, const KilnSig* sig, const KilnHookOrder* order) {
    std::string& why = typed_refusal_text();
    why.clear();
    if (!in_image(target)) {  // a module opened with open_module: no exe code to check the descriptor against
        why = "typed hooks check their descriptor against the game exe's code, and this target is in another module (use a "
              "mid hook or a detour there)";
        char b[40];
        std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(target));
        const std::string label = order_of(order).label;
        KLOG_W("hooks: typed hook on %s refused: %s", label.empty() ? b : label.c_str(), why.c_str());
        return KILN_HOOKS_ERR_SIG_UNKNOWN;
    }
    sigdb::SigInfo info;
    const bool described = sigdb::sig_at(target, &info);
    std::string name = described ? info.symbol : order_of(order).label;
    if (name.empty()) {
        char b[40];
        std::snprintf(b, sizeof b, "rva 0x%llx", static_cast<unsigned long long>(target - image().base));
        name = b;
    }
    // A described symbol whose own descriptor does not fit this build is off for every typed hook.
    if (described && info.status != sigdb::SigStatus::Match) {
        why = info.symbol + ": " + (info.text.empty() ? std::string("its descriptor is not usable on this build") : info.text);
        KLOG_W("hooks: typed hook on %s refused: %s", name.c_str(), why.c_str());
        return info.status == sigdb::SigStatus::Mismatch ? KILN_HOOKS_ERR_SIG_MISMATCH : KILN_HOOKS_ERR_SIG_UNKNOWN;
    }
    fp::Fingerprint f;
    if (!sigdb::fingerprint(target, &f)) {
        f = fp::Fingerprint{};
        f.why = "the exe file's code is not available";
    }
    std::string text;
    const fp::Verdict v = fp::check(fp::shape_of(*sig), f, &text);
    // Preserve the named fingerprint refusal first; even a matching shape must equal the loaded descriptor.
    if (v == fp::Verdict::Match || (v == fp::Verdict::Unknown && described)) {
        if (described && !fp::compiled_matches(*sig, info.descriptor, &why)) return KILN_HOOKS_ERR_SIG_MISMATCH;
        return KILN_OK;
    }
    why = text;
    KLOG_W("hooks: typed hook on %s refused: %s", name.c_str(), why.c_str());
    return v == fp::Verdict::Mismatch ? KILN_HOOKS_ERR_SIG_MISMATCH : KILN_HOOKS_ERR_SIG_UNKNOWN;
}

KilnResult KILN_CALL h_sig_status(KilnStr symbol, uintptr_t* address, uint64_t* revision) {
    if (!address || !revision || !symbol.ptr || !symbol.len) return KILN_ERR_INVALID_ARGUMENT;
    *address = 0;
    KILN_GUARD("sig_status", KILN_ERR_INTERNAL, {
        sigdb::SigStatus status;
        std::string text;
        // A replacement racing this copy must invalidate any cached verdict.
        const auto before = sigdb::sig_revision();
        const bool found = sigdb::sig_status(sv(symbol), address, &status, &text);
        *revision = sigdb::sig_revision();
        if (before != *revision) return KILN_ERR_UNAVAILABLE;
        if (!found) { typed_refusal_text() = "no descriptor in the current resolver load"; return KILN_ERR_NOT_FOUND; }
        typed_refusal_text() = text;
        if (status == sigdb::SigStatus::Match && *address) return KILN_OK;
        return status == sigdb::SigStatus::Mismatch ? KILN_HOOKS_ERR_SIG_MISMATCH : KILN_HOOKS_ERR_SIG_UNKNOWN;
    });
}

KilnResult KILN_CALL h_validate_typed(KilnStr symbol, uintptr_t expected_address, uint64_t expected_revision, const KilnSig* sig) {
    if (sig_positions(sig) < 0) return KILN_ERR_INVALID_ARGUMENT;
    uintptr_t address = 0; uint64_t revision = 0;
    const auto status = h_sig_status(symbol, &address, &revision);
    if (status != KILN_OK) return status;
    if (address != expected_address || revision != expected_revision) return KILN_ERR_UNAVAILABLE;
    KILN_GUARD("validate_typed", KILN_ERR_INTERNAL, {
        const auto checked = typed_check(address, sig, nullptr);
        if (sigdb::sig_revision() != revision) return KILN_ERR_UNAVAILABLE;
        return checked;
    });
}

// 0: not now. 1: on the authoritative (or joined client's) Pre thread: a world runs, and a first detour on a target
// stops the player's game for its check, so the caller paces its installations. 2: no live world: nobody is playing.
uint32_t KILN_CALL h_typed_install_ready() {
    if (tick::typed_install_pre()) return 1;
    KilnSessionInfo s{}; s.size = sizeof s;
    if (tick::session(&s) != KILN_OK) return 0;
    for (auto w : s.worlds) if (w) return 0;
    return 2;
}

// detour_typed and detour_typed_checked: the same descriptor check and link; `unchecked` (the checked member) gives the
// first patch of a target mid2_checked's policy (hooks_chain.cpp, write_with_threads_stopped). Runs under the caller's
// guard.
KilnResult detour_typed_impl(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, const KilnSig* sig,
                             KilnTypedFn fn, void* user, KilnHandle* out, uint32_t* unchecked) {
    const int positions = sig_positions(sig);
    if (!fn || positions < 0 || !valid_target(target)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t nstack = positions > 4 ? static_cast<uint32_t>(positions - 4) : 0;
    const KilnResult checked = typed_check(target, sig, order);
    if (checked != KILN_OK) return checked;
    const KilnResult rc = chain::install_typed(owner, target, order_of(order), nstack, fn, user, out,
                                               sig->sret ? sig->ret_size : 0, unchecked);
    // the host's entry check refused the target (not where a function starts): typed_refusal says why
    if (rc == KILN_ERR_UNAVAILABLE && !chain::entry_refusal().empty()) typed_refusal_text() = chain::entry_refusal();
    return rc;
}

KilnResult KILN_CALL h_detour_typed(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, const KilnSig* sig,
                                    KilnTypedFn fn, void* user, KilnHandle* out) {
    KILN_GUARD("detour_typed", KILN_ERR_INTERNAL,
               return detour_typed_impl(owner, target, order, sig, fn, user, out, nullptr););
}

KilnResult KILN_CALL h_detour_typed_checked(KilnOwner owner, uintptr_t target, const KilnHookOrder* order,
                                            const KilnSig* sig, KilnTypedFn fn, void* user, KilnHandle* out) {
    KILN_GUARD("detour_typed_checked", KILN_ERR_INTERNAL, {
        uint32_t unchecked = 0;
        const KilnResult rc = detour_typed_impl(owner, target, order, sig, fn, user, out, &unchecked);
        return chain::checked_install_result(rc, unchecked);  // `unchecked` read after the installation ran
    });
}

KilnResult KILN_CALL h_typed_refusal(char* buf, size_t cap, size_t* len) {
    KILN_GUARD("typed_refusal", KILN_ERR_INTERNAL, return copy_text(typed_refusal_text(), buf, cap, len););
}

KilnResult KILN_CALL h_call_original_frame(KilnCallFrame* frame) { return chain::call_original_frame(frame); }

KilnResult KILN_CALL h_call_with_frame(uintptr_t fn, KilnCallFrame* frame, uint32_t nstack) {
    if (!fn || !frame || nstack > KILN_SIG_MAX_ARGS - 4 || (nstack && !frame->stack)) return KILN_ERR_INVALID_ARGUMENT;
    kiln_hk_call_frame(reinterpret_cast<void*>(fn), frame, nstack);
    return KILN_OK;
}

KilnResult KILN_CALL h_fingerprint(uintptr_t target, char* json, size_t cap, size_t* len) {
    if (!in_image(target)) return KILN_ERR_INVALID_ARGUMENT;  // the exe file's code only
    KILN_GUARD("fingerprint", KILN_ERR_INTERNAL, {
        fp::Fingerprint f;
        if (!sigdb::fingerprint(target, &f)) return KILN_ERR_INVALID_ARGUMENT;
        return copy_text(fp::to_json(f), json, cap, len);
    });
}

// ---- owner cleanup (dev.28) ----
KilnResult KILN_CALL h_subscribe_owner_retiring(KilnOwner observer, KilnOwnerRetiringFn fn, void* user, KilnHandle* out) {
    KILN_GUARD("subscribe_owner_retiring", KILN_ERR_INTERNAL, return reg::add_owner_retiring(observer, fn, user, out););
}
KilnResult KILN_CALL h_unsubscribe_owner_retiring(KilnHandle handle) {
    KILN_GUARD("unsubscribe_owner_retiring", KILN_ERR_INTERNAL, return reg::remove_owner_retiring(handle););
}

KilnResult KILN_CALL h_revoke(KilnHandle handle) {
    if (chain::is_link_handle(handle)) KILN_GUARD("revoke", KILN_ERR_INTERNAL, return chain::revoke(handle););
    return h_unpatch(handle);
}

KilnResult KILN_CALL h_revoke_owner(KilnOwner owner) {
    static std::atomic<bool> once{false};
    size_t removed = guarded("revoke_owner", once, size_t{0}, [&] { return chain::revoke_owner(owner); });
    std::vector<KilnHandle> restored;
    {
        std::lock_guard lock(g_mutex);
        auto& ps = patches();
        for (auto it = ps.begin(); it != ps.end();) {
            if (it->owner == owner) {
                auto code_guard = code::registry().lock();
                code::registry().remove_locked(it->code_token);  // before the bytes go back (hooks_code.h add_locked)
                poke(it->addr, it->original.data(), it->original.size());
                restored.push_back(it->handle);
                it = ps.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
    }
    if (const NativeTier* t = tier())  // their raw entries close (the Gate's report: restored)
        for (KilnHandle h : restored) t->restored(h, "restored");
    if (removed) KLOG_I("hooks: revoked %zu hook(s)/patch(es) of owner %llu", removed,
                        static_cast<unsigned long long>(owner));
    return KILN_OK;
}

KilnResult KILN_CALL h_stats(KilnHooksStats* out) {
    constexpr uint32_t kV1 = static_cast<uint32_t>(offsetof(KilnHooksStats, raw_links));  // the v1 layout's size
    constexpr uint32_t kV2 = static_cast<uint32_t>(offsetof(KilnHooksStats, links_used));  // dev.21's first v2 layout
    constexpr uint32_t kLinks = static_cast<uint32_t>(offsetof(KilnHooksStats, targets_cap));  // ... with links_used / links_cap
    if (!out || out->size < kV1) return KILN_ERR_INVALID_ARGUMENT;
    static std::atomic<bool> once{false};
    chain::Stats c;
    if (!guarded("stats", once, false, [&] { return c = chain::stats(), true; })) return KILN_ERR_INTERNAL;
    out->detour_targets = c.detour_targets;
    out->mid_targets = c.mid_targets;
    out->handlers = c.links;
    {
        std::lock_guard lock(g_mutex);
        out->patches = static_cast<uint32_t>(patches().size());
    }
    out->detour_calls = c.detour_calls;
    out->mid_calls = c.mid_calls;
    if (out->size >= kV2) {
        out->raw_links = c.raw_links;
        out->foreign_before = c.foreign_before;
        out->foreign_over = c.foreign_over;
        out->targets = c.targets;
    }
    if (out->size >= kLinks) {
        out->links_used = c.links_used;
        out->links_cap = c.links_cap;
    }
    if (out->size >= kLinks + sizeof(out->targets_cap)) out->targets_cap = c.targets_cap;
    return KILN_OK;
}

// ---- the hook map ----
std::vector<chain::ForeignSym> foreign_symbols() {
    std::vector<chain::ForeignSym> out;
    for (const sigdb::LiveDiff& d : sigdb::live_differs()) {
        chain::ForeignSym f;
        f.symbol = d.symbol;
        f.rva = d.address - image().base;
        if (d.bytes_ok) f.dest = chain::analyze(d.at, d.bytes);
        if (f.dest.own) continue;  // a Kiln module's own jump (a fragment resolved after Kiln hooked)
        out.push_back(std::move(f));
    }
    return out;
}

std::mutex g_map_mutex;  // one writer at a time
std::atomic<bool> g_map_enabled{false};  // after boot end: changes arm the timer
std::atomic<bool> g_timer_armed{false};
std::atomic<bool> g_world_seen{false};
HANDLE g_timer = nullptr;

KilnResult KILN_CALL h_map_json(char* buf, size_t cap, size_t* len) {
    KILN_GUARD("map_json", KILN_ERR_INTERNAL, {
        const std::string text = chain::map_text(foreign_symbols(), "query");
        if (len) *len = text.size();
        if (!buf || cap < text.size() + 1) return KILN_ERR_BUFFER_TOO_SMALL;
        std::memcpy(buf, text.data(), text.size());
        buf[text.size()] = 0;
        return KILN_OK;
    });
}

void CALLBACK on_map_timer(PVOID, BOOLEAN) {
    g_timer_armed.store(false, std::memory_order_release);
    static std::atomic<bool> once{false};
    guarded("the hook-map timer", once, false, [] {
        chain::sweep();
        write_map("change");
        return true;
    });
}

// Called by the engine with its mutex held: only arms a one-shot timer, so a burst of installs writes once.
void map_changed() {
    if (!g_map_enabled.load(std::memory_order_acquire)) return;
    if (g_timer_armed.exchange(true, std::memory_order_acq_rel)) return;
    // The previous one-shot timer has fired (it cleared g_timer_armed first): free it without waiting for its callback
    // (non-blocking delete; the callback takes the registry mutex, which our caller may hold).
    if (g_timer) DeleteTimerQueueTimer(nullptr, g_timer, nullptr), g_timer = nullptr;
    if (!CreateTimerQueueTimer(&g_timer, nullptr, &on_map_timer, nullptr, 1000, 0, WT_EXECUTEONLYONCE))
        g_timer_armed.store(false, std::memory_order_release);
}

void world_check();

void KILN_CALL on_world_event(const KilnWorldEvent* e, void*) {
    if (!e || e->event != KILN_WORLD_STARTED || g_world_seen.exchange(true)) return;
    static std::atomic<bool> once{false};
    guarded("the first-world hook check", once, false, [] {
        world_check();
        return true;
    });
}

// G14 (D13): every module outside Kiln that hooks a game function Kiln hooks (over Kiln's detour, or before it) is told to
// the Native tier, which names it in kiln.gate's report as an outside loader, best effort (another loader installed beside
// Kiln, or a DLL mod): seen after the fact, its writes only through the hook map and the drift probe
void note_outside_hookers() {
    const NativeTier* t = tier();
    if (!t || !t->outside) return;
    for (const chain::TargetInfo& ti : chain::targets()) {
        const std::string what = ti.symbol.empty() ? std::string("a game function Kiln hooks") : ti.symbol;
        auto tell = [&](const chain::Dest& d, const char* how) {
            if (d.own || d.module.empty()) return;
            const std::string detail = d.module + (d.path.empty() ? "" : " (" + d.path + ")") + " " + how + " " + what +
                                       ": installed beside Kiln, seen after the fact (state/hooks.json foreign rows, the drift probe)";
            t->outside(d.module.c_str(), detail.c_str());
        };
        if (ti.has_over) tell(ti.over, "hooks over Kiln's detour on");
        if (ti.has_before) tell(ti.before, "hooked before Kiln");
    }
}

void world_check() {
    chain::refresh_symbols();
    chain::sweep();
    const size_t over = chain::check_foreign();
    note_outside_hookers();
    chain::note_world_checked();
    const chain::Stats st = chain::stats();
    KLOG_I("hooks: first world: %u target(s), %u link(s); %zu hooked over by another module", st.targets, st.links, over);
    write_map("world");
}

// ---- wiring to sigdb / the owner registry ----
bool env_file_bytes(uintptr_t a, uint8_t* out, size_t n) { return sigdb::file_bytes(a, out, n); }
std::string env_symbol_at(uintptr_t a) { return sigdb::symbol_name_at(a); }
std::string env_owner_name(KilnOwner o) { return reg::owner_name(o); }

const KilnHooksApi kTable = {
    {sizeof(KilnHooksApi), KILN_HOOKS_VERSION},
    &h_image_base,
    &h_image_size,
    &h_symbol,
    &h_constant,
    &h_scan,
    &h_scan_hole,
    &h_load_symbols,
    &h_unload_symbols,
    &h_read,
    &h_write,
    &h_patch,
    &h_unpatch,
    &h_detour,
    &h_mid,
    &h_call_original,
    &h_revoke,
    &h_revoke_owner,
    &h_stats,
    // v2
    &h_raw_detour,
    &h_caller,
    &h_detour2,
    &h_call_original2,
    &h_mid2,
    &h_map_json,
    // typed links (dev.28)
    &h_detour_typed,
    &h_call_original_frame,
    &h_call_with_frame,
    &h_fingerprint,
    &h_typed_refusal,
    // owner cleanup (dev.28)
    &h_subscribe_owner_retiring,
    &h_unsubscribe_owner_retiring,
    // checked mid installation (dev.29, package 07)
    &h_mid2_checked,
    // typed safety extension (dev.29)
    &h_validate_typed,
    &h_sig_status,
    &h_typed_install_ready,
    // checked typed installation (dev.29)
    &h_detour_typed_checked,
    // original code (0.2.0-dev.29.19)
    &h_read_original,
    &h_code_state,
    // hooks inside other modules (dev.29.19)
    &h_open_module,
    &h_module_scan,
    // the Native tier through the Gate (0.2.0-dev.32 round 3)
    &h_write_owned,
    &h_read_owned,
    // a hosted loader's own writes through the Gate (0.2.0-dev.32 round 3, G5b)
    &h_note_owned,
};

std::mutex g_ready_mutex;

bool init() {
    if (!ensure_ready()) return false;
    chain::refresh_symbols();  // sigdb has resolved by now; links an early plugin placed get their target's name
    KilnHandle h = 0;
    tick::subscribe_world(0, &on_world_event, nullptr, &h);  // first world: foreign check + hooks.json
    KLOG_I("hooks: ready (v2 registry, %zu target slots)", chain::kMaxTargets);
    if (const NativeTier* t = tier()) t->start();  // the Native tier's back-end, when kiln.gate already runs
    return true;
}

}  // namespace

// ---- the rest of the core ----
bool ensure_ready() {
    std::lock_guard lock(g_ready_mutex);
    if (chain::ready()) return true;
    if (!image().text || image().text_size == 0) {
        KLOG_W("hooks: no image text; kiln.hooks unavailable");
        return false;
    }
    chain::Env env;
    env.file_bytes = &env_file_bytes;
    env.symbol_at = &env_symbol_at;
    env.owner_name = &env_owner_name;
    env.owner_alive = &reg::owner_alive;  // a revoked owner's installs are refused (bugs-1206)
    env.image_lo = image().base;
    env.image_hi = image().base + image().size;
    env.game_dir = u8(paths().game);
    env.changed = &map_changed;
    return chain::init(env);
}

void write_map(const char* phase) {
    if (!chain::ready()) return;
    static std::atomic<bool> once{false};
    guarded("writing state/hooks.json", once, false, [&] {
        std::lock_guard lock(g_map_mutex);
        const std::string text = chain::map_text(foreign_symbols(), phase);
        const auto file = paths().state / L"hooks.json";
        if (!write_file_atomic(file, text)) KLOG_W("hooks: cannot write %s", u8(file).c_str());
        return true;
    });
}

static void boot_check();

void boot_complete() {
    if (!chain::ready()) return;
    static std::atomic<bool> once{false};
    guarded("the boot-end hook check", once, false, [] {
        boot_check();
        return true;
    });
}

static void boot_check() {
    if (const NativeTier* t = tier(); t && !t->start())  // every service runs by now: kiln.gate's raw tier has its back-end
        KLOG_W("hooks: kiln.gate is not running: kiln.hooks' memory members work as before the Gate, unrecorded");
    chain::refresh_symbols();
    chain::sweep();
    const size_t over = chain::check_foreign();
    note_outside_hookers();
    g_map_enabled.store(true, std::memory_order_release);
    write_map("boot");
    const chain::Stats st = chain::stats();
    KLOG_I("hooks: %u target(s), %u link(s) (%u raw); %u chained over another module's hook (%u over Kiln's own), %zu "
           "hooked over by another module; map state/hooks.json",
           st.targets, st.links, st.raw_links, st.foreign_before, st.own_before, over);
}

void add_map_extension(void (*fn)(void* json, const char* phase)) { chain::add_map_extension(fn); }

void mark_map_dirty() { map_changed(); }

}  // namespace kiln::hooks

KILN_SERVICE(hooks, KILN_HOOKS_SERVICE, KILN_HOOKS_VERSION, &kiln::hooks::kTable, &kiln::hooks::init);

namespace kiln::hooks {
// dev.21 (WP-F4): early plugins (kiln_plugin_early) run before sigdb and the services, but ShroudForge's native runtime
// installs its engine hooks while it initialises there. boot() calls serve_early() before them so that api->service
// ("kiln.hooks", 2) answers already; init() later (svc::init_all) is unchanged and adds the first-world subscription.
// withdraw_early() takes the service away again when the start turns out to be safe idle (nothing is hooked then; links
// the early plugins already placed stay).
bool serve_early() {
    if (!ensure_ready()) return false;
    kiln_service_hooks.available = true;
    KLOG_I("hooks: serving early plugins (v2 registry, before sigdb and the services)");
    return true;
}

void withdraw_early() { kiln_service_hooks.available = false; }
}  // namespace kiln::hooks
