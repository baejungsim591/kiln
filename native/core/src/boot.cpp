// SPDX-License-Identifier: MIT
// kiln_boot: called by the dinput8 proxy on the main thread, at the game's entry point, before any game code ran.
//   paths, log, staged mod updates (kiln/staged, staged.h), kiln.json, profile (kiln.profile), image + side, build record,
//   (an unverified build's first start) the save backup (save_backup.h), compat's early rules, the ShroudForge
//   backend frozen (kiln.launch), other loaders' byte scans (foreign_scan.h), native mods "early", sigdb, hooks,
//   in-core services, service DLLs + plugins, native mods "boot", native "world" armed, .NET host, chain DLLs named in
//   chain.ini [late], state/boot.json, state/hooks.json.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <random>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "api.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include "boot_with_chain.h"
#include "chain_status.h"
#include "clr.h"
#include "kiln_mod_files.hpp"
#include "compat.h"
#include "config.h"
#include "debug_descriptor.h"
#include "image.h"
#include "log.h"
#include "native_mods.h"
#include "early_plugins.h"
#include "emf_loader.h"
#include "foreign_scan.h"
#include "gates.h"
#include "launch.h"
#include "nlohmann/json.hpp"
#include "packs.h"
#include "profile.h"
#include "progress_state.h"
#include "save_backup.h"
#include "sigdb.h"
#include "staged.h"
#include "stop_facts.h"
#include "tick.h"
#include "unverified_prompt.h"
#include "services/hooks_internal.h"
#include "services/service.h"

// The build stamp ("+20261106.8d20598", or "+nogit.<nonce>") native/cmake/kiln_build_stamp.sh writes; empty in a
// build without it. This file, api.cpp (the build identity for Kiln-internal access) and every stamped DLL's
// native/cmake/kiln_build_stamp.cpp include it, so a new commit rebuilds only those.
#if __has_include("kiln_build.h")
#include "kiln_build.h"
#endif
#ifndef KILN_BUILD
#define KILN_BUILD ""
#endif

// kiln.caps, the capability registry (services/caps.cpp): the core's rows, then <state>/capabilities.json.
namespace kiln::caps {
void core_rows(bool hooks, bool verified, const std::string& safe_idle);
void boot_complete();
void holds_changed();
void features_changed(const std::vector<std::string>& names);
void fragment_rows(std::string_view id);
void set_boot(const std::string& id, const std::string& started);
}  // namespace kiln::caps

// kiln.boot, Mod.OnBoot's definition phase (services/boot_service.cpp, abi/services/kiln_boot.h).
namespace kiln::boot_svc {
void decide(bool hooks, const std::string& safe_idle);
void bound();
bool after_clr(bool clr_started, void (*write_state)(void* user, const std::string& last_line), void* user);
nlohmann::json report();
void late_hold(void (*write_state)(void* user, const std::string& last_line), void* user);
void stop_writer(void (*write_state)(void* user, const std::string& last_line, const std::string& why, uint32_t code), void* user);
}  // namespace kiln::boot_svc

