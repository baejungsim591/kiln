# Native mods (DLL mods)

A native mod is one or more DLLs that Kiln loads with `LoadLibrary`. It may know nothing about Kiln (a plain DLL mod
whose `DllMain` does the work) or be Kiln-aware (an `init` export that gets the Kiln API). Each mod folder has a
`native.json`. Contract: [launcher/contracts.md](launcher/contracts.md) 5.4 and 5.9, `schema/native.schema.json`,
`native/core/abi/kiln_native.h`. Profiles and chain.ini: [profiles.md](profiles.md). One DLL that also runs under
Ultimate ASI Loader when Kiln is not installed: [modding/native-asi.md](modding/native-asi.md).

## Where they come from
- The profile's `mods.native` entries (folders, usually in the launcher library), in profile mode.
- The drop-in folder `<game>/kiln/native/<folder>/` (a folder with `native.json`): with no profile, or when the
  profile's `dropins` includes `native`. A drop-in whose id the profile lists too is skipped. A `.disabled` file in a
  drop-in folder switches it off. Servers use `kiln/native/<id>/` (the launcher syncs it there).
- Not under play-once `no-mods` (only Kiln's own data writers load there, restore-only), not with an invalid profile.

## native.json
```jsonc
{
  // comments and trailing commas are allowed
  "format": 1,
  "id": "creative-mode",                 // required, [a-z0-9][a-z0-9._-]{0,63}
  "version": "1.3.0",                    // required, semver
  "name": "Creative Mode",
  "side": "client",                      // client (default) | server | both
  "dlls": ["creative.dll", "lib/creative-ui.dll"],   // required: relative paths, loaded in this order
  "phase": "early",                      // early (default) | boot | world | dllmain
  "init": "kiln_native_init",            // optional export of dlls[0]; null = a plain DLL mod
  "requires": ["fps-unlock"],            // must be present and load first, else this mod fails
  "after": [], "before": [],             // ordering only, when present
  "incompatible": ["creative-legacy"],   // or {"id": "<range>"}
  "enabled": true,                       // default switch; the player's state and the profile override it
  "kiln": ">=0.2.0-dev",                 // Kiln versions it works with
  "builds": [],                          // exe sha256s it was made for; others load with the note "untested build"
  "gate": 1                              // (0.2.0-dev.32) built for the Gate: generation 1, see below
}
```
Unknown keys are kept and logged as a warning.

`gate` (0 or 1, since 0.2.0-dev.32): the Gate's generation of the mod, which Kiln declares for its owner (kiln.gate
`declare_generation`). 1: built for the Gate: its kiln.hooks `write_owned` is the Gate's raw write (queued for the Gate's
turn off the world thread, refused for memory that is not game data) and its relative Gate writes stack on the value
beneath. 0 or absent: built before it: `write_owned` lands at once, as kiln.hooks' writes always did. Another value is
ignored with a warning. Sample: `native/samples/native-raw`.

## Phases
| Phase | When | Hooks | Notes |
|---|---|---|---|
| `dllmain` | in the mod's `DllMain`, after the build decision and before the game entry point | no Kiln yet | listed in `kiln/chain.ini [profile]` (the launcher writes it); `init` not allowed; inside the loader lock: start a thread, never wait. A drop-in dllmain mod loads only when chain.ini lists it |
| `early` (default) | first in `kiln_boot`, after the log, kiln.json, the profile and the build check, before anything is hooked | `hooks_enabled` 0 | runs when the build policy allows mods |
| `boot` | after Kiln's service DLLs and plugins (`kiln_plugin_main` + `on_ready`) | as Kiln decided | may run without resolved hook definitions (then services answer NULL) |
| `world` | at the first world start: the server world on a dedicated server, the client world in a game client | on | on that world's thread (server: GameServer/tick thread; client: main thread); skipped in safe idle |

Within a phase the order follows the managed resolver's rules: `requires` (a dependency), `after`, `before`, ties by
id; a cycle fails every mod in it ("load-order cycle: a -> b -> a"), its dependents fail next. A mod may require one
of an earlier phase, not a later one. A dllmain mod whose DLL `kiln/chain.ini [late]` defers loads after everything
else in `kiln_boot`, so an `early` or `boot` mod cannot require it: that mod fails at startup with the reason
(`requires <id>, whose DLL kiln/chain.ini [late] loads after the plugins ...`). A `world` mod can. Each DLL loads with `LoadLibraryExW(LOAD_WITH_ALTERED_SEARCH_PATH)` under an
SEH guard (a fault marks the mod failed, a crash report is written, the game goes on). **Kiln never calls
FreeLibrary** on a native mod.

