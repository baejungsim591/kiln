// SPDX-License-Identifier: MIT
// kiln-greeneye: shared between the plugin (plugin.cpp: Kiln, mod discovery, status) and the hook owner ported from
// Greeneye Loader (hot.cpp: GreeneyeHost API 2, hooks, leases, hot reload).
#pragma once

#include <string>
#include <vector>

#include <greeneye/greeneye.h>

#include "kiln_api.h"

// Greeneye's hooks at a function's start are links in kiln.hooks' chain (SetChain below, hot.cpp ChainHook). The host tests build
// their chain wiring only when this is defined, so they run Greeneye's own jump on a base without it.
#define KILN_GREENEYE_HAS_CHAIN 1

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
    size_t chained = 0;       // of them, the hooks that are links in kiln.hooks' chain (the rest are Greeneye's own jumps and calls)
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
// stopped are retired (their own Kiln owner's revoke handed to Kiln's tick, SetRevoke).
void PollFromKiln();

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

// How a stopped generation's own Kiln owner is revoked (plugin.cpp, bridge.h release: its kiln.hooks hooks now, the owner on
// Kiln's tick thread). `successor`: the token of the mod's active generation when Swap retired this one (it took over),
// else NULL. `direct`: before the first tick (on_ready), so the owner may go at once. Returns the words for the log line
// ("its Kiln owner was revoked ..."). Set before the first StartMod; called at the loader's safe points with no lock of
// the hook owner held.
using RevokeFn = const char* (*)(KilnOwner owner, const void* successor, bool direct);
void SetRevoke(RevokeFn fn);

// At each of the loader's safe points, after the retirements (greeneye-run-idle): plugin.cpp hands the revokes that wait for
// the main menu to KilnApi.run_idle again (bridge.h IdleRevokes). Set before the first StartMod.
using RetryFn = void (*)();
void SetRetry(RetryFn fn);

// How a hook at a function's start becomes a raw link in kiln.hooks' chain (plugin.cpp, over chain_place.h). `place`: a link of
// mod `mod_id`'s owner (the loader's own safe point is the id ""), `fn` its entry; KILN_OK has written *original (the link's
// continuation, before the link can be reached) and *link. Anything else says in *why (static text) why the hook keeps
// Greeneye's own jump; KILN_ERR_REVOKED (the mod's owner was revoked) refuses the hook instead. `revoke` takes a link out
// again (a start that did not finish). Either may be called from any thread that starts a generation, with no lock of the hook
// owner held. Set before the first StartMod; null: every hook is Greeneye's own jump.
using PlaceFn = KilnResult (*)(const std::string& mod_id, uintptr_t target, void* fn, void** original, KilnHandle* link,
                               const char** why);
using RevokeLinkFn = void (*)(KilnHandle link);
struct ChainFns {
    PlaceFn place;
    RevokeLinkFn revoke;
};
void SetChain(const ChainFns* fns);

// Test hooks for the conformance host: the GreeneyeHost functions, reachable without a mod.
uint8_t* FindForTest(const char* pattern);
void ReadForTest(const void* p, void* out, size_t n);

}  // namespace hot