namespace kiln {

// api.cpp: KilnPluginInfo.on_unload at process exit. The sequence is there; its trigger is armed below.
size_t unload_handlers(bool own_services);
size_t unload_prepare(bool plugins);
bool unload_prepared();
DWORD unload_handler_ms();
DWORD unload_total_ms();
void unload_run(uint32_t exit_code, const char* via);
void unload_abandon() noexcept;

namespace {

bool g_booted = false;
bool g_chain_started = false;  // start_proxy_chain ran (once per start, whatever it decided)
bool g_chain_allowed = true;   // preserve the build decision even if boot throws before starting the chain
PrepareChainFn g_prepare_chain = nullptr;
const KilnBootInfo* g_proxy_boot_info = nullptr;
KilnBootInfo g_boot_info{};
uint32_t g_proxy_info_size = 0;  // what the proxy sent (g_boot_info.size is always this core's own size)

static_assert(KILN_BOOT_INFO_V2_SIZE == 64 && KILN_BOOT_INFO_V3_SIZE == 72, "KilnBootInfo v2 layout must not move");

// Copies the proxy's KilnBootInfo field by field, as far as its size goes (v1 proxies send 16 bytes).
void take_boot_info(const KilnBootInfo* info) {
    g_boot_info = KilnBootInfo{};
    g_boot_info.size = sizeof(KilnBootInfo);
    g_boot_info.addon_log_size = KILN_BOOT_LOG_UNKNOWN;  // an older proxy did not measure it
    g_proxy_info_size = info ? info->size : 0;
    if (!info || info->size < KILN_BOOT_INFO_V1_SIZE) return;
    g_boot_info.proxy_module = info->proxy_module;
    if (KILN_BOOT_INFO_HAS(info, play_once)) g_boot_info.play_once = info->play_once;
    if (KILN_BOOT_INFO_HAS(info, chain) && info->chain) {
        g_boot_info.chain_count = info->chain_count;
        g_boot_info.chain = info->chain;
    }
    if (KILN_BOOT_INFO_HAS(info, play_once_nonce)) g_boot_info.play_once_nonce = info->play_once_nonce;
    if (KILN_BOOT_INFO_HAS(info, play_once_profile)) g_boot_info.play_once_profile = info->play_once_profile;
    if (KILN_BOOT_INFO_HAS(info, addon_log_size)) g_boot_info.addon_log_size = info->addon_log_size;
}

const char* play_once_name(uint32_t v) {
    switch (v) {
        case KILN_PLAY_ONCE_NO_MODS: return "no-mods";
        case KILN_PLAY_ONCE_PROFILE: return "profile";
        case KILN_PLAY_ONCE_IGNORED_EXPIRED: return "ignored-expired";
        case KILN_PLAY_ONCE_IGNORED_UNDELETABLE: return "ignored-undeletable";
        case KILN_PLAY_ONCE_IGNORED_SERVER: return "ignored-server";
        case KILN_PLAY_ONCE_IGNORED_INVALID: return "ignored-invalid";
        default: return "none";
    }
}
const char* const kChainSource[] = {"chain", "profile", "emf"};
const char* const kChainDetail[] = {nullptr, "self", "system", "kiln", "shroudforge", "not-dll", "outside", "too-many", "emf"};

const char* chain_source(uint32_t s) { return s < 3 ? kChainSource[s] : "chain"; }
const char* chain_detail(uint32_t d) { return d < 9 ? kChainDetail[d] : nullptr; }

void log_proxy() {
    const KilnBootInfo& b = g_boot_info;
    if (g_proxy_info_size < KILN_BOOT_INFO_V2_SIZE)
        KLOG_I("proxy: an older Kiln proxy (KilnBootInfo %u bytes): no chain loading, no play-once", g_proxy_info_size);
    else if (g_proxy_info_size < KILN_BOOT_INFO_V3_SIZE)
        KLOG_I("proxy: an older Kiln proxy (KilnBootInfo %u bytes): it does not measure shroudlink_client.log before its "
               "chain, so Kiln's wait for that addon can only end on its UI hook", g_proxy_info_size);
    if (b.play_once != KILN_PLAY_ONCE_NONE)
        KLOG_I("proxy: play-once %s%s%.*s", play_once_name(b.play_once), b.play_once_nonce.len ? ", nonce " : "",
               static_cast<int>(b.play_once_nonce.len), b.play_once_nonce.ptr ? b.play_once_nonce.ptr : "");
    for (uint32_t i = 0; i < b.chain_count; ++i) {
        const KilnChainEntry& e = b.chain[i];
        const char* detail = e.status == KILN_CHAIN_REFUSED ? chain_detail(e.detail) : nullptr;
        if (e.status == KILN_CHAIN_REFUSED && e.detail == kEmfChainRefusal)
            KLOG_I("proxy: refused EMF loader %.*s (kiln-emf hosts EMF mods)", static_cast<int>(e.path.len),
                   e.path.ptr ? e.path.ptr : "");
        else
            log::writef(e.status == KILN_CHAIN_FAILED || e.status == KILN_CHAIN_MISSING ? KILN_LOG_WARN : KILN_LOG_INFO, "kiln",
                        "proxy: chain %u (%s) %.*s: %s%s%s%s", i + 1, chain_source(e.source), static_cast<int>(e.path.len),
                        e.path.ptr ? e.path.ptr : "", chain_status_name(e.status), detail ? " (" : "", detail ? detail : "",
                        detail ? ")" : "");
        if (e.status == KILN_CHAIN_FAILED) KLOG_W("proxy: chain %u: error %d", i + 1, e.error);
    }
    const bool skipped_emf = skipped_emf_chain(b);
    SetEnvironmentVariableW(kEmfChainNotice, skipped_emf ? L"1" : nullptr);
    compat::note_emf_loader();  // EMF's own loader running anyway: kiln.log, then kiln-emf's notice and kiln-eml's eml.json
}

// Steam's per-launch args or the direct command carry this nonce, never Steam's persisted launch options.
// Use Windows' argument parser: a quoted executable/path or another argument containing the flag is not the flag.
std::string launcher_start_nonce() {
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return {};
    constexpr std::wstring_view prefix = L"--kiln-unverified-start=";
    std::string nonce;
    bool seen = false;
    for (int i = 1; i < count; ++i) {
        const std::wstring_view arg(args[i]);
        if (!arg.starts_with(prefix)) continue;
        if (seen) { nonce.clear(); break; }  // ambiguous flags never acknowledge a start
        seen = true;
        const auto value = arg.substr(prefix.size());
        if (value.size() == 32 && value.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring_view::npos)
            nonce.assign(value.begin(), value.end());
    }
    LocalFree(args);
    return nonce;
}

// The proxy's chained DLLs (EMF's loader, shroudlink's addon, displaced dinput8 mods, [profile] dllmain mods), asked for
// once per start: a second call (the failure path below after boot() already asked) does nothing. The flag is set
// before the proxy is called, so a chain load that throws is never tried again.
void start_proxy_chain(bool allowed) {
    if (g_chain_started) return;
    g_chain_started = true;
    if (g_prepare_chain) {
        g_prepare_chain(allowed, config().native_policy != NativePolicy::Never);
        take_boot_info(g_proxy_boot_info);
    } else if (!allowed && g_boot_info.chain_count) {
        KLOG_W("This Kiln proxy can load chained DLLs before the game version check. Update dinput8.dll with kiln-core.dll.");
    }
    log_proxy();
}

// A boot that failed before start_proxy_chain: the chain loads all the same, as the proxy loaded it before the core
// decided it (a Kiln that fails leaves the other loaders working). One that already asked (allowed or skipped, the
// player's No included) is left as it is. Never throws.
void start_proxy_chain_after_failure() noexcept {
    if (g_chain_started) return;
    try {
        KLOG_W("boot: Kiln's boot failed before the chained DLL step; preserving the build decision (Kiln stays off)");
    } catch (...) {
    }
    try {
        start_proxy_chain(g_chain_allowed);
    } catch (...) {
    }
}

// The owner's question, then what No does to a modded world and where a backup comes from (unverified_prompt.h). Yes has
// the focus, so Enter continues with mods (kUnverifiedPromptDefaultYes, owner 2026-12-01).
// `backup`: the folder (under the game folder) of the save backup made just before the question, or empty (save_backup.h).
bool ask_unverified_build(const std::string& sha256, const std::string& backup) {
    const auto text = to_wide(unverified_prompt_text(sha256, backup));
    const UINT default_button = kUnverifiedPromptDefaultYes ? MB_DEFBUTTON1 : MB_DEFBUTTON2;
    return MessageBoxW(nullptr, text.c_str(), L"Kiln",
                       MB_YESNO | MB_ICONWARNING | default_button | MB_SETFOREGROUND | MB_TOPMOST) == IDYES;
}

void warn_unverified_build(uint32_t side, const std::string& sha256) {
    const std::string text = "This game version is not verified by Kiln yet (build " + sha256 +
                             "). Saves may not be safe and things may not work right. Continuing with mods.";
    log::write_unfiltered(KILN_LOG_WARN, "kiln", text);
    if (side == KILN_SIDE_SERVER) {
        std::fprintf(stderr, "[Kiln WARN] %s\n", text.c_str());
        std::fflush(stderr);
    }
}

struct BootFacts {
    double started_ms = 0;
    std::string started;  // RFC 3339 UTC
    std::string boot_id;       // this boot's random id (boot_id_text), the same in capabilities.json (since 0.2.0-dev.32.17)
    std::string boot_started;  // `started` to the millisecond (progress.json's "started"), the same in capabilities.json
    bool image_ok = false;
    bool verified = false;
    bool unverified_allowed = false;
    bool hooks = false;
    std::string safe_idle;
    bool clr_tried = false, clr_started = false;
    std::string clr_error;
    std::vector<std::string> errors;
    nlohmann::json new_build_backup;  // boot.json "newBuildBackup": null on a verified build
};

// The exe's entry point and the proxy's gate on it. The gate is a 14-byte jump (FF 25 00000000, target inside the
// proxy). A dev.21 proxy puts the entry's own bytes back before it calls kiln_boot, so a DLL that loads during boot
// (chain.ini [late], a native mod) and patches the entry point saves the right bytes and its patch runs when the gate
// continues. An older proxy keeps its jump there until kiln_boot returns and then puts its saved bytes back, which
// drops such a patch. snapshot_entry() runs first in boot(), check_entry_patch() at its end.
constexpr size_t kGateSize = 14;
uint8_t g_entry_at_boot[kGateSize]{};
const uint8_t* g_entry = nullptr;   // null: no proxy, or the exe's headers cannot be read
bool g_gate_held = false;           // the proxy's jump was on the entry point when kiln_boot started (an older proxy)

bool is_proxy_gate(const uint8_t* entry) {
    const auto* proxy = reinterpret_cast<const uint8_t*>(g_boot_info.proxy_module);
    const auto* pdos = reinterpret_cast<const IMAGE_DOS_HEADER*>(proxy);
    if (!proxy || pdos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* pnt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(proxy + pdos->e_lfanew);
    if (pnt->Signature != IMAGE_NT_SIGNATURE) return false;
    uint64_t target = 0;
    std::memcpy(&target, entry + 6, sizeof target);
    return entry[0] == 0xFF && entry[1] == 0x25 && entry[2] == 0 && entry[3] == 0 && entry[4] == 0 && entry[5] == 0 &&
           target >= reinterpret_cast<uintptr_t>(proxy) && target < reinterpret_cast<uintptr_t>(proxy) + pnt->OptionalHeader.SizeOfImage;
}

void snapshot_entry() {
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    if (!g_boot_info.proxy_module || !base) return;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || !nt->OptionalHeader.AddressOfEntryPoint ||
        nt->OptionalHeader.AddressOfEntryPoint > nt->OptionalHeader.SizeOfImage - kGateSize)
        return;
    g_entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    std::memcpy(g_entry_at_boot, g_entry, kGateSize);
    g_gate_held = is_proxy_gate(g_entry);
}

// A DLL that loaded during boot patched the entry point: says what happens to that patch (kiln.log; boot.json "errors"
// when it is lost).
void check_entry_patch(BootFacts& f) {
    if (!g_entry || std::memcmp(g_entry, g_entry_at_boot, kGateSize) == 0) return;
    if (!g_gate_held) {
        KLOG_I("a DLL that loaded while Kiln started (chain.ini [late], or a native mod) patched the game's entry point; "
               "the proxy runs it before the game's own entry (proxy.log says so if it had to drop it)");
        return;
    }
    const std::string what = "the game's entry point was patched while Kiln started (by a DLL loaded late or a native mod), and "
                             "this dinput8.dll is an older Kiln proxy that puts its saved bytes back afterwards, so that patch "
                             "is lost. Install Kiln again so the proxy matches kiln-core";
    KLOG_W("%s", what.c_str());
    f.errors.push_back(what);
}

// state/boot.json's text, and kiln.json "unloadAtExit"'s text for the unload policy (below). The block between the
// markers is pure (nlohmann only): native/core/tests/test-boot-json.sh cuts it out of this file and runs it.
// boot-json:begin
// Strings in boot.json can carry bytes Kiln did not make itself: boot's safe-idle text quotes a JSON parser's error,
// which copies the offending byte, and a Windows error message comes in the ANSI code page. dump() throws on a byte that
// is not UTF-8, which ended Kiln's boot after it had loaded everything; the replace handler writes U+FFFD instead.
inline std::string boot_json_text(const nlohmann::json& doc) {
    return doc.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

// A string's value; a number, true, false or null as its JSON text; an array or an object by its kind only. kiln.json is
// not depth-checked (nlohmann parses any depth without recursion), and dump() of a value nested a million levels deep
// recurses until the boot thread's stack overflows. The unload policy counts every one of these but "auto", "on" and
// "off" as auto, so the kind is all it needs.
inline std::string unload_setting_text(const nlohmann::json& v) {
    if (v.is_string()) return v.get<std::string>();
    if (v.is_array()) return "an array";
    if (v.is_object()) return "an object";
    return v.dump();  // number, boolean or null: no recursion, a few bytes
}

// boot.json "bootId" (since 0.2.0-dev.32.17): a boot's random bytes as lower-case hex, two digits a byte. capabilities.json
// repeats it, so the launcher pairs the two files of one boot without comparing their second-resolution times.
inline std::string boot_id_text(const unsigned char* bytes, size_t n) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out += kHex[bytes[i] >> 4];
        out += kHex[bytes[i] & 0x0F];
    }
    return out;
}
// boot-json:end

// 16 random bytes for boot.json "bootId": the system's generator, else std::random_device (MSVC's may throw). If both
// fail, omit the id in both files; modern readers keep the count unknown. Clocks and PIDs are not entropy.
std::string new_boot_id() {
    unsigned char bytes[16]{};
    if (BCryptGenRandom(nullptr, bytes, sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        bool got = false;
        try {
            std::random_device random;
            for (size_t i = 0; i < sizeof bytes; i += 4) {
                const uint32_t v = random();
                std::memcpy(bytes + i, &v, 4);
            }
            got = true;
        } catch (...) {
        }
        if (!got) return {};
    }
    return boot_id_text(bytes, sizeof bytes);
}

void write_boot_json(const BootFacts& f) {
    using nlohmann::json;
    const auto& prof = profile::state();
    json chain = json::array();
    const auto late_rows = native_mods::late_rows();  // chain.ini [late]: the core loaded these after the plugins
    for (uint32_t i = 0; i < g_boot_info.chain_count; ++i) {
        const KilnChainEntry& e = g_boot_info.chain[i];
        json o = {{"path", std::string(sv(e.path))}, {"source", chain_source(e.source)}, {"status", chain_status_name(e.status)}};
        const char* d = e.status == KILN_CHAIN_REFUSED ? chain_detail(e.detail) : nullptr;
        o["detail"] = d ? json(d) : json(nullptr);
        if (e.status == KILN_CHAIN_FAILED) o["error"] = e.error;
        if (e.status == KILN_CHAIN_LATE) {
            // The launcher's readers know the six proxy statuses: report the final one (the core's), flag it "late". An
            // entry the late phase has not decided on shows "skipped"; one another loader had started shows "loaded"
            // with "lateIgnored": [late] moved nothing.
            const std::string final_status = chain_final_status(e, i, late_rows, "skipped");
            o["status"] = chain_reported_status(final_status);
            o["late"] = true;
            if (final_status == kLateAlreadyLoaded) o["lateIgnored"] = true;
            for (const auto& row : late_rows)
                if (row.chain_index == i && row.error) o["error"] = row.error;
        }
        chain.push_back(o);
    }
    json missing = json::array();
    for (const auto& m : prof.missing) missing.push_back({{"kind", profile::kind_name(m.kind)}, {"id", m.id}, {"path", m.path}});
    auto null_if_empty = [](const std::string& s) { return s.empty() ? json(nullptr) : json(s); };
    json services = json::array();
    svc::each([](const svc::Service& s, void* user) {
        if (s.available || std::string_view(s.name) == KILN_PROFILE_SERVICE)
            static_cast<json*>(user)->push_back(std::string(s.name) + "@" + std::to_string(s.version));
    }, &services);
    for (const auto& p : published_services()) services.push_back(p);
    json plugins = json::array();
    for (const auto& p : plugin_records())
        plugins.push_back({{"file", p.file}, {"path", p.path}, {"id", p.id}, {"version", p.version}, {"status", p.status},
                           {"error", null_if_empty(p.error)}});
    const auto native = native_mods::summary();
    json doc = {
        {"format", 1},
        {"kiln", std::string(kVersion)},
        {"abi", KILN_ABI_VERSION},
        {"pid", GetCurrentProcessId()},
        {"started", f.started},
        {"written", utc_now()},
        {"bootMs", static_cast<double>(static_cast<int64_t>((now_ms() - f.started_ms) * 10)) / 10.0},
        {"bootStarted", f.boot_started},
        {"side", side_name(image().side)},
        {"exe", {{"name", u8(paths().exe.filename())}, {"sha256", image().sha256}, {"verified", f.verified}}},
        {"policy", build_policy_name(config().policy)},
        {"unverifiedAllowed", f.unverified_allowed},
        {"hooks", f.hooks},
        {"safeIdle", f.hooks ? json(nullptr) : json(f.safe_idle)},
        {"playOnce", {{"mode", play_once_name(g_boot_info.play_once)},
                      {"nonce", g_boot_info.play_once_nonce.len ? json(std::string(sv(g_boot_info.play_once_nonce))) : json(nullptr)},
                      {"consumed", g_boot_info.play_once == KILN_PLAY_ONCE_NO_MODS || g_boot_info.play_once == KILN_PLAY_ONCE_PROFILE}}},
        {"profile", {{"mode", profile::mode_name(prof.mode)},
                     {"id", null_if_empty(prof.id)},
                     {"name", null_if_empty(prof.name)},
                     {"generation", prof.generation},
                     {"file", null_if_empty(prof.file)},
                     {"error", null_if_empty(prof.error)},
                     {"configDir", prof.config_dir},
                     {"dataDir", prof.data_dir},
                     {"dropins", json::array()},
                     {"counts", {{"kiln", prof.mods[KILN_PROFILE_KIND_KILN].size()},
                                 {"native", prof.mods[KILN_PROFILE_KIND_NATIVE].size()},
                                 {"plugin", prof.mods[KILN_PROFILE_KIND_PLUGIN].size()},
                                 {"emf", prof.mods[KILN_PROFILE_KIND_EMF].size()}}},
                     {"missing", missing}}},
        {"paths", {{"game", u8(paths().game)}, {"kiln", u8(paths().kiln)}, {"mods", u8(paths().mods)},
                   {"logs", u8(paths().logs)}, {"data", u8(paths().data)}, {"control", u8(paths().control)},
                   {"config", u8(paths().config)}, {"state", u8(paths().state)}}},
        {"chain", chain},
        {"services", services},
        {"plugins", plugins},
        {"native", {{"loaded", native.loaded}, {"failed", native.failed}, {"pending", native.pending}}},
        {"clr", {{"started", f.clr_started}, {"error", f.clr_tried && !f.clr_started ? json(f.clr_error) : json(nullptr)}}},
        {"errors", f.errors},
        {"newBuildBackup", f.new_build_backup},
    };
    if (!f.boot_id.empty()) doc["bootId"] = f.boot_id;
    // other loaders Kiln waited for before it hooked (foreign_scan.h)
    json waits = json::array();
    for (const auto& w : foreign::waits())
        waits.push_back({{"module", w.module}, {"end", foreign::wait_end_name(w.end)}, {"ms", w.ms}, {"line", null_if_empty(w.line)}});
    doc["waitedFor"] = waits;
    // the data-only build pack that stands in for this Kiln's data of the exe, if any (packs.h), and why the other
    // installed packs are not used (since 0.2.0-dev.32.15; docs/kiln/build-packs.md)
    {
        const packs::Selection& pk = packs::active();
        json skipped = json::array();
        for (const auto& k : pk.skipped) skipped.push_back({{"id", k.folder}, {"reason", k.reason}});
        doc["buildPack"] = {{"id", pk.active() ? json(pk.id) : json(nullptr)}, {"created", pk.active() ? json(pk.created) : json(nullptr)},
                            {"reason", pk.reason}, {"skipped", skipped}};
    }
    doc["boot"] = boot_svc::report();  // Mod.OnBoot's generation (kiln.boot): deferred or not, each mod's state, issues
    for (uint32_t k = 0; k < KILN_PROFILE_KINDS; ++k)
        if (profile::dropins(k)) doc["profile"]["dropins"].push_back(profile::kind_name(k));
    for (uint32_t i = 0; i < profile::kEngineKindCount; ++i)  // other engines' lists, when the profile has them
        if (!prof.engine_mods[i].empty()) doc["profile"]["counts"][profile::kEngineKinds[i]] = prof.engine_mods[i].size();
    if (!write_file_atomic(paths().state / L"boot.json", boot_json_text(doc)))
        KLOG_W("state: cannot write %s", u8(paths().state / L"boot.json").c_str());
}

// ---- the exit trigger for on_unload ----
// Every ExitProcess path meets in ntdll!RtlExitUserProcess: the game's CRT exit after main returns (under Wine it goes
// through mscoree!CorExitProcess, past the exe's own ExitProcess import), kernelbase's ExitProcess (an export forwarded
// there), any other DLL's ExitProcess. One raw link there runs the sequence on the way in, before the loader lock is
// taken and while the other threads still run (kernel32!ExitProcess when that link cannot be placed). The link lives for
// the process, like the tick's; hooks.json lists it as "kiln/unload" (its "rva" is relative to the exe, which it is
// not in). Contract for plugin authors: kiln_api.h, KilnPluginInfo.on_unload.
void* g_exit_next = nullptr;  // the chain's continuation: the real exit
const char* g_exit_via = "";

// RtlExitUserProcess(NTSTATUS) and ExitProcess(UINT): one 32-bit argument, no return (x64 has one convention).
void exit_call(uint32_t code) {
    try {
        unload_run(code, g_exit_via);
    } catch (...) {  // /EHa: a fault of the sequence itself must not keep the process from exiting
        unload_abandon();
    }
    reinterpret_cast<void (*)(uint32_t)>(g_exit_next)(code);
}

// ---- on_unload: is the exit link armed? ----
// Wherever the link is placed, Kiln's own exit steps run first: the task pool refuses new tasks, kiln.engine closes its
// write gate and the pool parks, before the process ends the pool's threads (ntdll!RtlExitUserProcess runs the link
// before the loader lock and before it ends the other threads, on Windows as under Wine); then the plugins' handlers.
// Those are proven under Wine only (Linux servers, Proton clients, the Steam Deck); on native Windows they are off by
// default in this release (dev.24 called no handler there either), and the link runs Kiln's own steps only.
// kiln.json "unloadAtExit": "auto" (the default: every handler under Wine, Kiln's own steps on native Windows), "on"
// (every handler) or "off" (no link at all, also no step of Kiln's own); case does not matter, and any other value
// counts as "auto" and is warned about. The block between the markers is pure (no Windows, no Kiln calls):
// native/core/tests/test-unload.sh cuts it out of this file and runs its decision table.
// unload-policy:begin
struct UnloadPolicy {
    bool armed = false;    // the link is placed (Kiln's own exit steps: its services' handlers, the task pool's park)
    bool plugins = false;  // ... and calls the plugins' on_unload handlers after them
    bool warn = false;  // the setting is not auto, on or off: it counts as auto, and the boot log says so
    std::string says;   // the boot line after "unload: ", e.g. "on (Wine 11.0; kiln.json \"unloadAtExit\": auto)"
};

// wine: the Wine version, "" on native Windows. setting: kiln.json's "unloadAtExit" (a string's value, else the JSON
// text of the value), nullptr when the key is not there.
inline UnloadPolicy unload_policy(std::string_view wine, const std::string* setting) {
    std::string v = setting ? *setting : std::string("auto");
    for (char& c : v)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    UnloadPolicy p;
    p.warn = v != "auto" && v != "on" && v != "off";
    const std::string key = !setting ? "kiln.json \"unloadAtExit\" not set: auto"
                            : p.warn ? "kiln.json \"unloadAtExit\": \"" + *setting + "\", counted as auto"
                                     : "kiln.json \"unloadAtExit\": " + (v == "auto" ? v : "\"" + v + "\"");
    if (v == "off") {
        p.says = "off (" + key + ")";
    } else if (v == "on") {
        p.armed = p.plugins = true;
        p.says = wine.empty() ? "on on native Windows (" + key + "; proven under Wine only)"
                              : "on (Wine " + std::string(wine) + "; " + key + ")";
    } else if (!wine.empty()) {
        p.armed = p.plugins = true;
        p.says = "on (Wine " + std::string(wine) + "; " + key + ")";
    } else {
        p.armed = true;
        p.says = "Kiln's own exit steps only on native Windows (plugin on_unload handlers are off there by default, not "
                 "yet proven; " + key + "); kiln.json \"unloadAtExit\": \"on\" calls them too, \"off\" places no link";
    }
    return p;
}
// unload-policy:end

// ntdll!wine_get_version (as Kiln.Host's Entry.WineVersion): the Wine version, "" on native Windows.
std::string wine_version() {
    using Fn = const char*(__cdecl*)();
    const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    const auto fn =
        nt ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(nt, "wine_get_version"))) : nullptr;
    if (!fn) return {};
    const char* v = fn();
    return v && *v ? std::string(v) : std::string("?");
}

