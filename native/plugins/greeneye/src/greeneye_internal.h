// SPDX-License-Identifier: MIT
// kiln-greeneye: shared between the plugin (plugin.cpp: Kiln, mod discovery, status) and the hook owner ported from
// Greeneye Loader (hot.cpp: GreeneyeHost API 2, hooks, leases, hot reload).
#pragma once

#include <string>
#include <vector>

#include <greeneye/greeneye.h>

#include "kiln_api.h"

namespace kgreeneye {

constexpr const char* kPluginId = "kiln-greeneye";
constexpr const char* kPluginVersion = "1.0.0";
// The Greeneye Loader release whose API (and behaviour) this plugin reproduces.
constexpr const char* kUpstreamVersion = "1.2.2";

void Log(const char* fmt, ...);                         // [greeneye] ... in kiln.log (and logs/greeneye-loader.log)
void ModLog(size_t index, const char* line);            // [greeneye:<id>] ... for the mod at that index
std::string Narrow(const std::wstring& w);
std::wstring Wide(const std::string& s);

}  // namespace kgreeneye

namespace hot {

// One mod from a greeneye folder's mod.json.
struct ModInfo {
    std::string id, name, version;
    std::wstring dir, dll;  // dir has a trailing backslash; dll is the full path
    size_t index = 0;       // the mod's index for ModLog
};

// What the status file and the log need about a started mod.
struct ModState {
    std::string id;
    unsigned generation = 0;  // the active generation, 0 = none
    unsigned generations = 0; // generations loaded (never unloaded)
    size_t hooks = 0;         // hook sites the mod owns
    bool hotApi = false;      // exports GreeneyeModHot
};

// Before any mod starts. hotReload: load from shadow copies, watch for reload requests, swap generations. kilnCode: Kiln's
// view of the exe file's code (kiln.hooks read_original, at most `chunk` bytes a call), for when the plugin cannot read
// the exe itself; null without one.
void Init(int side, const std::wstring& gameDir, bool hotReload, bool (*kilnCode)(uintptr_t at, void* out, size_t n),
          size_t chunk);

// The loader's own safe point for reloads in the game (top of the UI frame). After the mods started.
void InstallSafePoint();

// Loads and starts the first generation of a mod. Returns a line for the log; ok = it runs.
std::string StartMod(const ModInfo& mod, bool* ok);

// After every mod started: the reload watcher (hot reload only).
void StartWatcher();

// A safe point offered from outside (Kiln's client-world tick): pending reloads may happen here, and generations that
// stopped have their own Kiln owner revoked.
void PollFromKiln();

// Kiln's server tick (plugin.cpp subscribes it with hot reload on the dedicated server): generations that stopped have
// their own Kiln owner revoked here, on the tick thread, from the first tick on (before it, the server's reload watcher).
void RetireFromKiln();

// G5b: a hook site's jump the hook owner wrote for a mod (told after the stopped threads resumed, never while they are
// stopped): plugin.cpp records it as the mod's raw entry in kiln.gate (greeneye:<mod>, KEEP: code is behaviour, D7).
using NoteFn = void (*)(const std::string& mod_id, uintptr_t at, const uint8_t* before, const uint8_t* after, size_t n);
void SetNote(NoteFn fn);

void Stop(); // stop reload work; code and generated trampolines remain pinned for live mod threads
std::vector<ModState> Describe();

// kiln_greeneye_bridge (0.2.0-dev.32.17): whether `token` is a GreeneyeHost token handed to a mod, and that mod's id. Any
// thread; takes only the token table's own lock.
bool ModOfToken(const void* token, std::string* mod_id);

// kiln_greeneye_bridge (bugs-1206): the own Kiln owner of the generation `token` names, made by make(mod id) on its first
// call (bridge.h Tokens::owner). KILN_ERR_NOT_FOUND: not a token handed out; KILN_ERR_REVOKED: the generation stopped (its
// successor took over, or its start was declined) and was retired; KILN_ERR_UNAVAILABLE: make gave 0. Any thread; takes
// only the token table's own lock.
KilnResult OwnerOfToken(const void* token, KilnOwner* out, KilnOwner (*make)(const std::string& mod_id));

// How a stopped generation's own Kiln owner is revoked (plugin.cpp: kiln.hooks revoke_owner, then owner_revoke). Set before
// the first StartMod; called at the loader's safe points with no lock of the hook owner held.
using RevokeFn = void (*)(KilnOwner owner);
void SetRevoke(RevokeFn fn);

// Test hooks for the conformance host: the GreeneyeHost functions, reachable without a mod.
uint8_t* FindForTest(const char* pattern);
void ReadForTest(const void* p, void* out, size_t n);

}  // namespace hot