## Switches and policy
- Enabled precedence: a profile entry with `enabled: false` wins, then `<configDir>/native.json`
  (`{"format": 1, "mods": {"<id>": {"enabled": false}}}`, written by the launcher), then native.json `enabled`.
- `kiln.json` supports `native.policy` in the top-level, server and client sections. `always` is the default
  and loads native mods. `verified-only` loads them only on a verified build; an unverified session that was allowed to
  continue (Yes to Kiln's question, policy `any`, a dedicated server) counts as `always`. `never` disables native mods,
  including profile DLLs loaded by the proxy. An idle session skips native mods and the proxy chain. A DLL deferred by `chain.ini [late]` also follows its mod's side and enable switches.
- A mod switched off after the proxy loaded its DLL (a compat rule, `<configDir>/native.json`, a profile entry) still
  runs: the loader shows it as `loaded` with a note, and a compat rule for it is reported as not applied. Activate the
  profile again in the launcher so `chain.ini` leaves the DLL out.
- Other checks: the side, `kiln` (a dev build counts as its release), missing DLLs, `requires`, `incompatible`.

## A Kiln-aware native mod
```c
#include "kiln_native.h"

__declspec(dllexport) int KILN_CALL kiln_native_init(const KilnNativeContext* ctx) {
    if (ctx->size < sizeof(KilnNativeContext)) return KILN_NATIVE_INIT_UNSUPPORTED;  /* older core */
    ctx->api->log(ctx->owner, KILN_LOG_INFO, (KilnStr){"hello", 5});
    if (ctx->hooks_enabled) { /* services: ctx->api->service("kiln.players", 1), subscribe_tick, ... */ }
    return KILN_NATIVE_INIT_OK;  /* or _FAILED (state failed), _UNSUPPORTED (state unsupported, not an error) */
}
```
`init` runs once, right after `dlls[0]` loads (the other DLLs load after it), on the thread of its phase. The context
(and its strings) lives for the process:
- `api`: the same `KilnApi` as plugins get. `owner`: owner `native:<id>` of everything you register; it is revoked
  when init fails, faults or returns UNSUPPORTED.
- `module`: `dlls[0]`'s HMODULE. `id`, `version`, `directory` (the mod folder).
- `config_dir`: `<configDir>/native/<id>` and `data_dir`: `<dataDir>/<id>`, both created before init.
- `phase`, `side`, `hooks_enabled`, `play_once`.
- `api->service(KilnStr{"kiln.profile", 12}, 1)` answers in every phase, safe idle included.
Sample: `native/samples/native-mod/` (phase boot). Template for tests: `native/samples/native-test/`.

**Service headers, one name per struct.** `services/kiln_world.h` and `services/kiln_abilities.h` each had a struct named
`KilnProgramInfo` (a Kiln ECS program's state; an Impact program in the ImpactRegistry), so no translation unit could
include both. Since 0.2.0-dev.29 they are `KilnWorldProgramInfo` (kiln.world's `program_info`) and
`KilnImpactProgramInfo` (kiln.abilities' `program_info`), with the same layouts. Write those names. `KilnProgramInfo`
still compiles as an alias of the struct of whichever of the two headers comes first in the file
(`KILN_PROGRAM_INFO_ALIAS` is 1 for kiln_world.h's, 2 for kiln_abilities.h's), so code that includes one header keeps
building; in a file with both, the old name means the first header's struct. `native/core/tests/test-abi-headers.sh`
compiles both orders (C and C++).

## At exit: `on_unload` (plugins only, not native mods)
A native mod gets no call at exit. A plugin (`kiln_plugin_main`, `kiln_api.h`) may set `KilnPluginInfo.on_unload`:
Kiln calls it once when the game process exits normally with code 0, at the process's exit call: after the game saved,
closed its worlds and returned from main, before Windows ends the other threads and before any `DLL_PROCESS_DETACH`.
- **Where it is on:** under Wine (Linux servers, Proton, the Steam Deck). On native Windows a plugin's is off by default
  (as of 0.2.0-dev.32.9), because it has not been proven there; the exit link still runs Kiln's own exit steps there (the task
  pool parks, the engine's gate closes). `"unloadAtExit"` in `kiln/kiln.json` decides: `"auto"` (default, the rule
  above), `"on"`, `"off"` (no exit link anywhere, Kiln's own steps included). kiln.log's `unload:` line at boot says
  which and why.
- **Proven:** a dedicated server stopped with Ctrl-C, SIGINT or by the launcher (lab). The client's normal quit is
  expected to call it too, but its exit code is not yet confirmed to be 0: not run in a client.
- **Order and thread:** Kiln's own exit steps first: Kiln's own services, then the task pool parks (no task body or
  `done` runs any more, so don't wait for your own tasks), then every plugin that loaded, last loaded first
  ([services/tasks.md](services/tasks.md#exit)); each on a thread Kiln starts for it while the exiting thread waits.
- **Limits:** 3 s per handler, 10 s for all. A handler that has not returned is given up and named in kiln.log; after
  10 s the rest are not called. A fault is caught (kiln.log and a crash report) and the next handler runs.
- **Do:** write your own files atomically; stop your own threads and wait for them briefly.
- **Do not:** touch game memory or call game code, post to or wait for a world thread or the main thread, use
  LoadLibrary or FreeLibrary, restore patched game code, or end the process.
- **Not called:** a killed process, a crash (also one the game catches and ends with a non-zero code), any non-zero
  exit, safe idle, early plugins (`kiln_plugin_early`) and native mods.

## A mod that finds game functions by their bytes
A plain DLL mod that looks game code up by its first bytes once at startup (Building Tools, 4 s after it loads) misses a
function Kiln has hooked at that spot. What Kiln keeps clear for which mod, the registry that lists it
(`sigdb/foreign/`) and what such a mod can do: [engines/README.md](engines/README.md#mods-that-find-game-code-by-its-bytes).

## Status: `<game>/kiln/state/native.json`
Rewritten after the discovery and after each phase:
```json
{ "format": 1, "pid": 412, "written": "…", "policy": "always", "phase": "boot", "hooks": true,
  "mods": [ { "id": "creative-mode", "version": "1.3.0", "folder": "Z:\\…", "source": "profile", "phase": "early",
              "state": "loaded", "reason": null, "notes": [], "loadIndex": 0,
              "dlls": [ { "file": "creative.dll", "status": "loaded", "error": 0, "ms": 3.1 } ],
              "init": { "export": "kiln_native_init", "result": 0, "fault": null, "ms": 0.4 } } ] }
```
States: `pending` (its phase has not run yet), `loaded`, `failed` (reason), `disabled`, `skipped` (other side, phase
world in safe idle, a dllmain mod not in chain.ini, a drop-in the profile overrides), `policy`, `unsupported`.
`kiln.log` has one line per mod (`native mod <id> <version> loaded (boot, 1 DLL(s), kiln_native_init ok, 1.2 ms)`), and
boot.json a summary (`native: {loaded, failed, pending}`).

**Off, but its DLL is also a proxy** (0.2.0-dev.31.12). Kiln's proxy loads `kiln/chain.ini [chain]` (the `dinput8.dll` the
installer moved to `kiln/chain/`) and `dinput8-chain.ini` at its entry gate, once Kiln has decided about the game build
(a start without mods loads none of them). So a
mod that is off (in the profile, in `<configDir>/native.json`, or by default) whose DLL the player also put in as such
a proxy (the same bytes) runs all the same. Its row keeps the reason it is off and adds that its DLL loads as a chain
proxy, which line names it and how to take it out (`;` in front of the line in `kiln\chain.ini`, or the line out of
`dinput8-chain.ini`, or the file out of the game folder); `chainProxy` is that path, and `kiln.log` has a warning with
the same text. A phase dllmain mod then reads `loaded` when every one of its DLLs loads that way (loading its DLLs is
the mod); with only some of them chained it stays `disabled` and the reason says how many load. Any other phase stays
`disabled`, since Kiln does not call its `init` (its `DllMain` still ran). Host test: `native/core/tests/test-chain-copy.sh`
(`src/chain_copy.h`).

## Testing
- `mods/tests/native-test/stage.py`: 18 cases (each phase, ordering, requires, a cycle, a failing / unsupported /
  faulting init, side, switches, a missing DLL, an old `kiln` range, an untested build) as drop-ins or as a profile
  with Z:\ paths. Each Kiln-aware case logs `native-test <id>: <check> PASS|FAIL`.