// kiln.json's top-level "unloadAtExit" (config.cpp keeps no such key): unload_setting_text() of the value; nothing
// when there is no kiln.json, it does not parse, or the key is not there.
std::optional<std::string> unload_setting() {
    std::string text;
    if (!read_file(paths().kiln / L"kiln.json", &text)) return std::nullopt;
    const auto doc = nlohmann::json::parse(jsonc_to_json(text), nullptr, false);
    if (!doc.is_object() || !doc.contains("unloadAtExit")) return std::nullopt;
    return unload_setting_text(doc["unloadAtExit"]);
}

// After every module ran kiln_plugin_main and on_ready, only with hooks on (no plugin is loaded in safe idle, and the
// task pool does not run). One line says whether the link is armed and why.
void arm_unload() {
    const size_t all = unload_handlers(true) + unload_handlers(false);
    const std::optional<std::string> setting = unload_setting();
    const std::string wine = wine_version();
    const UnloadPolicy policy = unload_policy(wine, setting ? &*setting : nullptr);
    if (policy.warn)
        KLOG_W("unload: kiln.json \"unloadAtExit\": %s is not \"auto\", \"on\" or \"off\"; it counts as \"auto\"",
               setting->c_str());
    if (!policy.armed) {
        KLOG_I("unload: %s; %zu on_unload handler(s) will not be called at exit, and the task pool is not parked (the "
               "process exit ends its threads)",
               policy.says.c_str(), all);
        return;  // no link
    }
    const size_t n = unload_prepare(policy.plugins);
    if (!unload_prepared()) {
        KLOG_W("unload: %s, but the exit sequence could not be prepared; nothing runs at exit", policy.says.c_str());
        return;
    }
    if (!hooks::ensure_ready()) {
        KLOG_W("unload: %s, but kiln.hooks is not ready; %zu on_unload handler(s) will not be called",
               policy.says.c_str(), n);
        return;
    }
    const struct {
        const wchar_t* dll;
        const char* fn;
        const char* via;
    } at[] = {{L"ntdll.dll", "RtlExitUserProcess", "ntdll!RtlExitUserProcess"},
              {L"kernel32.dll", "ExitProcess", "kernel32!ExitProcess"}};
    for (const auto& a : at) {
        const HMODULE m = GetModuleHandleW(a.dll);
        const auto target = m ? reinterpret_cast<uintptr_t>(GetProcAddress(m, a.fn)) : 0;
        if (!target) continue;
        hooks::chain::Order o;
        o.label = "kiln/unload";
        KilnHandle h = 0;
        g_exit_via = a.via;
        if (hooks::chain::install_raw(0, target, o, reinterpret_cast<void*>(&exit_call), &g_exit_next, &h) == KILN_OK) {
            KLOG_I("unload: %s: %zu on_unload handler(s) will be called when the process exits with code 0, Kiln's own "
                   "first: %zu service handler(s), then the task pool parks, then %zu plugin handler(s) (link on %s; up "
                   "to %lu ms each, %lu ms in all)",
                   policy.says.c_str(), n, unload_handlers(true), policy.plugins ? unload_handlers(false) : 0, a.via,
                   unload_handler_ms(), unload_total_ms());
            return;
        }
        KLOG_W("unload: no link on %s", a.via);
    }
    KLOG_W("unload: %s, but the process exit cannot be watched; %zu on_unload handler(s) will not be called",
           policy.says.c_str(), n);
}

