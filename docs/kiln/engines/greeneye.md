# Greeneye Loader mods on Kiln (kiln-greeneye)

Kiln loads unmodified mods for **Greeneye Loader** 1.2.2 (MIT, [Greeneye0/greeneye-loader-enshrouded](https://github.com/Greeneye0/greeneye-loader-enshrouded))
through `kiln/plugins/kiln-greeneye.dll`: The Worst Map Mod, Find, Quick Deposit, Town Portals, Embervale Teleport,
Hollow Halls Progression. You do not need Greeneye's `dbgcore.dll`. Greeneye Loader does not start under Wine or
Proton; on Kiln its mods do.

## Install a mod

Add the mod's zip to the Kiln Launcher's Library (a release that ships Greeneye's `dbgcore.dll` too is fine: the loader
is left out, Kiln does not need it) and switch it on in a profile (`mods.greeneye`, see [README.md](README.md)). Or put
the mod where Greeneye Loader would put it, `<game>/greeneye/<id>/` with its `mod.json` and DLL.

**Where a profile's Greeneye mod runs from (since dev.24).** Greeneye's API gives a mod its folder as
`...\greeneye\<id>\` (`modDir`), and mods keep their settings, logs and per-world data there: The Worst Map Mod writes
`minimap_config.ini`, `looted_chests.ini`, `defeated_bosses.ini`, `unlock_map_markers.log` and
`UnlockMapMarkers.status` next to its DLL, and its page tells players to edit `greeneye\unlock-map-markers\minimap_config.ini`.
So activation copies each enabled Greeneye mod of the profile to `<game>/greeneye/<library id>/` (Kiln's copy: marker
`.kiln-library.json`, receipt `kiln/state/library-placements.json`) and `profile.json` names that copy, with or without
Greeneye's own `dbgcore.dll`. kiln-greeneye and Greeneye Loader then run the same folder. What a mod writes there is the
player's: it stays when a new version replaces the copy, and waits in `kiln/kept-mod-files/greeneye/<id>/` while the
mod is switched off, after "No profile" and after uninstalling Kiln (Greeneye Loader, and kiln-greeneye without a
profile, would run anything left in `greeneye/`); a copy whose own files the player changed stays and is reported. A folder the player put in `greeneye/`
under that name, or holding the same mod (the same `mod.json` id), is never touched: the profile then names the Library
entry, as for a play-once start with another version. So does a mod Kiln could not place (an id that is no safe
Windows folder name, a linked `greeneye` folder, a changed or unreadable Library entry, a copy that could not be
published): the launcher shows a warning with the reason (a copy that stays in `greeneye/` is listed as kept), and the
other mods, the profile switch and Play go on. When publishing the copy fails after the files were moved out of the
Library entry (below), they go back into the entry the mod then runs from. The forms `profile.json` gets for a
placed copy: `Z:\...\greeneye\<id>` (Proton with the Z: drive), `C:\...\greeneye\<id>` (Windows), and
`../greeneye/<id>` relative to `<game>/kiln/` (copy mode); otherwise the forms of a Library entry as before (the
Library path, or `profiles/<profile>/greeneye/<id>` in copy mode). Up to dev.23 the profile named the Library entry
(`library/greeneye/<id>/<version>+<hash>/`), so the mod wrote into the Library: settings were lost with every new
version, and a later placement for Greeneye Loader refused the changed entry ("library hash mismatch"). The first
placement moves those files out of the entry into the copy (only when the entry without them is exactly the import,
and never over a file already kept for that mod). In copy mode, with a core that reads `../greeneye/<id>`, no second
copy is kept under `kiln/profiles/`.

`kiln/logs/kiln.log` has one line per mod, for example
`[greeneye] Find 1.4 (folder): started (active generation 1 (0 ms))`. The lines a mod sends through `host->log` appear
as `[greeneye:<id>] ...`, and in `kiln/logs/greeneye-loader.log` (the file Greeneye's bug reports ask for). Many mods
write their own log in their folder instead (The Worst Map Mod's `unlock_map_markers.log` says which code sites it
found and patched): the launcher's support report (Logs > Save report) carries each Greeneye mod's `*.log` and
`*.status` files and Greeneye Loader's `greeneye/loader.log`. `kiln/state/greeneye.json` has the engine's `status`
(`running`, `stepped aside`, `failed`, `idle`), the counts `started` and `failed`, and every mod with its status,
reason, folder, generation, hook count and `chained` (how many of those hooks are links in [Kiln's hook chain](#kilns-hook-chain)). "started" means `GreeneyeModStart` returned true; what the mod then patched
is in its own log.

**When a mod does not start (since 0.2.0-dev.31.26, kiln#157).** A mod that returns false from `GreeneyeModStart`
often logs only its own words ("unsupported game signatures"). Kiln then adds what the mod asked of it while it
started, one line before the mod's outcome (`did not start`), for example (a made-up mod):

    [greeneye] Some Mod: while starting it asked find for 12 signatures in the game's code (exe file); not found: 1 ("48 8B 05 ?? ?? ?? ?? 48 85 C0 74 ?? 8B 48 10"); 2 reads returned the game's own bytes under another module's hook (rva 0x40e5f6, 0x87ba02)

It counts the signatures, names up to four that `find` did not find (a pattern longer than 72 characters is cut to 69
and "..."), and names up to four places where `read` returned the game's bytes from under another module's hook
(below). The code in brackets is where `find`'s code came from: `exe file`; `exe file (Kiln's view; the plugin's own
read: <why>)`; or `live: <why>`, the snapshot of the live code when neither view of the exe could be had. A mod that
asked `find` for nothing gets "asked find for no signatures", without a source. When every signature was found and the
mod itself returned false, the line ends with "so it declined for a reason of its own": the mod's own lines before it
say which. A mod that crashed, had a hook refused or failed for another reason on Kiln's side gets the line without
that ending (the outcome after it says why), and no line when it asked nothing at all. A mod that starts gets the line
only when one of its reads saw through such a hook, without the signature count.

**The outcome names missing signatures (since 0.2.0-dev.32.9).** A mod that returned false while a signature it asked
`find` for was not found has the outcome `did not start: 2 of its 12 signatures were not found in the game's code`, in
kiln.log and as its reason in `greeneye.json`: made for another build of the game. The launcher's Play page then says
the mod "needs an update from its author for this game build" ([launcher/app.md](../launcher/app.md), `launch_state`
`failed`), as it does when the mod's own `*.status` file in its folder says a `state=error_*` (The Worst Map Mod writes
`state=error_signature_not_found` when its own scans fail, although every signature it asked Kiln for was found). A
plain `did not start` there reads "chose not to start (see Logs)". In the game, the first main menu of a start shows
one toast when any mod needs attention ("Kiln: 3 mods did not start. See Mods in the Kiln menu, or the launcher's Play
page."), for mods of every kind.

## Which mods load

Exactly Greeneye Loader's rules, read from the same `mod.json` fields with the same lenient reader:

| Field | Meaning | Default |
|---|---|---|
| `id` | the mod's id | the folder's name |
| `name`, `version` | shown in the log | the id, `?` |
| `dll` | the DLL to load | `<id>.dll` |
| `side` | `client`, `server` or `both`: a mod for the other side is skipped | `client` |
| `api` | the API the mod needs: above 2 is refused | `1` |
| `enabled` | `false` skips the mod | `true` |

One difference: Kiln reads the DLL's export table from the file first and refuses a DLL without `GreeneyeModStart`
without running it (Greeneye Loader loads it, then finds no entry). The DLL must remain inside its mod folder,
without symlinks or junctions; file and directory handles stabilize validation and loading.

The mods start in `on_ready`, before the game's entry point, the moment Greeneye Loader starts them when it loads as
`dbgcore.dll`.

## Hot reload (mod developers)

As in Greeneye Loader: create `<game>/greeneye/hotreload.enable`, copy a new build over the mod's DLL, then create
`<mod folder>/reload`. Each generation loads from a shadow copy in `<mod folder>/.hot/`; `<mod folder>/hotload.status`
says `active generation N` when the swap happened. What the old generation registered with Kiln through
`kiln_greeneye_bridge` is released then ([below](#reaching-kiln-from-a-greeneye-mod)). Safe points: the top of the
game's UI frame (found by Greeneye's pattern), a mod's `host->poll`, the loader's watcher thread on a dedicated server,
and on Kiln also each client-world step.

## When Greeneye Loader is installed too

See [README.md](README.md#when-the-other-loader-is-installed-too). Greeneye's own claim decides: whichever loader
atomically creates the expected named claim first runs the mods; the other stays idle if it honors the same claim.

## API coverage

GreeneyeHost API 2 has 9 functions, 8 data fields and 2 entry points a mod exports. **All 19 are implemented.** The
hook owner (hooks, leases, generations, reloads) is Greeneye Loader's own code, ported (`native/plugins/greeneye/src/hot.cpp`),
so Greeneye mods chain onto each other and onto Creative Mode's hooks as they do under Greeneye Loader. A hook at a
function's start joins Kiln's own detour chain as a link ([below](#kilns-hook-chain)). "Tested" names the check in `native/plugins/compat/tests/run.py` (host) or the lab run.

| Greeneye API | Kiln implementation | Kiln C# equivalent | Status / tested |
|---|---|---|---|
| `size`, `apiVersion` (2) | filled as Greeneye Loader 1.2.2 | - | full; host `api_version` |
| `side` (1 client, 2 server) | from Kiln's side | `ModInfo.Side` | full; host `side=1`, `side=2`; lab `side=2` |
| `modDir`, `gameDir` (trailing `\`) | the mod's folder (Kiln's copy in `greeneye\<id>\`, a folder in `greeneye\`, or a Library entry: see Install), the game folder | `ModInfo.Directory` | full; host `mod_dir_slash`, `game_dir_slash` |
| `log(line)` | `[greeneye:<id>]` in kiln.log + `greeneye-loader.log` (one log function per mod, so lines carry the mod's id) | `ModContext.Log` | full; host, lab |
| `generation`, `hotReload`, `token` | ported hook owner | Kiln's own mod reload | full; host `generation=2`, `hot_reload_flag` |
| `enter(token)` / `leave()` | ported: per-mod shared gate, nestable per thread; active only for the active generation | `HookHandle` removal waits for running handlers | full; host `lease_inactive_while_starting`, detour +1000 runs under an active lease |
| `find(pattern, module)` | unique match in the exe file's relocated `.text`, checked against the loaded image's headers and code section, with other live code changes kept; when the plugin cannot read the exe itself, Kiln's verified view of the same file (kiln.hooks `read_original`, the code sigdb scans; since 0.2.0-dev.31.26); if neither is available, the previous live snapshot and lookup behind hook jumps; `module` may be null or the main executable handle | **new** `OriginalCode.FindUnique` / `TryFindUnique` (reads the exe file: before every hook) | full; Linux host `native/plugins/greeneye/tests/run.sh` (short and interior patches, ambiguity, fallback); Windows host `find`, `find_wildcard`, `find_ambiguous`, `find_other_module_null`, `find_after_hook`; lab: found the game's chat-log function behind Kiln's own detour |
| `read(p, out, n)` | the code `find` matches (since 0.2.0-dev.31.26, kiln#157): live bytes with every Greeneye slot's saved bytes laid back and, while `find`'s code is the exe file's, the file's bytes under every other recognised hook (a jump to outside the image with the nops behind it, or a call sent outside the image: Kiln's own detours, hosted ShroudForge's, other loaders'), also one written after the first `find`; a byte another mod changed in place stays the live one, as in `find` | **new** `OriginalCode.Read` (the file: before every hook) | full; Linux host `read-*` scenarios (a redirected call, a jump with nops, a later hook, an in-place patch beside a hook, a dense place); Windows host `read_before_hooks`, `read_original`; lab `lab_read` |
| `hook(target, detour, len, prologue, n)` | ported: 12..32 bytes. At a function's start (the exe's exception table says so) it is a **link in Kiln's hook chain** ([below](#kilns-hook-chain)): the mod's original is the rest of the chain, then the game's function. Anywhere else, or when the chain cannot take it, Greeneye's own `mov rax; jmp rax` to a thunk, a trampoline that runs the original or the given prologue, chained onto an existing `mov rax`, `jmp rel32` or `jmp [rip]` | `Hooks.Detour` (Kiln's detour chain) | full; host `hook` (+1000), `short_hook_refused` declines the start; `greeneye-chain-test`, compat `greeneye_*` |
| `redirectCall(call, detour)` | ported: points one `call rel32` at a thunk near it | `Hooks.Mid` at the call site | full; host `redirect_call` (+100) |
| `poll()` | ported safe point | - | full; host `poll_returns` |
| `keep(key, size)` | ported: zeroed block per key for the process life (shared across mods, as upstream) | **new** `Keep.Block` / `Keep.Span<T>` | full; host `keep_same_block` (zeroed, then the same block after a reload) |
| `GreeneyeModStart(host)` export | called once per generation under a fault guard | `Mod.OnLoad` | full; host, lab |
| `GreeneyeModHot()` export: `prepare`, `ready`, `resume` | ported reload protocol | - | full; host tests prepare/ready/resume, reentrant own-hook calls, and faulting/invalid hot factories |

**Why `read` differs from Greeneye Loader's.** Under Greeneye Loader, `find` and `read` both see the live code
(`find` also looks behind a hook at a function's start), so another loader's jump shows in both. Kiln's `find` matches
the exe file's code, so a function another module hooked is still found by its own bytes. Up to 0.2.0-dev.31.25 `read`
stayed upstream's: it returned the live bytes, and the hook's bytes showed where `find` had just matched the
original ones. A mod that found a call or a global load by its pattern and read the operand inside the match then got
the hook's jump or a relay's address. Hollow Halls Progression 1.0.5 called its signatures unsupported on 31.24
(kiln#157). The same DLL had started on the same exe under 0.2.0-dev.29.19 (another player's report of 20 Nov 2026),
hosted ShroudForge's two main menu call relays included. The 31.24 start's `hooks.json` lists 40 hooked places that
one's does not: 30 of Kiln's own newer detours, several of them a jump over an instruction inside a function (a struct offset or a branch a
pattern can cover), and 10 of the ShroudForge mod fcu-render-observer. `find` gave it the same answers as on an
unhooked game (the player's 135 hooked places, rebuilt over client 26430625, change none of the code `find` matches);
`read` was the answer that differed, so it is the likely cause. Hollow Halls Progression itself has not been run
against the change: its DLL is not in Kiln's tests. `read` now returns the bytes `find` matched. A mod that wants the
live bytes reads the memory itself: `read` keeps a byte changed in place, but a jump or a call to outside the image that
a mod wrote itself (not through `hook` or `redirectCall`) reads as the exe file's bytes, like any other module's hook.

## Kiln's hook chain

A hook a mod places at the **start of a game function** is a raw link in Kiln's own chain for that
function (`kiln.hooks` v2, [../services/hooks.md](../services/hooks.md)), the way kiln-emf's and kiln-shroudtopia's mod hooks
are, and no longer a jump of Greeneye's own written over Kiln's detour. That matters to Kiln's own links on the same
function: they read the game's `caller()` (the return address of the game's call that entered it), where a Greeneye detour
in front of them used to make it the detour's address. Kiln's chat commands hold a typed line back by that address, so a
Greeneye mod hooking `ChatLogAdd` (Radiance, Unlock Map Markers, Hollow Halls Progression, Quick Deposit) hid every typed
line from Kiln.Chat. The same holds for every other Kiln site that tells calls of a function apart.

- **Which hooks.** `hook()` at an address that is a function's start in the exe's exception table, with no `prologue` or
  with exactly the game's own bytes there. The link's priority is 1 and it is newest first, as for every hosted engine's
  mod links: a mod's detour runs before Kiln's own links (priority 0) and a newer mod's before an older one's, across
  engines. A mod that hooks one function twice runs its second hook first. Its owner is the mod's Gate sub-owner
  `greeneye:<id>` (label `greeneye:<id>`; the loader's own safe point is `greeneye:loader`), so `state/hooks.json` lists it there, `code_state` answers `MANAGED`, and Kiln logs no "hooked over" line for it.
- **Order with Kiln.** A mod that hooks first and a Kiln service that hooks later (and the other way round) give the same
  chain: the mod's link, then Kiln's (a Kiln link that asks to run first, at a priority above 1, still does). Before,
  Kiln chained over the mod's jump and ran first.
- **What stays Greeneye's own jump** (the mod works as before; the per-mod line in `kiln.log` says how many and why,
  `N hook(s) in Kiln's hook chain, M with Greeneye's own jump (why)`): a `hook()` at an address inside a function; a
  `prologue` that is not the game's bytes (a deliberate rewrite that Kiln's relocation would drop; kiln.log names the mod
  and the place once); `redirectCall`; a function `kiln.hooks` does not take (the code is protected, the registry has no
  free target slot, or only the last 128 are left: those are kept for Kiln's own hooks, and a function that has a Kiln
  detour already still takes a link). Where such a jump goes over a Kiln detour that was there first, Kiln's links on the
  function still see the mod's address as `caller()`; the stack walk (`kiln::game_caller`, `kiln_call_site.hpp`) is what
  the Kiln sites that use it fall back to. A Kiln hook placed after the jump chains over it and runs first, as before.
  A mod whose Kiln owner was revoked is refused the hook (its start is declined).
- **Reloads** are unchanged. The link's entry is the slot's thunk, and a swap only stores the thunk's destination. A place a
  new generation hooks for the first time is a link from the start, passing straight through until the swap makes it call
  the new detour; a generation that does not start has its new links revoked. Links are never removed otherwise: Greeneye
  has no unhook, and a generation's trampoline stays valid for as long as a thread may hold it.
- **What a mod may assume about its trampoline.** It can be called from the moment `hook()` returns, on any thread, for the
  life of the process, and runs the rest of the chain and then the game's function, once per call. It is a jump stub, not a
  copy of the function's first bytes: do not read, copy or patch its bytes. `len` and `prologue` are not used when the hook
  is a link (Kiln's detour relocates the function's own first instructions). Calling the **target's address** instead of
  the trampoline enters the whole chain again, the mod's own detour included, and replaces the caller record of the outer
  call: a detour that adds a chat line of its own through `ChatLogAdd` before it passes the player's line on can still
  hide that line from Kiln (the same limit as for EMF and Shroudtopia links). Leases are unchanged; the trampoline takes none.

## Kiln C# additions

In `Kiln.Hooks` (`managed/services/Kiln.Hooks/OriginalCode.cs`), for advanced Kiln mods only (`"advanced": true` in
`kiln.mod.json`; an ordinary mod gets `InvalidOperationException`). These calls need the calling mod's context: from
`OnLoad` or a Kiln callback. A background thread or a raw job handler is refused even in an advanced mod, so cache the
addresses, bytes or blocks it needs during `OnLoad`, and catch every exception inside a raw unmanaged callback:
- `OriginalCode.FindUnique(pattern)` / `TryFindUnique`: the single match of a byte pattern in the game's code as it is
  in the exe file, so a function another mod has hooked is still found by its own bytes.
- `OriginalCode.Read(address, count)`: the bytes a hook replaced.
- `BytePattern.Parse`, `PeCode`: the parts underneath, with bounded x64 PE32+ parsing, relocation checks and a
  512 MiB code snapshot cap. `OriginalCode` checks the file headers against the mapped executable before returning
  live addresses; this detects different build metadata and does not authenticate the file contents. The optional
  header's ImageBase may differ (the file's preferred base or the loaded base), because Windows writes the actual base
  there when ASLR relocates the image; every other header byte must match (since 0.2.0-dev.32.11).
- `TryFindUnique` returns false with a reason for unavailable images and malformed patterns.
- `Keep.Block(key, size)` / `Keep.Span<T>`: native memory that survives a mod's reload. Allocation and publication
  are serialized; the first requested logical size owns the key, including zero. Span sizes use checked arithmetic.

Hook publication waits until a generation has finished starting and stored its original trampolines. Swaps wait for
leases and suspend other threads before replacing live instruction bytes. Loader-driven callbacks under a swap
see inactive leases, including callbacks that reenter their own detours. Failed generations retain any host tokens,
modules and trampolines their own threads may still use (their Kiln owner is revoked: see "Reaching Kiln from a
Greeneye mod"). The compatibility runtime stays mapped on plugin revoke.
Direct native detours and mod-owned threads cannot be generically fault-wrapped; lifecycle and hot callbacks are guarded.

## Reaching Kiln from a Greeneye mod

Since 0.2.0-dev.32.17 a Greeneye mod can use Kiln's services without linking anything of Kiln's. `kiln-greeneye.dll`
exports `kiln_greeneye_bridge` (`native/core/abi/kiln_greeneye.h`). The mod hands it its own `GreeneyeHost.token` and
gets back the Kiln API (`KilnApi`, the table Kiln's own plugins get, whose `service` finds every Kiln service) and a
Kiln owner of its own generation, named `greeneye:<mod id>`. So Kiln calls that belong to an owner (render textures,
world faces and the like) are the mod's, and they end with the generation that made them (below). GreeneyeHost itself
does not change: it stays Greeneye Loader's API 2, and under Greeneye's own loader there is no `kiln-greeneye.dll`, so
the lookup finds nothing and the mod keeps its own path.

```c
#include "kiln_greeneye.h"
#include "services/kiln_render.h"

// in GreeneyeModStart(host), or later on any thread
HMODULE kg = GetModuleHandleA(KILN_GREENEYE_DLL);
KilnGreeneyeBridgeFn bridge = kg ? (KilnGreeneyeBridgeFn)GetProcAddress(kg, KILN_GREENEYE_BRIDGE_EXPORT) : NULL;
KilnGreeneyeBridge kiln = {sizeof kiln};
const KilnRenderApi* render = NULL;
if (bridge && bridge(host->token, &kiln) == KILN_OK)
    render = (const KilnRenderApi*)kiln.api->service((KilnStr){KILN_RENDER_SERVICE, sizeof KILN_RENDER_SERVICE - 1}, 8);
// render->gpu_frames: the game's GPU frame clock (../render.md "GPU frame clock")
```

- `KILN_OK`: `version` (`KILN_GREENEYE_BRIDGE_VERSION`, 1), `api` and `owner` are filled and `size` says how many bytes
  were. Later versions append fields: the plugin fills the smaller of the caller's `size` and its own struct and never
  writes past the caller's `size`. Every kiln-greeneye answers a struct of at least `KILN_GREENEYE_BRIDGE_V1_SIZE` (24
  bytes, version 1). This preserves the version 1 binary layout, not the original process-lifetime owner contract
  (see the compatibility note below).
- `KILN_ERR_NOT_FOUND`: the token is not one kiln-greeneye handed a mod. `KILN_ERR_REVOKED`: the token's generation
  has stopped (the next generation took over, or its start failed; see below). `KILN_ERR_INVALID_ARGUMENT`: no token,
  no struct, or a `size` below 24 (nothing is written then). `KILN_ERR_UNAVAILABLE`: no owner could be made. On an
  error `api` and `owner` stay 0.
- What the API gives depends on where the mod runs: `kiln.render` (and its `gpu_frames`) is there only in the game
  client, so `service` gives NULL for it on a dedicated server, and an older Kiln without render v8 gives NULL for
  version 8. Check what `service` returns before using it.
- Any thread, from `GreeneyeModStart` on. `api` stays valid for the life of the process (the plugin is never
  unloaded). `owner` is valid while its generation runs: under hot reload each generation gets its own owner, with the
  same name, from its own token.

**Compatibility with the original 32.17 contract (bugs-1206).** The original bridge returned one process-lifetime
Gate sub-owner for all of a mod's generations. It now returns a separate owner per generation, even to a version 1
mod: the struct is still 24 bytes and version 1, but the owner lifetime has changed. A v1 mod that keeps its old owner
across reloads has that owner revoked too: owner-checking services return `KILN_ERR_REVOKED` (or their own refusal), and
calling the bridge with the old generation's token gets `KILN_ERR_REVOKED`, not a fresh owner. Reacquire with the new
generation's token on every start. The API table itself remains process-lifetime.

**What happens to a generation's Kiln owner when it stops.** A generation stops for good when the next one took over
after a hot reload (the swap happened: `hotload.status` says `active generation N`), or when its own start failed
(`GreeneyeModStart` returned false or crashed, a hook was refused: the mod does not run, as if switched off). Its owner
is then revoked, and Kiln releases the registrations covered by owner retirement: hooks and byte patches made through
`kiln.hooks` (its handlers leave their chains), tick and log subscriptions, posted tasks, the owner-scoped UI callbacks
and input below, render-frame demand, outlines, render textures and world faces, and `kiln.gate` holds. This is not yet
all service state: for example, chat/gameplay subscriptions and the marker store still need explicit cleanup, as do
`kiln.ui` pre-overlay subscriptions and module-scoped demand/capture. Theme, font and image allocations are not freed
by owner retirement either.
Owner-checking services refuse calls with that owner from then on (`KILN_ERR_REVOKED` or their own refusal), and
a bridge call with that generation's token gets `KILN_ERR_REVOKED`, so a thread the old generation left running cannot
make a new owner for it. `kiln.log` says `[greeneye] <name>: generation N stopped; its Kiln owner was revoked (what it
registered with Kiln is released)` when the generation had asked for one. If a reload's new generation fails to
start, the old one keeps running and keeps its owner; only the failed one's owner goes.
- When: after the swap or the failed start, at the loader's next own safe point, with none of its locks held (a revoke
  waits for the owner's Kiln callbacks that are already running, and one of those may be waiting for its mod's lease):
  on a client the top of the next UI frame or the next client-world step, on a dedicated server the reload watcher.
  Never inside a mod's own `host->poll`, which may run inside a Kiln callback of the generation being retired. A UI
  or world safe point nested inside a mod lease, start or swap also defers retirement until a lock-free safe point.
  Safe-point calls arriving after the host's `Stop` do not start retirement. At that safe point the bridge refuses the
  generation's token and its `kiln.hooks` hooks and patches go. The owner itself is revoked where `kiln_api.h` lets
  `owner_revoke` run: at the next server-world tick while a server world runs in the process (a dedicated server, a
  client hosting a world); on a client joined to a server, at the next client-world step on the game's main thread, as
  Kiln does for its own mods there (or at the first tick of a world the client starts to host, whichever comes first);
  in the main menu, where no world runs, at once at that UI frame, through `KilnApi.run_idle` (since 0.2.0-dev.32.24): no
  world starts until the revoke has returned. If another idle task is running, the revoke stays queued and retries each
  UI frame until the gate is free. A reload made in a world, joined or hosted, that the player leaves before it steps
  again (a paused game, say) is revoked at the first free main-menu UI frame. A failed first start is
  revoked at once (it happens before the game's entry point, before the first tick). Until the revoke runs, the
  generation's other registrations (UI callbacks, render demand, ...) are still in place. Two cases still wait for the
  next world: a Kiln core older than 0.2.0-dev.32.24 (no `run_idle`), and a game build without the `world.lifecycle`
  feature (Kiln does not see a world stop there, so after the first world it never counts the main menu as having none).
- Pointers kept across a reload: `api` and the service tables it finds (`kiln.render`, `kiln.ui`, ...) are Kiln's for
  the life of the process, so a generation that cached them, or a thread it left running, still gets answers to
  calls that take no owner (`kiln.render`'s `gpu_frames`, service lookups). Calls with the revoked owner are refused
  (`KILN_ERR_REVOKED`): `kiln.hooks` installs and patches, tick subscriptions, `kiln.ui` frame callbacks, keys, input
  and menu entries, `kiln.render` frame demand and outlines, render textures and world faces. A mod that asks the
  bridge again in its new generation, with that generation's token, gets the new owner and works as before.
- What it does not touch: the mod's hook sites (they stay written for every generation, and kiln.gate keeps recording
  them under the mod's Gate sub-owner `greeneye:<id>` for the life of the process), its DLL (no generation is ever
  unloaded, so a callback already running finishes safely), `host->keep` blocks, and threads the mod started itself
  (stop them in `GreeneyeHot.prepare`; their Kiln calls with the old owner are refused). The owner's name stays
  `greeneye:<mod id>`, so kiln.gate, logs and saved data see the same mod. After a reload, values it wrote once through
  kiln.gate stay (as for a Kiln mod's reload; also when the new generation never calls the bridge or kiln.gate: Kiln
  makes its owner when it takes over, and kiln.gate finds the mod's live owner by that name) and a hold the new
  generation does not take again ends. After a failed first start, ONCE values are put back only when the mod has no
  other live Gate owner. If its hook sites were recorded, the process-lifetime Gate sub-owner is still live, so those
  values can remain even though the failed generation's bridge owner was revoked.
- For mod authors: ask the bridge again in every generation (`GreeneyeModStart` is a good place) and register what you
  need with the owner you get there. Do not carry the owner (or handles made with it) over a reload in `host->keep`:
  it is revoked once the next generation is active.

The Worst Map Mod is the first user: its tiles are the game's own UI images, refilled in place, and kiln.render's GPU
frame clock replaces its guessed wait (`framesInFlight + 2`) with the frame the GPU has finished. Tests:
`native/plugins/greeneye/tests/bridge_test.cpp` (in `tests/run.sh`: the token table, every answer and refusal, nothing
written past the caller's struct, adds during lookups under ThreadSanitizer; each generation's own owner, its
retirement, the revoke order (kiln.hooks first, then the owner), and bridge calls racing a retirement never leaving a
live owner). `native/plugins/greeneye/tests/retire_test.cpp` (cross-build target `greeneye-retire-test`, run under
Wine) exercises the production Swap/Decline and safe-point code, real mod leases, nested start/swap deferral and late
safe points after Stop, with a fake revoker. These Windows paths are not run under TSan; end-to-end registration and
cleanup through a real core are not covered by these tests. Not yet called by a real Greeneye mod.

### Map layers through the bridge (kiln.map v4, kiln#184)

A Greeneye mod draws inside the game's world map with the same C calls as a native Kiln mod
([map.md "Map layers"](../services/map.md#map-layers-mapaddlayer-kiln184)). Nothing new is added to the bridge, which
stays version 1 at 24 bytes:

```c
const KilnMapApi* map = NULL;
if (bridge && bridge(host->token, &kiln) == KILN_OK)
    map = (const KilnMapApi*)kiln.api->service((KilnStr){KILN_MAP_SERVICE, sizeof KILN_MAP_SERVICE - 1}, 4);
if (map && map->header.size >= KILN_MAP_V4_SIZE) {
    KilnMapLayerDesc d = {sizeof d, KILN_MAP_LAYER_BELOW_FOG, {"Roads", 5}};
    map->layer_create(kiln.owner, &d, my_draw, my_release, my_state, &my_layer);  /* kiln.owner: this generation's */
}
```

- **Under Greeneye's own loader** there is no `kiln-greeneye.dll`: the lookup finds nothing and the mod keeps its own path.
- **The layer's owner** is the generation's own owner (`greeneye:<mod id>`), so its layers live as long as that
  generation.
- **On a hot reload or a failed start**, Kiln revokes the old generation's owner at its next tick, and kiln.map ends its
  layers there: no draw callback starts after the revoke, each layer's `release(user)` runs once (after a callback that
  was running then returned), its tiles are freed once the GPU is done, and calls with the old handles answer
  `KILN_ERR_NOT_FOUND`. Until that tick the old layers still draw. Do not keep the handles in `host->keep`.
- **The new generation** asks the bridge again with its own token and makes its layers again.
- The `KilnApi` and `kiln.map` table pointers stay valid for the life of the process.

Tests: `native/plugins/greeneye/tests/map_layers_bridge_test.cpp` (in `tests/run.sh`): a mod's layer made through the
bridge under its generation's owner, drawn and supplied; a reload's retirement and release, the old layer drawing until
the tick, then released once, no callback after the revoke, its handle NOT_FOUND and its token REVOKED; the next
generation's own layer drawn. It runs kiln.map's real layer table (`ui_map_layers_core.cpp`) with a fake core and a fake
native-image seam; the core's owner-retiring observer is simulated.

## Manual test (real client)

Greeneye mods are client mods. The Worst Map Mod (Nexus mod 220) is the first one to check, on native Windows:
1. With Kiln installed and no Greeneye `dbgcore.dll` next to `enshrouded.exe`, add the mod's zip in the launcher
   (Library > Add mods), switch it on in the active profile and press Play.
2. `<game>/greeneye/unlock-map-markers/` holds the mod (and `.kiln-library.json`); `kiln/profile.json` names that
   folder. `kiln.log` shows `[greeneye] kiln-greeneye 1.0.0 (GreeneyeHost API 2, as Greeneye Loader 1.2.2) on the client`
   and `The Worst Map Mod 1.3.x (profile): started (active generation 1 ...)`; `greeneye.json` says `running`.
3. `greeneye/unlock-map-markers/unlock_map_markers.log` has `Resolved ...` for its four patch sites and
   `All 4 map marker unlock patches + MapKeyPanel hooks are ACTIVE.`; `UnlockMapMarkers.status` says `state=active`.
   In a world, the map (M) shows the Map Key & Filters panel and every marker; the HUD minimap shows.
4. Change a setting in the mod's cog menu, quit, update the mod to its next version in the launcher, play: the setting
   is still there (`minimap_config.ini` kept).
5. Put Greeneye's `dbgcore.dll` next to the game and play: `greeneye.json` says `stepped aside`, the mod is
   `own-loader`, `greeneye/loader.log` shows Greeneye Loader starting it, and the map works the same.
6. Repeat 1 to 3 with Find (Shift+F in a base) and Quick Deposit (G G at a chest; K on a backpack item). Close Kiln's
   pages first. Quick Deposit's startup line in `kiln.log` reports `active=yes`, `UiCommandLoop=hooked` and
   `UiDispatch=hooked` when its two client hooks were published. `code=exe file` means earlier hooks could not hide
   either signature (`code=exe file (Kiln's view; ...)`: from Kiln's view of the file, the plugin's own read failed
   for the reason given); `code=live: <reason>` explains why neither view of the file was available. `missing` means the signature
   was not found; `not hooked` means it was found but Quick Deposit did not publish a hook there. An active startup
   with both hooks does not prove that the game's UI called them. Other live code changes are kept in the snapshot,
   so a signature for those bytes must match the live patch. Send this line and `quick-deposit.log` if the keys
   still fail.

Mod files needed for this (not downloadable by Kiln's tests): the Nexus downloads of The Worst Map Mod, Find, Quick
Deposit, Town Portals, Embervale Teleport and Hollow Halls Progression.