// ---- progress.json (progress_state.h): what this start is doing, for the launcher ----
// Every step this start goes through, known once kiln.json is read: Kiln's boot, then (with .NET) the managed mods and
// their content, then the game's own loading. contracts.md, schema/state-progress.schema.json.
std::vector<std::string> start_plan() {
    std::vector<std::string> plan = {"start", "native-early", "early-plugins", "signatures", "services", "plugins", "native"};
    if (config().clr) plan.insert(plan.end(), {"dotnet", "mods", "content"});
    plan.push_back("game");
    return plan;
}

// The side before the image is parsed (it could not be): the exe's name, as image.cpp's fallback reads it.
const char* side_by_name() {
    std::wstring n = paths().exe.filename().wstring();
    CharLowerBuffW(n.data(), static_cast<DWORD>(n.size()));
    return n.find(L"server") != std::wstring::npos ? "server" : "client";
}

// kiln/staged (staged.h) on a dedicated server, before kiln.json, the profile or any mod is read: the proxy's lines about
// a staged Kiln update (it applied that before this core loaded), then every staged mod update, requested rollback and
// automatic rollback (a mod Kiln.Host saw fail to load right after its update). Nothing escapes: kiln_boot's catch would
// end Kiln's whole boot, and an unfinished transaction is the next start's to finish or put back.
void staged_boot() {
    namespace st = kiln::staged;
    const auto level_of = [](st::Level l) { return l == st::Level::Error ? KILN_LOG_ERROR : l == st::Level::Warn ? KILN_LOG_WARN : KILN_LOG_INFO; };
    try {
        const uint64_t pid = GetCurrentProcessId();
        const auto proxy = st::take_proxy_lines(paths().game, pid);
        for (const auto& [level, text] : proxy) log::writef(level_of(level), "kiln", "proxy: %s", text.c_str());
        const bool server = std::string_view(side_by_name()) == "server";
        if (server && proxy.empty() && st::kiln_update_waiting(paths().game))
            KLOG_W("staged: a Kiln update is staged, but this start's dinput8.dll did not apply it (a Kiln proxy older than "
                   "0.2.0-dev.30.9 does not): update Kiln with kilnctl or the launcher, or cancel it (Kiln.Admin's update_cancel)");
        st::Env env;
        env.game = paths().game;
        env.server = server;
        env.by = "core";
        env.kiln = std::string(kVersion) + KILN_BUILD;
        env.pid = pid;
        env.log = [&level_of](st::Level l, const std::string& text) { log::writef(level_of(l), "kiln", "%s", text.c_str()); };
        st::boot_mods(env);
    } catch (const std::exception& e) {
        KLOG_E("staged: the staged mod updates stopped: %s (the next start tries again)", e.what());
    } catch (...) {
        KLOG_E("staged: the staged mod updates stopped (the next start tries again)");
    }
}

const char* game_label(uint32_t side) {
    return side == KILN_SIDE_CLIENT ? "The game is loading its main menu" : "The server is starting its world";
}

// `file` holds `text`: waited for, bounded, before the process ends. kiln.log's and progress.json's writers are threads
// of their own with no flush (each writes in order), so their last words are on disk once the text is there.
bool wait_for_file_text(const std::filesystem::path& file, const std::string& text) {
    const double until = now_ms() + 1000;
    std::string got;
    while (now_ms() < until) {
        if (read_file(file, &got) && got.find(text) != std::string::npos) return true;
        Sleep(10);
    }
    return false;
}

// boot_svc::after_clr's hold path: the start stops before the game's entry point. What the launcher reads is written
// first (progress.json "failed", boot.json with the boot section, capabilities.json), then the process ends with the
// exit code.
void hold_boot(void* user, const std::string& last_line) {
    auto& f = *static_cast<BootFacts*>(user);
    const std::string why = "the boot mods' content was not published, so Kiln stopped the start before the game's "
                            "entry point (no save loads without it); boot.json \"boot\" says which mod and why";
    progress_state::failed(why);
    f.errors.push_back(why);
    write_boot_json(f);
    caps::boot_complete();
    wait_for_file_text(paths().state / L"progress.json", "\"failed\"");
    wait_for_file_text(paths().logs / L"kiln.log", last_line);
}

// The facts a stop writes boot.json from, from any thread (stop_facts.h): boot() publishes a copy after each change of
// its own facts, from the moment a service may stop the start; never destroyed.
FactsBox<BootFacts>& g_facts = *new FactsBox<BootFacts>;

// kiln.boot's stop after the entry point (a required boot mod whose published content could not be applied,
// boot_svc b_activation_fault): the same state files as hold_boot, from the facts boot() ended with.
void late_hold_boot(void*, const std::string& last_line) {
    const std::string why = "a required boot mod's content could not be applied, so Kiln stopped the start (no save loads "
                            "without it); boot.json \"boot\" says which mod and why";
    bool published = false;
    g_facts.with([&](BootFacts& lf) {
        published = true;
        lf.errors.push_back(why);
        write_boot_json(lf);
    });
    if (!published) return;
    progress_state::failed(why);
    wait_for_file_text(paths().state / L"progress.json", "\"failed\"");
    wait_for_file_text(paths().logs / L"kiln.log", last_line);
}

// boot.json's "boot"."stop" says `code`: waited for like the other files (bounded).
bool wait_for_stop_record(const std::filesystem::path& file, uint32_t code) {
    const double until = now_ms() + 1000;
    std::string got;
    while (now_ms() < until) {
        if (read_file(file, &got)) {
            const auto doc = nlohmann::json::parse(got, nullptr, false);
            if (doc.is_object() && doc.contains("boot") && doc["boot"].is_object() && doc["boot"].contains("stop") &&
                doc["boot"]["stop"].is_object() && doc["boot"]["stop"].value("code", 0u) == code)
                return true;
        }
        Sleep(10);
    }
    return false;
}

// A service's stop (kiln.boot stop_start: kiln.knowledge's roster that cannot be held), before or after the game's
// entry point: the same files as hold_boot and late_hold_boot, from the facts boot() published last (g_facts: never
// boot()'s own frame, so any thread may call this at any moment). Best effort: it writes progress.json and boot.json,
// then waits, a second at most each, until progress.json says "failed", boot.json holds the stop record and kiln.log
// the stop line; that is text another reader can see, not a flush of every file to the disk. At a bound it goes on and
// says which file it did not see.
std::atomic<bool> g_stop_before_entry{true};
void stop_state(void*, const std::string& last_line, const std::string& why, uint32_t code) {
    progress_state::failed(why);
    const bool facts = g_facts.with([&](BootFacts& f) {
        f.errors.push_back(why);
        write_boot_json(f);
    });
    if (g_stop_before_entry.load()) caps::boot_complete();  // capabilities.json is not written yet before the entry point
    std::string missed;
    if (!wait_for_file_text(paths().state / L"progress.json", "\"failed\"")) missed += " progress.json";
    if (!facts) missed += " boot.json (no facts published yet)";
    else if (!wait_for_stop_record(paths().state / L"boot.json", code)) missed += " boot.json";
    if (!missed.empty()) KLOG_W("boot: the stop goes on without seeing its record in:%s (a second each at most)", missed.c_str());
    if (!wait_for_file_text(paths().logs / L"kiln.log", last_line))
        KLOG_W("boot: the stop goes on without seeing its line in kiln.log (a second at most)");
}

// ---- the save backup at an unverified build's first start (save_backup.h, since 0.2.0-dev.32.14) ----
// The Steam folders the game client may keep its saves in: Proton's STEAM_COMPAT_CLIENT_INSTALL_PATH (the Linux Steam
// folder, through Wine's Z: drive), then HKCU\Software\Valve\Steam\SteamPath (Kiln.Saves' native service reads the same).
std::vector<std::filesystem::path> steam_roots() {
    std::vector<std::filesystem::path> roots;
    wchar_t buf[2048];
    const DWORD n = GetEnvironmentVariableW(L"STEAM_COMPAT_CLIENT_INSTALL_PATH", buf, 2048);
    if (n > 0 && n < 2048) {
        std::wstring p(buf, n);
        if (p[0] == L'/') {
            std::replace(p.begin(), p.end(), L'/', L'\\');
            p = L"Z:" + p;
        }
        roots.emplace_back(p);
    }
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS)
        roots.emplace_back(std::wstring(buf));
    return roots;
}
// The Steam app the game runs as: Steam names it to every game it starts (SteamAppId, SteamGameId; Proton also
// STEAM_COMPAT_APP_ID). Kiln compiles none in; none named (a start outside Steam): no Steam save folder is backed up.
// 0 is no app (SteamAppId of a non-Steam shortcut, inherited from a launcher that Steam started as one).
std::string steam_app_id() {
    for (const wchar_t* name : {L"SteamAppId", L"SteamGameId", L"STEAM_COMPAT_APP_ID"}) {
        wchar_t buf[64];
        const DWORD n = GetEnvironmentVariableW(name, buf, 64);
        if (n == 0 || n >= 64) continue;
        const std::string id = to_utf8(std::wstring(buf, n));
        if (!id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isdigit(c) != 0; }) &&
            id.find_first_not_of('0') != std::string::npos)
            return id;
    }
    return {};
}
// The user's Saved Games folder (its known-folder location; C:\users\steamuser\Saved Games under Proton).
std::filesystem::path saved_games() {
    PWSTR p = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_SavedGames, 0, nullptr, &p)) && p) dir = p;
    CoTaskMemFree(p);
    return dir;
}

// The first start of a game build with no verified record, on any side and from any start (launcher, Steam's Play
// button, a server's own start), whatever the answer to the unverified-build question: the save folders this game uses
// and Kiln's world records are copied before Kiln's proxy chain, any native mod or any hook (save_backup::run). Once
// per exe; its outcome is boot.json "newBuildBackup"; a failure is one of boot.json's errors (the start goes on: Kiln
// staying idle would load a modded world without its mods, which is no safer). Returns the folder of the backup this start
// made, under the game folder (kiln\backups\new-build\<id>), for the unverified-build question; else empty.
std::string new_build_backup(uint32_t side, BootFacts& f) try {
    save_backup::Env env;
    env.root = paths().kiln / L"backups" / L"new-build";
    env.side = side_name(side);
    env.exe_sha256 = image().sha256;
    std::transform(env.exe_sha256.begin(), env.exe_sha256.end(), env.exe_sha256.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    env.kiln = std::string(kVersion) + KILN_BUILD;
    env.folders = side == KILN_SIDE_SERVER ? save_backup::server_folders(paths().game)
                                           : save_backup::client_folders(paths().game, steam_roots(), steam_app_id(), saved_games());
    const NewBuildBackupConfig& c = config().new_build_backup;
    env.options.enabled = c.enabled;
    env.options.max_bytes = uint64_t{c.max_mib} << 20;
    env.options.keep = c.keep;
    env.log = [](save_backup::Level l, const std::string& line) {
        log::writef(l == save_backup::Level::Error ? KILN_LOG_ERROR : l == save_backup::Level::Warn ? KILN_LOG_WARN : KILN_LOG_INFO, "kiln", "%s",
                    line.c_str());
    };
    if (c.enabled) progress_state::step("native-early", "Backing up your saves before a new game version's first start");
    const save_backup::Result r = save_backup::run(env);
    f.new_build_backup = {{"outcome", save_backup::outcome_name(r.outcome)},
                          {"folder", r.folder.empty() ? nlohmann::json(nullptr) : nlohmann::json(u8(r.folder))},
                          {"files", r.files},
                          {"bytes", r.bytes},
                          {"reason", r.why.empty() ? nlohmann::json(nullptr) : nlohmann::json(r.why)}};
    if (r.outcome == save_backup::Outcome::Failed)
        f.errors.push_back("the save backup before this game version's first start failed (" + r.why + "); the next start tries again");
    return r.outcome == save_backup::Outcome::Made ? "kiln\\backups\\new-build\\" + u8(r.folder.filename()) : std::string();
} catch (...) {  // never the boot's end: an exception here (out of memory) is the backup's failure only
    try {
        KLOG_E("save backup: not made, an unexpected error; the next start tries again");
        f.new_build_backup = {{"outcome", "failed"}, {"folder", nullptr}, {"files", 0}, {"bytes", 0}, {"reason", "an unexpected error"}};
        f.errors.push_back("the save backup before this game version's first start failed (an unexpected error)");
    } catch (...) {
    }
    return {};
}

// The running exe's build record holds (config.h build_holds) into the gate, as rows held like the list's: `features`
// as sigdb applied them (sigdb::set_holds; none before the resolve), then every capability hold. kiln.log names each
// hold once (gates::set_build_holds), kiln.caps rebuilds the gate rows.
void gate_holds(const std::vector<BuildHold>& holds, const std::vector<BuildHold>& features) {
    std::vector<gates::BuildHeld> rows;
    for (const BuildHold& h : features) rows.push_back({h.name, h.reason, "feature"});
    for (const BuildHold& h : holds)
        if (h.capability) rows.push_back({h.name, h.reason, "capability"});
    gates::set_build_holds(rows);
    caps::holds_changed();
}

// kiln.hooks' entry rule (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md "Entry detours land where a function
// starts"), asked by the hooks engine before an entry link (raw, structured, v1 or typed; never mid) on a target in the
// exe is written. A sigdb symbol must be where a function starts by the exe's exception table (sigdb::function_start):
// a pattern that a game update left matching inside a function, or that names such a place, would otherwise put a detour
// where no call arrives with its arguments. Then the link is refused, and the features of the link owner's own
// definitions that name the symbol are held for the session (sigdb::hold_at), their kiln.caps rows with them: Kiln's
// when the owner is Kiln's (the core, owner 0, or one of Kiln's services), else the fragments that owner loaded. A mod's
// link never holds Kiln's features (it may aim at a place Kiln uses otherwise, a mid site), nor Kiln's link a mod's.
// Any other address is the caller's own (a mod's pattern, a pointer it computed): mechanism, not policy, so it is written
// as asked, with one kiln.log line when it is no function start.
static bool entry_check(KilnOwner owner, uintptr_t target, std::string* why) {
    std::string where;
    if (sigdb::function_start(target, &where)) return true;
    const std::string symbol = sigdb::symbol_name_at(target);
    if (symbol.empty()) {
        static std::mutex m;
        static std::set<uintptr_t> told;
        bool first = false;
        {
            std::lock_guard lock(m);
            first = told.size() < 1024 && told.insert(target).second;
        }
        if (first) KLOG_I("hooks: an entry detour on a place no sigdb symbol names: %s; written as asked", where.c_str());
        return true;
    }
    *why = symbol + ": " + where + "; Kiln does not detour it there on this game build";
    const bool kiln = owner == 0 || service_owner(owner);
    const sigdb::SessionHolds held = sigdb::hold_at(target, *why, kiln, owner);
    if (!held.features.empty()) caps::features_changed(held.features);
    for (const std::string& id : held.fragments) caps::fragment_rows(id);
    return false;
}

// kiln.hooks' site rule (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md "Mid-link site contracts"), asked by the
// hooks engine before a mid link on a target in the exe is written. The link owner's own definitions decide, as for the
// entry rule: Kiln's link (the core, owner 0, or one of Kiln's services) the core's site contracts, a mod's link those
// of the fragments that owner loaded. A contract there that does not hold on this build (the registers, flags or stack
// slots the links rely on moved) refuses the link, and the owner's features naming a symbol there are held for the
// session (sigdb::hold_at; the resolve held them already), their kiln.caps rows with them. A mod's link is never
// refused by Kiln's measurement, nor Kiln's by a mod's. No contract of the owner's there: written as asked.
static bool site_check(KilnOwner owner, uintptr_t target, std::string* why) {
    const bool kiln = owner == 0 || service_owner(owner);
    if (sigdb::site_check(target, why, kiln, owner)) return true;
    const sigdb::SessionHolds held = sigdb::hold_at(target, *why, kiln, owner);
    if (!held.features.empty()) caps::features_changed(held.features);
    for (const std::string& id : held.fragments) caps::fragment_rows(id);
    return false;
}

void boot() {
    snapshot_entry();  // before anything loads a DLL
    init_paths();
    BootFacts f;
    f.started_ms = now_ms();
    f.started = utc_now();
    const std::string started_utc = progress_state::utc_now_ms();
    // this boot's identity, before anything can write boot.json or capabilities.json (since 0.2.0-dev.32.17)
    f.boot_id = new_boot_id();
    f.boot_started = started_utc;
    caps::set_boot(f.boot_id, f.boot_started);
    const std::string kiln_build = std::string(kVersion) + KILN_BUILD;
    log::start();
    if (f.boot_id.empty()) KLOG_W("boot: system random sources failed; reports have no bootId (run pairing unavailable)");
    KLOG_I("Kiln %.*s%s starting (pid %lu)", static_cast<int>(kVersion.size()), kVersion.data(), KILN_BUILD, GetCurrentProcessId());
    staged_boot();  // before kiln.json, the profile and every mod: kiln/mods/<folder> is the new version from here on
    load_config();
    profile::load();
    compat::init();  // compat-rules.json (shipped, then the player's); adds overlaps and rules to state/hooks.json
    hooks::add_map_extension(&sigdb::code_patch_map);  // state/hooks.json "codePatches": who changed which code (inbox 39)
    if (profile::state().mode == KILN_PROFILE_INVALID)
        f.errors.push_back("profile " + profile::state().file + " is invalid (" + profile::state().error + "): no mods loaded");
    if (!init_image()) {
        progress_state::begin(kiln_build, side_by_name(), f.started_ms, started_utc, start_plan());
        KLOG_E("cannot parse the game image; staying idle");
        f.safe_idle = "the game image cannot be parsed";
        f.errors.push_back(f.safe_idle);
        start_proxy_chain(true);  // preserve the proxy fallback when Kiln cannot read the image
        launch::freeze_at_boot(std::string_view(side_by_name()) == "server" ? KILN_SIDE_SERVER : KILN_SIDE_CLIENT, false, f.safe_idle);
        native_mods::run_late();
        check_entry_patch(f);
        write_boot_json(f);
        caps::core_rows(false, false, f.safe_idle);
        caps::boot_complete();
        progress_state::idle(f.safe_idle);
        return;
    }
    // Server or client: its own definitions, build records and kiln.json section.
    const uint32_t side = image().side;
    apply_side(side);
    gates::configure(side, config().preview_all, config().preview);  // before early plugins or any service init
    // after apply_side: kiln.json's side section may switch .NET (clr) off or on, and the plan follows what applies
    progress_state::begin(kiln_build, side_name(side), f.started_ms, started_utc, start_plan());
    // A data-only build pack for this exe (packs.h, docs/kiln/build-packs.md): chosen once, before the record is read;
    // when one is chosen its record, definitions overlay, regmap record and engine profile stand in for this Kiln's.
    packs::set_active(packs::select(paths().kiln, paths().sigdb / L"builds" / to_wide(side_name(side)) / to_wide(image().sha256 + ".json"),
                                    side, image().sha256, kVersion, KILN_BUILD,
                                    [&](const std::filesystem::path& file, std::string* why) {
                                        return sigdb::check_overlay(paths().sigdb / to_wide(std::string(side_name(side)) + ".json"), file, why);
                                    }));
    set_build_pack(packs::active().dir);
    if (packs::active().active()) KLOG_I("build pack: %s", packs::active().reason.c_str());
    else if (!packs::active().skipped.empty()) KLOG_I("build pack: none (%s)", packs::active().reason.c_str());
    for (const auto& k : packs::active().skipped) KLOG_I("build pack %s is not used: %s", k.folder.c_str(), k.reason.c_str());
    std::string note;
    const bool verified = build_verified(side, image().sha256, &note);
    f.verified = verified;
    // The player's Continue in the launcher for this start (kiln/unverified-start.json): read and deleted on every
    // client start, so it never answers a later one; it stands in for the dialog below, nothing else.
    const bool launcher_yes = side == KILN_SIDE_CLIENT && launcher_allowed_unverified(image().sha256, launcher_start_nonce());
    // an unverified build: a copy of the saves it will load, before the question below, the proxy chain, native mods,
    // early plugins and every hook (the question names it when this start made it)
    const std::string backup = verified ? std::string() : new_build_backup(side, f);
    const bool ask = config().policy == BuildPolicy::Ask;
    const bool no_mods = g_boot_info.play_once == KILN_PLAY_ONCE_NO_MODS;
    bool allow_mods = verified || config().policy == BuildPolicy::Any;
    g_chain_allowed = allow_mods;  // an opt-out or an unanswered question stays idle if the decision step throws
    if (!allow_mods && ask) {
        if (side == KILN_SIDE_SERVER) allow_mods = true;
        else if (!no_mods && launcher_yes) allow_mods = true;
        else if (!no_mods) {
            progress_state::step("native-early", "Waiting for your answer in Kiln's dialog");
            allow_mods = ask_unverified_build(image().sha256, backup);
            g_chain_allowed = allow_mods;  // before progress reporting (which may itself fail)
            progress_state::step("native-early", "Checking build-record holds");
        }
    }
    g_chain_allowed = allow_mods;
    f.unverified_allowed = !verified && allow_mods;
    if (f.unverified_allowed) {
        allow_unverified_session();
        warn_unverified_build(side, image().sha256);
    } else if (!allow_mods) {
        const char* why = !ask ? "policy is verified-only"
                               : no_mods ? "this start is without mods"
                                         : "the player declined to continue with mods";
        f.safe_idle = "build " + image().sha256 + " is not verified (" + note + ") and " + why;
        KLOG_W("safe idle: %s; the game runs without mods", f.safe_idle.c_str());
    }

    // Capability holds precede native DLLs and early plugins. Feature holds join after resolution.
    const std::vector<BuildHold> holds = build_holds(side, image().sha256);
    // What the record qualifies on this exe (docs/kiln/sigport.md "Qualified on this build"): to sigdb with the holds
    const std::vector<BuildQualification> qualifications = build_qualifications(side, image().sha256);
    gate_holds(holds, {});
    start_proxy_chain(allow_mods);
    progress_state::step("native-early");
    compat::apply_early();  // rules that switch a listed mod off: before discovery
    launch::freeze_at_boot(side, verified, f.safe_idle);
    bool early_hooks = false;
    if (allow_mods) {
        native_mods::discover(verified);
        // Let other loaders finish scanning the game's code before Kiln or an early native mod hooks it.
        progress_state::step("native-early", "Waiting for other loaders' code scans");
        foreign::wait_for_scanners(g_boot_info.addon_log_size);
        progress_state::step("native-early", "Loading early native mods");
        native_mods::run_early();
        early_hooks = hooks::serve_early();
        progress_state::step("early-plugins");
        early_plugins::run();
    }

    progress_state::step("signatures");
    const auto definitions = paths().sigdb / to_wide(std::string(side_name(side)) + ".json");  // + <side>.d/*.json
    // the build pack's definitions over this Kiln's (when its manifest lists one; checked when the pack was chosen)
    std::filesystem::path overlay;
    if (packs::active().active() && std::filesystem::exists(packs::active().dir / L"sigdb" / L"overlay" / to_wide(std::string(side_name(side)) + ".json")))
        overlay = packs::active().dir / L"sigdb" / L"overlay" / to_wide(std::string(side_name(side)) + ".json");
    const bool resolved = sigdb::load_and_resolve(definitions, overlay);
    if (resolved) {
        gate_holds(holds, sigdb::set_holds(holds));  // before the report, the rows and every service
        sigdb::set_qualifications(qualifications);
        if (!qualifications.empty()) {
            std::string names;
            for (const BuildQualification& q : qualifications) names += (names.empty() ? "" : ", ") + q.name + " (" + q.level + ")";
            KLOG_I("build record: qualified on this game build: %s", names.c_str());
        }
        sigdb::write_report(paths().logs / L"sigdb-report.json");
        hooks::chain::set_entry_check(&entry_check);  // before the tick hook, the services and every mod's hook
        hooks::chain::set_site_check(&site_check);
    }

    const bool hooks = resolved && allow_mods;
    if (!resolved) {
        KLOG_W("safe idle: no symbol definitions (%s)", to_utf8(definitions.wstring()).c_str());
        if (f.safe_idle.empty()) f.safe_idle = "no symbol definitions for this side (" + u8(definitions.filename()) + ")";
    } else if (hooks) {
        const char* verdict = "verified";
        if (!verified) {
            if (!ask) verdict = "UNVERIFIED (policy any)";
            else if (side == KILN_SIDE_SERVER) verdict = "UNVERIFIED (dedicated server, policy ask)";
            else if (launcher_yes) verdict = "UNVERIFIED (the player chose to continue in the launcher)";
            else verdict = "UNVERIFIED (the player chose to continue)";
        }
        KLOG_I("build %s: %s%s", image().sha256.c_str(), verdict, side == KILN_SIDE_CLIENT ? " [client]" : "");
    }

    progress_state::step("services");
    if (hooks) {
        if (!tick::install()) KLOG_W("tick hook unavailable");
        uintptr_t add_listener = 0;
        if (sigdb::feature("log.mirror") && sigdb::symbol("AddLogListener", &add_listener)) {
            log::install_game_listener(add_listener);
            KLOG_I("log: game log mirror registered");
        }
    }
    f.hooks = hooks;
    if (early_hooks && !hooks) hooks::withdraw_early();
    set_runtime_state(verified, hooks);
    if (hooks) svc::init_all();
    caps::core_rows(hooks, verified, f.safe_idle);  // before the service DLLs and plugins, which add their own rows
    for (const auto& feature : sigdb::failed_features())
        if (!sigdb::held(feature, nullptr))  // a held one has its "hold:" line already (gates::set_build_holds)
            KLOG_W("feature %s unavailable on this build", feature.c_str());
    // Package files must exist before the native plugins' on_ready, including ordinary (non-OnBoot) mods.
    // Load only the file preflight here; Host.Init and all mod code retain their later startup point.
    // PIDs can be reused. Never consume an index left by a previous process with our PID.
    { std::error_code ec; std::filesystem::remove(mod_files::index_path(paths().state), ec); }
    if (allow_mods && config().clr && clr::packages_present()) {
        progress_state::step("dotnet", {}, "Preparing mod package files");
        if (!clr::prepare_mod_files(api())) KLOG_E("packages: native file views could not be prepared before plugins");
    }
    // A boot profile (an enabled mod with "boot": true) defers the six collectors' definitions to one generation that
    // is published after OnBoot: decided here, so the collectors know it in kiln_plugin_main and on_ready.
    boot_svc::decide(hooks, f.safe_idle);

    // a service may stop the start from here on (kiln.boot stop_start): its files come from the copy of these facts
    // published after each change below (g_facts), never from this frame
    g_facts.publish(f);
    boot_svc::stop_writer(&stop_state, nullptr);
    if (hooks) load_plugins();  // kiln/services/*.dll, then plugins (profile-aware), then on_ready
    else progress_state::step("plugins");
    SetEnvironmentVariableW(emf_loader::kRunningVar, nullptr); // both consumers captured it; later mods/children need no handoff
    if (allow_mods) native_mods::plugins_ready();
    if (hooks) boot_svc::bound();  // every on_ready ran: the collectors are registered
    if (hooks) arm_unload();    // on_unload at the process's exit call
    for (const auto& p : plugin_records())
        if (std::string_view(p.status) == "failed") f.errors.push_back("plugin " + p.file + ": " + p.error);
    g_facts.publish(f);
    progress_state::step("native");
    if (allow_mods) {
        native_mods::run_boot();
        native_mods::arm_world(hooks);
    }
    const auto native = native_mods::summary();
    if (native.failed) f.errors.push_back(std::to_string(native.failed) + " native mod(s) failed (state/native.json)");
    if (allow_mods && config().clr) {
        progress_state::step("dotnet", {}, "Kiln.Host");
        f.clr_tried = true;
        g_facts.publish(f);  // a boot generation's prepare (inside clr::boot) may stop the start
        f.clr_started = clr::boot(api());
        if (!f.clr_started) f.clr_error = "the .NET host did not start (kiln.log, [clr] lines)";
    }
    g_facts.publish(f);
    // Kiln.Host ran the boot mods' OnBoot and committed their generation inside clr::boot. In a boot profile anything but
    // a published generation keeps the entry point held and ends the process (KILN_BOOT_EXIT_CODE): no save loads
    // without its mods' content. The commit sits before chain.ini [late] DLLs and before the game's entry point.
    if (!boot_svc::after_clr(f.clr_started, &hold_boot, &f)) return;  // the exit adapter returned (host tests only)
    debug_descriptor::start(f.clr_started);  // kiln.json "developer_debugging": the descriptor and the control pipe
    if (allow_mods) native_mods::run_late();  // [late] chain DLLs follow Kiln hooks
    check_entry_patch(f);
    write_boot_json(f);
    g_facts.publish(f);  // the facts boot ended with: a later stop or late hold writes from these
    boot_svc::late_hold(&late_hold_boot, nullptr);
    g_stop_before_entry.store(false);
    caps::boot_complete();  // capabilities.json, then a write after each change (at most one a second)
    hooks::boot_complete();  // state/hooks.json + the foreign-hook check (kiln.hooks v2)
    compat::boot_done();
    // Without .NET no mod loads, so Kiln.Host never confirms a Kiln update this start booted: done here instead.
    if (!config().clr && side == KILN_SIDE_SERVER) {
        try {
            if (staged::confirm_kiln(paths().game)) KLOG_I("staged: the Kiln update is confirmed (.NET is off: at the end of the boot)");
        } catch (...) {
        }
    }
    KLOG_I("boot complete; handing control to the game");
    // progress.json: safe idle ends the file here; so does a .NET host that did not start (no managed mod will load);
    // otherwise the game goes on loading, and Kiln.Host (mods, content), kiln-ui (the main menu) or the server's start
    // say what comes next.
    if (!hooks) {
        progress_state::idle(f.safe_idle);
    } else if (f.clr_tried && !f.clr_started) {
        progress_state::failed(f.clr_error);
    } else {
        if (config().clr)
            progress_state::step_or_skip("mods", "Waiting for the game to load the mods",
                                         side == KILN_SIDE_CLIENT ? "they load in the game's first menu frame"
                                                                  : "they load at the server world's first step");
        else
            progress_state::step_or_skip("game", game_label(side));
        progress_state::loading();
    }
}

}  // namespace

const KilnBootInfo& boot_info() { return g_boot_info; }

}  // namespace kiln

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_boot_with_chain(const KilnBootInfo* info, PrepareChainFn prepare) {
    if (kiln::g_booted) return KILN_OK;
    kiln::g_booted = true;
    // All plugin callbacks see the handoff; neither a completed boot nor its failure fallback leaves it in children.
    struct EmfHandoffReset {
        ~EmfHandoffReset() { SetEnvironmentVariableW(kiln::emf_loader::kRunningVar, nullptr); }
    } emf_handoff;
    kiln::g_prepare_chain = prepare;
    kiln::g_proxy_boot_info = info;
    kiln::take_boot_info(info);
    try {
        kiln::boot();
        return KILN_OK;
    } catch (const std::exception& e) {
        try {  // error reporting allocates too; it must not prevent the chain fallback below
            kiln::log::writef(KILN_LOG_ERROR, "kiln", "boot failed: %s", e.what());
            kiln::caps::boot_complete();  // capabilities.json says what there is
            kiln::progress_state::failed(std::string("Kiln's boot failed: ") + e.what());
        } catch (...) {
        }
    } catch (...) {
        try {
            kiln::log::writef(KILN_LOG_ERROR, "kiln", "boot failed");
            kiln::caps::boot_complete();
            kiln::progress_state::failed("Kiln's boot failed (kiln.log)");
        } catch (...) {
        }
    }
    // outside the handlers (the throw's frames are gone): the player's chained DLLs, unless boot() already asked
    kiln::start_proxy_chain_after_failure();
    return KILN_ERR_INTERNAL;
}

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_boot(const KilnBootInfo* info) {
    return kiln_boot_with_chain(info, nullptr);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(inst);
    return TRUE;
}
