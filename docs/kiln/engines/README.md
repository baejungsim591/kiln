# Other mod loaders on Kiln

Kiln loads mods written for other Enshrouded mod loaders through compatibility plugins in `kiln/plugins/`. Each
plugin reads the other loader's mod format and gives its mods the same API that loader gives them, either built on
Kiln or by hosting that loader's own code. You keep the mods as they are; you do not need the other loader's proxy DLL.
Players' guide: the frostdev.io wiki page "Mods for other frameworks" (`/kiln/wiki/other-mods`).

| Engine | Plugin | Mods it loads | Page |
|---|---|---|---|
| EML (Enshrouded Mod Loader) 0.2.0 | `kiln-eml.dll` (GPL-3, EML's own runner built from kfc-parser; component `eml`, default on) | `mods/<id>/` and `kiln/eml/mods/<id>/` with `mod.json` + `src/mod.lua` (or a zip), patched before the game starts; the single game-data writer unless ShroudForge owns startup | [../eml.md](../eml.md) |
| ShroudForge (bundled 1.8.2 from frostdev-ops/shroudforge, or the player's own copy) | `kiln-shroudforge.dll` (MIT) + `kiln/plugins/shroudforge/` (GPL-3 runtime; component `shroudforge`, default on) | ShroudForge's mods folder (`mods/<id>/` with `extended.mod.json`); with SF hosted it also writes the EML packages in that folder that its switch has on (Kiln's copies carry it) | [../shroudforge.md](../shroudforge.md), [../shroudforge-compat.md](../shroudforge-compat.md) |
| SET (Shrouded Engine Tweaks) 0.2.0 | `kiln-set.dll` | `shrouded_engine_tweaks/mods/<name>/init.lua` (a mod's `settings.json` is written next to it); also on dedicated servers | [../set.md](../set.md) |
| Greeneye Loader 1.2.2 (API 2) | `kiln-greeneye.dll` | `greeneye/<id>/` with `mod.json` and a DLL exporting `GreeneyeModStart` | [greeneye.md](greeneye.md) |
| Flame (Creative Mode's loader) | `kiln-flame.dll` | `mods/<id>/` with `flame.json` and a DLL exporting `FlameStartRuntime` | [flame.md](flame.md) |
| Shroudtopia 0.1.1 / 1.0 r1 | `kiln-shroudtopia.dll` | `mods/*.dll` and `mods/<name>/` exporting `CreateModInstance` | [shroudtopia.md](shroudtopia.md) |
| EMF 0.3.3 through 0.6.20 (EmfApi v48: 93 full, 30 partial, 21 not yet of 144 C slots; client checks remain) | `kiln-emf.dll` (component `emf`, default on) | `emf/mods/<id>/`, `emf/mods/<name>.dll`; Lua mods through EMF's `lua` mod. API coverage does not guarantee every mod pairing | [../emf.md](../emf.md), [../emf-parity.md](../emf-parity.md) |
| Enshwick 1.0.0-alpha.14 | `kiln-enshwick.dll`, hosting Enshwick's own loader: the game's `mods/enshwick/enshwick.dll` when present, else the copy Kiln ships in `kiln/plugins/enshwick/` (built from Enshwick's MIT source; `"loader": "auto"`), so Enshwick need not be installed | `mods/<author.name>/`: DLL mods, `main.luau`, `pack.toml` data packs | [enshwick.md](enshwick.md) |
| shroudlink 0.8.0 (SDK ABI 8), server | `kiln-shroudlink.dll` (shroudlink's own server core, built from source) | `shroudlink_mods/*.dll`; EML data mods go to kiln-eml | [shroudlink.md](shroudlink.md) |
| Enshrouded ModLoader 0.6.12 (AndyPimms', ABI 1; CarryOn, Belt Lantern), client build 26430625 only | `kiln-dllmod.dll` | packages (a DLL with its `<file>.dll.mod` manifest) of the profile's `dllmod` list, run from Kiln's copy in `Mods/EnshroudedModLoader/<id>/` at a local world's start | [dllmod.md](dllmod.md) |
| Ember (server SDK, no ABI published yet) | `kiln-ember.dll` (finds and reports; starts nothing yet) | `ember/mods/<mod>/` with one library | [ember.md](ember.md) |

Stand-alone `dinput8.dll` mods (and other loaders' `dinput8.dll`) are chained from `kiln/chain/` by Kiln's proxy, which
also reads `dinput8-chain.ini` `[Chain]` and `[EMF]` ([../engines.md](../engines.md)). Kiln's own DLL mods
(`native.json`) are not another engine.

**Enshrouded ModLoader** (AndyPimms' loader, [aebischer/Enshrouded-ModLoader](https://github.com/aebischer/Enshrouded-ModLoader),
SDK ABI 1; CarryOn and Belt Lantern use it): since 0.2.0-dev.29.19 Kiln runs its packages itself (kiln-dllmod, row above,
[dllmod.md](dllmod.md)), so its `dinput8.dll` is not needed. When that `dinput8.dll` is in the game anyway (Kiln's installer
moved it into `kiln/chain/`, or it was added to the Library as a DLL mod), kiln-dllmod steps aside and hooks nothing:
the loader refuses to start when another tool already patched one of the eight game functions it hooks. It then runs
the packages in `Mods/EnshroudedModLoader/`, Kiln's copies of the profile's packages included, from its MODS page in a
world's Edit menu. None of Kiln's other client hooks is among those eight on game build 26430625 (client exe
`5d9ef2f1`). A package's DLL is never imported as a plain DLL mod (loaded early, the loader would refuse every world
with it).

The launcher's Library imports every kind above, Enshwick, shroudlink and Ember included; Ember mods are listed but not
run until Ember publishes its loader ABI.

Running such a mod runs that mod's own code in the game process, as with any native mod. Install mods only from
sources you trust.

## Where mods are found

The same rule for every engine:

1. **The profile's list.** A Kiln Launcher profile can list mods of an engine under `mods.<engine>` in
   `kiln/profile.json`, each entry `{ "id", "path", "version", "enabled" }` as for the other kinds (`path` is the mod
   folder; for Shroudtopia also a DLL). They load first, in the profile's order. `"enabled": false` keeps a mod off.
2. **The engine's own folder** (`greeneye/`, `mods/`) is read too when the profile has no `mods.<engine>` list (the
   launcher does not manage that engine, so what you installed by hand keeps working), when the profile has
   `"dropins": true`, or when there is no profile at all.
3. Play-once **no-mods** and an invalid profile load nothing. In a no-mods start Kiln's own data writers still restore
   clean game data (kiln-eml and kiln-shroudforge, restore-only: no mod of any engine runs; [client.md](../client.md#boot-and-side)).
4. A mod listed in the profile wins over a folder with the same id.

## When the other loader is installed too

Each plugin checks whether the engine's own loader runs in the same process, and **steps aside** when it sees it before starting mods. The log says `<plugin> steps aside: ...`. When the other loader's
files are in the game folder but did not start (for example under Wine or Proton, where those proxy names are not
loaded), the plugin says so and loads the mods itself.

| Engine | How Kiln knows its loader runs | Why stepping aside keeps the setup working |
|---|---|---|
| EML | a module named `dbghelp.dll`/`dinput8.dll` (or `dbghelp_*.dll`/`dinput8_*.dll`) or under `kiln\chain\`, outside `\windows\`, whose file holds `EML_LOG_FILE_PATH` (ShroudForge's carries it too) and whose loaded image is that file (not Wine's builtin) | EML patched the game files in its `DllMain`; a second writer would drop its changes ([../eml.md](../eml.md#real-eml-present-kiln-eml-steps-aside)) |
| ShroudForge | its own `dbghelp.dll` started it (state `self-hosted`) | SF already runs its mods and its startup writer ([../shroudforge.md](../shroudforge.md)) |
| EMF | `emf_core.dll` is loaded, or EMF's loader is chained (`kiln/chain.ini`, `dinput8-chain.ini`) | EMF loads the EMF mods; one EMF per process ([../emf.md](../emf.md#when-emf-itself-is-installed)) |
| SET | a module with SET's markers is loaded: a non-system `powrprof.dll` with SET's name or folder name, or a renamed module with SET's name (another tool's `powrprof.dll` is not SET) | SET's own runtime drives its mods ([../set.md](../set.md)) |
| Greeneye | Greeneye Loader's own per-process claim (`Local\Greeneye-Loader-<pid>`) exists | Creating the named claim is atomic. A loader honoring that same claim stays idle when Kiln took it first; Kiln yields when the claim already exists. |
| Flame | a module in the game folder or `kiln/chain/` carries Flame's entry-point name without exporting it (Flame's proxy, chained by Kiln) | Flame's loader starts the mods in `<game>/mods` from its own thread; starting them again would run the mod twice. Switch its line off in `kiln/chain.ini` to let Kiln start them (and from profiles). |
| Shroudtopia | a `shroudtopia.dll` is loaded whose file text names `CreateModInstance`, Shroudtopia or Shroudweave (a `shroudtopia.dll` of some other mod, such as a voice mod's, does not count; nor does one that exports `CreateModInstance`), or a module from the game folder or `kiln/chain/` names Shroudtopia or Shroudweave (a build path in a debug directory is ignored) | Shroudtopia's loader thread already drives its mods. |
| Enshwick | its `powrprof.dll` stub (texts `enshwick-loader-stub`) is loaded, its claim `Local\enshwick-stub-<pid>` exists, or a module exporting `enshwick_start` is loaded | Kiln takes the same claim when it starts the loader, so a stub that starts later stays idle (the stub's own rule); when the stub is first, it runs Enshwick and Kiln starts nothing. |
| shroudlink | a loaded module exports both `CrashHandlerFactory` and `DirectInput8Create` (its core as `steam_api64.dll`, `crashhandler64.dll`, `dinput8.dll`, chained or not) or is named `shroudlink_core.dll`; backstop: its claim `chestsort_server_<pid>` | That core loads `shroudlink_mods/` itself; both copies honor the same claim, so only one hooks. |
| Ember | a DLL from the server folder or `kiln/chain/` carries `ember-loader` / `ember_loader` | Ember's loader runs its mods; kiln-ember starts none anyway until Ember publishes its ABI. |
| Enshrouded ModLoader | a loaded module (not Kiln's, not a mod) exporting `DirectInput8Create` whose file names the loader's world profile header or its log file, or an active line of `kiln/chain.ini` / `dinput8-chain.ini` naming such a file | The loader refuses to start when one of its functions was patched first, so kiln-dllmod hooks nothing; the loader runs the packages from `Mods/EnshroudedModLoader/` itself. |

Flame and Shroudtopia are checked again before mod dispatch, including after Shroudtopia's boot delay. Renamed
proxies in `kiln/chain/` are recognized. These engines have no cooperative process claim or shutdown contract:
a real loader arriving after a mod has entered can still start that mod again. Kiln stops further dispatch when it
observes such a loader, but cannot undo arbitrary hooks or threads already started. Disable one loader before
starting the process when both could arrive in that order.

### The profile's mods while the own loader runs

The engine's own loader reads only its own folder (`<game>/mods`, `emf/mods`, `greeneye` ...), never Kiln's Library.
So when a plugin steps aside, the profile's mods of that engine run only if they are in that folder. Since dev.22 the
launcher puts them there:

- **At activation** (and whenever the launcher refreshes the active profile before a start), when the engine's own
  loader is installed for this game (Greeneye: always, since dev.24, because its mods write their settings into their
  folder; [greeneye.md](greeneye.md#install-a-mod)), Kiln copies the profile's enabled mods of that engine into the folder the loader
  reads, as `<folder>/<library id>/` with Kiln's marker `.kiln-library.json` (`{format, kind, id, version, hash}`;
  the id is the Library id, which may differ from the id in the mod's own manifest). Current copies are kept. Kiln's
  copies of mods that were switched off or left the profile are removed. When the loader is no longer installed, Kiln
  removes its copies of that engine again. Ownership comes only from Kiln's receipt (`kiln/state/library-placements.json`),
  never from a marker in a folder, so folders the player put there are never touched: a player's folder with the same
  name, or with the same mod (the same manifest id: real EML stops the game on a duplicate id), is left alone and the
  player's copy runs. A copy that changed since Kiln placed it (a mod writing its settings into its folder) is left as
  it is.
- **"Installed"** is a static check of the game folder (`crates/kiln-manage/src/own_loaders.rs`): a loader file under a
  proxy name next to the game, an active `[chain]` line of `kiln/chain.ini`, an entry of `dinput8-chain.ini`, and for
  EML also a profile that makes Kiln host ShroudForge (ShroudForge then writes the EML packages of its mods folder
  itself, [../eml.md](../eml.md#6-shared-startup-data-writer-shroudforge-and-emf-content), but only those it has switched
  on: see "ShroudForge's switch" below). A file under a proxy name
  counts as "may run": on Windows the game imports those names, under Wine and Proton they load only with a DLL
  override (a Steam Deck player with ShroudForge's overrides set does run it), which the launcher cannot see.
- **ShroudForge's switch** (dev.24). ShroudForge, hosted or its own loader, runs a package of its mods folder only while
  the package's `extended.mod.json` says `enabled: true`, on the sides its `targets` name; a legacy EML package has
  no such file until ShroudForge writes one, so ShroudForge keeps it off. While ShroudForge may run the profile's EML
  mods (its own loader, or Kiln hosting it for the profile; also beside EML's own `dbghelp.dll`, which under Wine and
  Proton loads only with a DLL override: without one the adapter hosts ShroudForge and kiln-eml stands aside for it),
  Kiln's copies there (the game-folder ones in `<game>/mods/<folder>` too, when that is ShroudForge's folder) carry
  that switch from the profile; EML's own loader, when it runs instead, reads only `launcher` from the file: the file ShroudForge's own Modloader writes for a legacy
  EML package, or only the `enabled` value of a shipped one. The file is part of Kiln's copy; setting values changed
  in it later are the player's (carried to the next version; a copy holding them is kept, switched off, when the
  profile turns the mod off). A player's own folder is never written, and the launcher says when ShroudForge does not
  run a package and what helps (activation notes; for Kiln's copies `ownLoaders[].off`: switched off, the next
  activation switches it on; `otherSide`: its `targets` name the other side only, nothing to do; `unreadable`:
  ShroudForge refuses its files, no switch helps). Without ShroudForge nothing is written.
- **An EML mod copied into ShroudForge's folder by hand** (dev.28). ShroudForge keeps it switched off (a legacy EML
  package has no `extended.mod.json` until its switch is first turned on), and Kiln never writes into a folder it did
  not place. Every place that explains it uses the words promised to a player on Nexus (2026-11-14): "You put this
  mod into ShroudForge's folder yourself, and ShroudForge has it switched off. Switch it on in Kiln's in-game menu
  (Mods > ShroudForge), or remove the folder and add the mod with Add mods." The launcher's list of mods in the game
  folder (`found::scan`: Off, no "Add it" fix, since activation never places a copy beside the player's folder), the
  activation notes (`ownLoaders[].ownOff` and the per-mod note, which say "press Play" instead of "Add mods" because
  the mod is in the profile), kiln-eml's `off-in-shroudforge` reason and kiln.log line, and the in-game Mods page (on
  the folder's own row in Mods > ShroudForge: "Switch it on below"). On a dedicated server, which has no in-game menu,
  the second way out is the only one named. Text: `kiln_manage::shroudforge::hand_eml_off`; kiln-eml and `Kiln.Ui`
  keep their own copy of the words.
- **A mod the profile has off, in a folder the player put there himself** (0.2.0-dev.31.12). Kiln never writes into,
  switches, replaces or removes such a folder, so its loader may still run it. When Kiln hosts ShroudForge it has the
  runtime skip such a package for that start (kiln-shroudforge for the profile's ShroudForge entries, kiln-eml for its
  EML entries, through the fork's optional export `shroudforge_host_skip_packages`), and kiln.log says one line each:
  `<id> is off in the profile: your own folder <path> is skipped this start; Kiln leaves its files as they are`. Kiln's
  own runner skips such a drop-in itself (kiln-eml). Where nothing can skip it (an installed ShroudForge runtime,
  ShroudForge's or EML's own loader), the state file lists it as running (`own-loader`), never `disabled`, with why and
  how to turn it off ([engines.md](../engines.md), "A player's own ShroudForge folder"; [eml.md](../eml.md)). The
  other engines: see "Off in the profile, the player's own folder" below.
- **No double load.** When the loader does not start after all (Wine/Proton without the override), the plugin runs
  the profile's mods from the Library as usual (EML's: unless Kiln hosts ShroudForge for the profile, which then runs
  Kiln's copies in its folder). A folder in the engine's drop-in folder whose marker names this
  engine and a profile entry's id is that profile mod: the plugin skips it, so the mod runs once and is listed once.
  A marked folder that no profile entry names is an ordinary drop-in.
- **Saying it.** A plugin that steps aside lists the profile's mods of its engine in `kiln/state/<engine>.json`:
  `own-loader` (Kiln's copy is in the loader's folder, it runs there) or `not-loaded` (only in the Library, with a
  one-sentence reason), plus `disabled`; under ShroudForge also `off-in-shroudforge` (in its folder, switched off
  there) and `other-side` (its `targets` leave out this side). Every `not-loaded` and `off-in-shroudforge` mod is a
  warning in kiln.log. The launcher gets the same
  picture before the start: `profile_activate` / `profile_active` return `ownLoaders`, and `engine_status` returns
  `ownLoader` per engine, each with a `text` such as "EML's own loader (dbghelp.dll) is installed: it runs the EML
  mods in mods/; Kiln copied this profile's 3 EML mod(s) into mods/ for it".
- **Play-once** keeps the active profile's selection for an engine whose own loader is installed (as for ShroudForge
  and SET, and since dev.24 for Greeneye always): its folder is fixed, so a play-once profile with other mods of that
  engine is refused with the reason.
  Play-once **no-mods** cannot stop an own loader: it runs whatever is in its folder, Kiln's copies included.

Audit (dev.22):

| Engine | Own loader reads | How the plugin knows it runs | Profile mods while it runs, before dev.22 | Since dev.22 |
|---|---|---|---|---|
| EML | `<game>/mods/*` (working folder); ShroudForge's loader, which carries EML: ShroudForge's mods folder | module scan for `EML_LOG_FILE_PATH` (`gpl/kiln-eml/kiln-eml/src/plugin.rs` `eml_loader_loaded`); kiln-shroudforge's `stand_aside` | none ran; `standing aside` at info level, `eml.json` listed no mods | placed into `mods/<id>/` (or ShroudForge's folder, with ShroudForge's switch on since dev.24); `eml.json` lists them `own-loader`/`not-loaded` (under ShroudForge `off-in-shroudforge`/`other-side` too); marked copies skipped as drop-ins |
| ShroudForge | its mods folder (`paths.mods`, default `mods`) | state `self-hosted` (its bootstrap loaded) | already placed at activation | unchanged |
| SET | `shrouded_engine_tweaks/mods/<name>/` | a module with SET's markers (`powrprof.dll` or renamed) | already placed at activation | unchanged |
| EMF | `emf/mods/<id>/` (switch: `emf/config/<id>.ini`) | `emf_core.dll` loaded, or a module exporting `emf_loader_identity`/`emf_core_start` | none ran, none listed | placed into `emf/mods/<id>/`; `emf.json` lists them (`profileId`); the `own-loader` reason says when EMF's ini keeps the mod off |
| Greeneye | `greeneye/<id>/` | Greeneye Loader's claim `Local\Greeneye-Loader-<pid>` exists | none ran, none listed | placed into `greeneye/<id>/`; listed in `greeneye.json`. Since dev.24 placed with or without Greeneye's loader and run from there by kiln-greeneye too ([greeneye.md](greeneye.md#install-a-mod)); a copy the player put in `greeneye/` is listed `own-loader` |
| Flame | `<game>/mods/<id>/` with `flame.json` | a game-folder or `kiln/chain/` module carrying `FlameStartRuntime` without exporting it | none ran; listed `skipped` | placed into `mods/<id>/`; listed `own-loader`/`not-loaded`; `kiln.flame` `running(id)` also true for them |
| Shroudtopia | `<game>/mods/*.dll` and `mods/<name>/` | a `shroudtopia.dll` whose text names the loader, or a module naming Shroudtopia/Shroudweave | none ran, none listed | placed into `mods/<id>/` (the 1.0 folder layout); listed in `shroudtopia.json` |
| Enshwick | `<game>/mods/<folder>/` | its `powrprof.dll` stub loaded, its claim, or a module exporting `enshwick_start` | none copied (kiln-enshwick returned before its sync), none listed | kiln-enshwick copies new entries while standing aside too (stage + one rename; the stub's loader may see a new copy only from the next start); never refreshes or removes a copy the running loader may hold; listed in `enshwick.json` (`action`) |
| shroudlink | `shroudlink_mods/*.dll` (flat only) | a module exporting `CrashHandlerFactory` + `DirectInput8Create`, or `shroudlink_core.dll`, with shroudlink's strings; or its claim | only disabled entries listed | not delivered (the real core reads only flat DLLs): `not-loaded` with the reason, `own-loader` for an entry that is a DLL directly in `shroudlink_mods/` |
| Ember | `ember/mods/<mod>/` | a DLL from the server folder or `kiln/chain/` carrying `ember-loader` | `skipped` | not delivered (no Ember loader exists yet): `not-loaded`, or `own-loader` for an entry that already lives in `ember/mods` |

#### A mod the profile has off, while the engine's own loader runs (0.2.0-dev.31.12)

The engine's own loader reads its own folder and its own switch there, never the profile, and Kiln never writes into,
switches, replaces or removes a folder the player put there. So a mod the profile has off still runs when the player's
own copy of it is in that folder and that loader's own switch is on (or a Kiln copy of it is still there, as after a
profile change the launcher has not applied yet). Up to 0.2.0-dev.31.10 `kcompat::aside_report` answered `disabled`
("switched off in the profile") for every such entry without looking. Now the plugin that stands aside looks
(`native/plugins/compat/own_off.h`, through `kcompat::aside_off`): the state file lists the entry `own-loader`, with
the reason `runs (your own folder <path>; <loader>'s own switch is on) although it is off in the profile: ...` and how
to turn it off in that loader, and `kiln.log` has the same line as a warning. When that loader's own switch keeps the
copy off, the entry stays `disabled` and the reason says both. `disabled` alone means nothing of it runs. A false
"runs" is worse than a false "disabled", so Kiln says `own-loader` only when it is sure: when it cannot read that
loader's switch (an ini value it does not know, a file over its read cap, a `shroudtopia.json` that is not JSON), or
only the file name matches, the entry stays `disabled` and the reason says what is there and what Kiln cannot tell.
Values from the player's files are cleaned to valid UTF-8 before they go in a reason. None of these loaders offers a
host call that skips one mod for a start, so Kiln states the truth and does not skip.

| Own loader | Which copy is the entry's mod | Its own switch (what the reason names) | How to turn it off there |
|---|---|---|---|
| EMF (kiln-emf, `emf.json` `status`) | `emf/mods/<folder>/` whose mod.json `id` is the entry's, or `emf/mods/<id>.dll` | `emf/config/<id>.ini` `enabled=` (`0`/`false`/`no`/`off` and `1`/`true`/`yes`/`on`, any case; an off line anywhere wins; another value, or a file over 256 KiB: no claim); without a value mod.json `"enabled"` (default on); a `side: client` mod does nothing on a server | `enabled=0` in that ini |
| Greeneye Loader (kiln-greeneye, `greeneye.json` `status`) | `greeneye/<folder>/` whose mod.json `id` (else the folder name) is the entry's, read with Greeneye Loader's lenient reader | mod.json `"enabled"` (default on), `"side"` (default client), `"api"` up to 2, its DLL present | `"enabled": false` in that mod.json |
| Shroudtopia (kiln-shroudtopia, `shroudtopia.json` `status`) | a DLL in `mods/` or `mods/<name>/` with the same bytes as the entry's DLL (the same file name with other bytes is only named in the `disabled` reason as maybe another build) | `<game>/shroudtopia.json` `"active"` (its loader loads mods only while it is `true`: false, missing or not a boolean is off, as in kiln-shroudtopia's port; without the file it starts with its defaults, on; a file that is not JSON: no claim). The per-mod `"active"` only deactivates a mod after its DLL loaded, and its key is the name the DLL reports, which Kiln cannot read without loading it | none keeps the DLL from loading: move it out of `mods/` |
| Flame (kiln-flame, `flame.json` `status`) | `mods/<folder>/` with `flame.json` whose mod.json `id` (else the folder name) is the entry's | none: every such folder starts | move the folder out of `mods/`, or switch Flame's loader off in `kiln/chain.ini` |

Not changed: Enshrouded ModLoader (kiln-dllmod) switches each package per world in the world's Edit > MODS page,
which Kiln cannot read before a world opens, and a player's own package is a package of its own there (its id is its
path in `Mods/EnshroudedModLoader`), listed `own-loader` as a drop-in; shroudlink and Ember are unchanged (shroudlink
reads only flat DLLs, no Ember loader exists yet). Host test: `native/plugins/compat/tests/test-own-off.sh`.

Drop-ins with an active profile: every plugin reads its engine's folder when the profile has `"dropins": true` or a
`dropins` list naming the engine (the list form was ignored by kiln-greeneye, kiln-flame, kiln-shroudtopia,
kiln-enshwick, kiln-shroudlink and kiln-ember before dev.22; kiln-emf reads the core's bitmask, which has it).
kiln-shroudforge hosts ShroudForge with an active profile when the profile lists an enabled ShroudForge mod, and since
dev.22 also when ShroudForge drop-ins are on and its mods folder has a ShroudForge package. kiln-set reads only
`shrouded_engine_tweaks/mods`, where the launcher places the profile's SET mods. A profile made before dev.22 keeps
loading the folders it loaded: the launcher names those kinds in the `dropins` list it writes
([../profiles.md](../profiles.md#drop-in-folders)).

**Under Wine without a DLL override** the loader file is in the folder but Wine loads its own builtin DLL of that name
and reports the game folder's path for it. A check that reads the file at a loaded module's path would then see the
other loader's markers although it never ran. kiln-eml compares the loaded image's PE header with the file's and runs
the EML mods itself when they differ (lab, GE-Proton, no override):
```
[eml] Z:\...\dbghelp.dll: EML's loader is in the folder but this process loaded another dbghelp.dll (Wine's builtin, without a DLL override): kiln-eml runs the EML mods
```

**Path policy.** A mod DLL must be a regular file inside its authorized root: the mod folder, the engine folder for a
mod found there, or the parent of an explicitly listed flat DLL. From that root down (the root included, so a mod
folder or a profile's listed folder must not itself be a link), symlinks, junctions, `..`, alternate streams and
device names are refused, and the opened file's final path must still lie under the root. The root may sit anywhere,
such as a profile pointing at a library outside the game folder (Kiln's launcher library through `Z:\...`). Folders
above the root are the player's layout and are not judged: a Steam library behind a symlink, or Wine/Proton drive
links such as `Z:\` (itself a link to `/`), are fine. Under Wine, symlinks to directories are refused like on Windows,
but Wine follows a symlink to a *file* in every Win32 query, so the plugins cannot see that one case; the installer
that writes the mod folder must not create such links. Directory and file handles keep every path component and the
DLL contents stable from export validation through loading. A callable, file-backed export is required; forwarded and
data exports do not qualify.
The export precheck does not validate dependencies or make native mod code safe.

**Path encoding.** Paths cross the C ABI as UTF-8 (`KilnApi::path`, `kiln.profile`, `KilnNativeContext`), and a player's
game folder and Library often hold a Windows user name or Steam library folder in Cyrillic, CJK or accented Latin. A
narrow path (`char*`, a `std::string` handed to `fopen`, `std::ifstream`, `std::filesystem::path`, a `*A` Win32 call)
is read in the ANSI code page, which lacks those letters, and `std::filesystem::path::string()` throws for them. So a
plugin or service converts a UTF-8 path once (`to_wide`, `std::filesystem::path(std::u8string(...))`) and uses the
wide calls (`CreateFileW`, `GetFileAttributesW`, `FindFirstFileW`, `LoadLibraryExW`, `_wfopen`), `path::u8string()` for
log text, and never `path::string()`. A third-party API that takes only `char*` gets the bytes instead (read the
file yourself) or its UTF-8 entry point. `tools/lab/winpaths.py` builds a server lab under such a path with one mod of
every kind; `PROXYHOST_WINPATHS=1 native/spikes/proxyhost/run.py` runs the proxy under one.

Compatibility runtimes and entered mod DLLs stay mapped for the process lifetime. Revoking a plugin stops queued
work and cancellable watchers; it cannot terminate foreign threads or reclaim trampolines they may still call.
Fault guards cover synchronous loader-invoked initialization and lifecycle calls. Mod-owned threads and
arbitrary-signature detours execute directly and can still crash the process.

## When another engine hooks first

Several engines inline-hook game functions: Enshwick, EMF, ShroudForge, SET, a shroudlink core, and others that hook
through Kiln's API. A hook writes a `jmp` over the function's first bytes. Kiln shares the process with them in two
ways.

**Finding functions.** Kiln matches its signatures against the exe's code **as the file on disk has it**, not the
live code, and hooks the live address (details: [../sigport.md](../sigport.md#which-bytes-the-core-matches-the-exe-file-not-the-live-code)).
An engine that hooked first therefore hides nothing from Kiln. Before 2026-11-07, an Enshwick that started first
turned off `chat.send`, `chat.receive`, `gameplay.discard`, `gameplay.intercept`, `quests.client_input` and
`time.sync_probe`. These now resolve. kiln.log names every function whose live code differs from the file, and what
it jumps to:

```
[kiln] sigdb: symbol gameplay/InventoryTransfer matched on the file's code; its live bytes differ at rva 0x19e860 (jmp to enshwick.dll+0x11ea80): hooked or patched by someone else
```

`sigdb-report.json` lists the same symbols under `code.live_differs_symbols`, with a `"live"` entry on each. If the
file can't be used (unreadable, or a different build than the one loaded), Kiln scans the live code as before and
logs a warning.

**Hooking the same function.** Kiln's hooks use safetyhook, through one registry (`kiln.hooks` v2,
[../services/hooks.md](../services/hooks.md)) that places **one** detour per game address for every handler registered with it.
Since dev.21 Kiln's services, the core tick and the hosted engines' hook slots all register there.
safetyhook decodes at least 5 bytes at the target and moves them into its trampoline. A `jmp rel32` (E9, Enshwick's
5-byte hook) or a `jmp [rip+0]` (FF 25, a 14-byte absolute hook) there is IP-relative, so it is copied with its
displacement rewritten. The trampoline still reaches the other engine's hook. A call then runs:

1. the hook armed last (Kiln's, when the other engine started first);
2. its call to the original, which enters the other engine's hook;
3. the real function, once.

Hooks of Greeneye mods at a function's start are links in this chain too (kiln-greeneye: [greeneye.md](greeneye.md#kilns-hook-chain)),
so a Kiln hook on the same function reads the game's `caller()`. Kiln notices when it hooks a function that already starts with someone else's jump (the live bytes differ from the exe
file's) and says so, in kiln.log and in `state/hooks.json`:

```
[kiln] hooks: chat/ChatLogAdd (kiln-chat) chained over enshwick.dll+0x11ea80
```

The line names Kiln's hooks on that function with their owners (`<label> (<owner>)`).

Mid hooks behave the same way. When another engine hooks **over** Kiln's detour, its jump now starts the call and Kiln's
detour is reached through it. After boot and at the first world (never per frame) Kiln checks every target and logs
`hooks: <module> hooked over Kiln's <label> (<owner>)`; `hooks.json` records it as `foreignOver`. Kiln never removes the other
module's jump and never unhooks its own detours (an empty chain calls the real function), so the order in which engines
start does not make Kiln undo another engine's hook. Enshwick's decoder relocates Kiln's `jmp` when Kiln hooks first.
`native/spikes/hookchain/run.sh` and `native/core/tests/test-hooks-v2.sh` (Wine, no game) check these cases with a
stand-in hooker.

The one path that can still undo someone's hook is a safetyhook unhook outside the registry: it writes its saved bytes
back without checking them. If Kiln hooked first and another engine hooked over Kiln's `jmp`, such an unhook removes
the other engine's hook too, and the other engine's trampoline then leads into freed memory. Registry links are never
unhooked, only revoked from the chain. Since dev.21 no Kiln hook on the game exe is placed outside the registry. Only
hooks on system DLL exports (`LoadLibraryExW`, Vulkan, XInput on the client) and EMF/Shroudtopia mod hooks on targets
outside the game exe still use plain safetyhook; those stay installed for the life of the process.

One limit: safetyhook needs its trampoline within ±2 GB of both the target and the other engine's relay (a 5-byte
`jmp` already keeps the relay within ±2 GB of the target). If no such memory is free, safetyhook falls back to a
14-byte absolute hook, which refuses to move an IP-relative instruction. The hook then fails, and kiln.log says
`hooks: safetyhook could not detour rva <rva> (error <n>)` (or a service names the hook it could not arm). The other engine's
hook keeps working.

When a closed-source DLL is the other engine, the overlap report and `[late]` (see [Closed-source DLL
mods](#closed-source-dll-mods)) tell you which one hooked first and let you swap the order.

ShroudForge's native runtime (its six engine hooks, named by a legacy game profile) is hosted the same way: Kiln finds the
places in the exe file's bytes and places them as mid links, so a DLL that hooked one first (XHL, a closed mod) no longer
switches the runtime off ([../shroudforge-compat.md](../shroudforge-compat.md#engine-hooks-through-kilnhooks)).

What can still clash is **code patches**: two engines changing the same bytes in place, not a hook. Enshwick compares
the bytes before it patches and skips a patch when Kiln got there first ([enshwick.md](enshwick.md#hooks-next-to-kiln)).

## Closed-source DLL mods

Mods that ship only as a DLL (XHL-Core, Auto Loot Plus, trainers, overlays) are not an engine Kiln can host. Kiln loads
them from `kiln/chain.ini` and `dinput8-chain.ini` and lives next to them. Three things help when they hook the same
game functions as Kiln or a hosted engine.

**Load it late.** Put the DLL's path in `kiln/chain.ini` `[late]` (or switch it in the launcher). Kiln's proxy leaves it
alone; kiln-core loads it after the services, plugins, native boot mods and the managed host. A start that runs without mods (No, or policy `verified-only`) loads none of them. Kiln then
hooks first and the DLL hooks over it, which Kiln handles. A DLL that fails to load, or whose `DllMain` faults, is a
warning in kiln.log (`late: <path> failed to load (error 1114: its DllMain failed)`) and an entry in
`state/native.json` `chain.late`; the game goes on. Some DLLs cannot be moved (EMF's own loader, a DLL EMF's loader already
started): see the limits in
[../engines.md](../engines.md#loading-a-chained-dll-late-late).

**Overlaps.** Kiln knows every hook it places (the [hook map](../services/hooks.md)). An *overlap* is a function where a
foreign module's hook and a Kiln-hosted link (Kiln, ShroudForge, an EMF mod) meet:

| Kind | What happened | Usual fix |
|---|---|---|
| `foreign-before` | another module hooked the function before Kiln did; Kiln chained over it | load that DLL late (`fix: late`); if another loader starts it, add a rule or switch one side off (`fix: rule`) |
| `foreign-over` | another module hooked over Kiln's detour; Kiln's stays armed behind it | none unless a feature misbehaves |
| `refused` | a hosted engine could not hook (ShroudForge's engine hooks need the game's original bytes) | load the DLL that patched the code late |

`state/hooks.json` lists them under `overlaps` and kiln.log warns once for each, naming both sides and the fix:

```
[W] [kiln] compat: overlap: xhl-core.dll+0x11ea80 hooked the function before Kiln did; Kiln's chat/ChatLogAdd (kiln-chat), emf/ChatLogAdd (kiln-emf) chained over it. Load xhl-core.dll late (kiln/chain.ini [late], or the launcher's "Load after Kiln and ShroudForge"): Kiln then hooks first and xhl-core.dll hooks over it.
```

The launcher shows the last session's overlaps on the profile's native page with a one-click "load late". ShroudForge's
refusal is read from `state/shroudforge.json` (`game_thread=unavailable(<hook>:<reason>)`); Kiln writes it into
`hooks.json` a few seconds after boot, once ShroudForge has reported.

**Compat rules.** `compat-rules.json` tells Kiln about known clashes. Two files are read, Kiln's own (`kiln/compat-rules.json`,
shipped in the runtime's core component since dev.29 and replaced by every update; may be missing on an older install) and yours (`<configDir>/compat-rules.json`, in the launcher `profiles/<profile>/config/`). A rule of
yours with the same `id` replaces Kiln's. Plain JSON, no comments.

```json
{ "format": 1, "rules": [
  { "id": "xhl-and-shroudforge",
    "when": [ { "module": "xhl-*.dll" }, { "engine": "shroudforge" } ],
    "action": "late", "subject": { "module": "xhl-*.dll" },
    "message": "XHL hooks the same functions as ShroudForge. It loads after Kiln so both work." } ] }
```

- `when`: every matcher must be present. `{"module": "xhl-*.dll"}` (a DLL file name; `*` and `?`, case ignored),
  `{"engine": "shroudforge"}`, `{"mod": "emf:coolmod"}` (`kiln:` and `native:` both name Kiln's native mods),
  `{"symbol": "chat/ChatLogAdd"}` (an overlap on that function). No `when`: always. At most 8 matchers; a module
  pattern with wildcards has at most 64 characters and 4 `*`.
- `action`: `warn` (log the message), `late` (the `subject` module loads late), `disable` (the `subject` module, mod or
  engine does not load), `before` (dev.29: the `subject` loads before the `target`, below), `defer` (since
  0.2.0-dev.29.4: the `subject` native mod waits for the Shroudtopia host's first pass, below), `original-code`
  (since 0.2.0-dev.29.6: the `subject` Shroudtopia mod compares against the game's original code, below) and `known`
  (since 0.2.0-dev.30.3: the `subject` module's hook overlaps are known and harmless; kiln-core logs them as info, not a
  warning, marks them `known` in `hooks.json` `overlaps`, and changes nothing; the subject is a `module`). Kiln ships
  one for Live Map: `{"engine": "livemap"}` holds only when the IPHLPAPI.DLL loaded from the game folder holds the text
  `livemap.ini` in its image, since the name alone is a Windows DLL's. Every action
  but `warn` needs a `subject`; `before` and `defer` also need a `target`, and only they take one; only `defer` takes
  `max_wait_ms` (required for it).
- Who applies what: the launcher writes `chain.ini` and the profile, so it applies `late` and `disable` of chain entries
  (a line `; kiln rule <id>` marks what a rule wrote). kiln-core logs `warn` rules, switches off a **mod the profile lists**
  (`disable` on `{"mod": "emf:coolmod"}`, before the plugins read the profile; the rule's message is the reason in the
  logs), and reports the rest as not applied. A `late` rule cannot move EMF's loader, or a DLL another loader already
  started, so it is not applied for those either: `compat: rule <id> asks xhl-core.dll to load late; apply it in the
  launcher`. `hooks.json` `rules` lists every rule that fired with `applied` and a `note`.
- A late rule that was applied last session stays in force while its subject loads late, so a rule on a `symbol` does not
  undo itself when moving the DLL removes the overlap.
- A rule that does not validate (bad id, no `subject` for `late`/`disable`, an unknown key) is dropped with a warning in
  kiln.log; the other rules stay. To switch a shipped rule off, give your own rule its `id` and a `when` that never holds.

**Wait for Shroudtopia (`defer`, since 0.2.0-dev.29.4).** Some native mods must start only after a Shroudtopia mod has
placed its hooks. A `defer` rule keeps its `subject` (a native mod id such as `{"mod": "native:my-mod"}`, a DLL file
name the mod declares, or an exact path of a companion file in its package, with forward slashes) back until the
Shroudtopia host's first pass, while its `target` (a `{"mod": "shroudtopia:<id>"}` that is on in the profile) runs, and
for at most `max_wait_ms` (1 to 30000 ms after the host starts its worker, Shroudtopia's `bootDelay` included). kiln-core
applies it: the native mod's note and kiln.log say `waits for Shroudtopia's first pass (<id> is on)`, and a native mod
that loads after it in its declared order waits with it. A native mod with an `init` is never deferred (its `init` stays
on its documented phase thread; kiln.log says so and the normal phases are used), nor is one when the Shroudtopia host
is not there or Shroudtopia's own loader runs. Kiln ships no `defer` rule (since 0.2.0-dev.29.5); the action is there
for your own file.

```json
{ "id": "my-mod-after-shroudtopia", "action": "defer",
  "subject": { "mod": "native:my-mod" }, "target": { "mod": "shroudtopia:some-mod" }, "max_wait_ms": 5000,
  "message": "My Mod hooks the game after Some Mod has placed its hooks." }
```

**The game's original code for a Shroudtopia mod (`original-code`, since 0.2.0-dev.29.6).** Some Shroudtopia mods check
the game's code with `memcmp` before they patch it, and refuse when another mod's entry hook changed those bytes. An
`original-code` rule names exactly one such mod as its `subject` (`{"mod": "shroudtopia:<id>"}`, no `target`): Kiln
points that mod's imported `memcmp` at a version that compares against the game exe's original bytes where the live
bytes differ only by another mod's entry hook. It changes nothing in the chain. Kiln ships one:

```json
{ "id": "shroudtopia-item-skill-text-original-code", "action": "original-code",
  "subject": { "mod": "shroudtopia:item-skill-text" },
  "message": "Item Skill Descriptions can check the game's original code while Auto Doors keeps its hooks." }
```

**One DLL before another (`before`, dev.29).** Some DLL mods must hook the game before another one does, not only before
or after Kiln. Kiln ships one such rule in `kiln/compat-rules.json`:

```json
{ "id": "auto-loot-plus-before-ultimate-asi-loader",
  "when": [ { "mod": "native:auto-loot-plus" }, { "engine": "ultimate-asi-loader" } ],
  "action": "before", "subject": { "mod": "native:auto-loot-plus" }, "target": { "engine": "ultimate-asi-loader" },
  "message": "Ultimate ASI Loader loads after Kiln so that Auto Loot Plus can hook the game first; Auto Loot Plus's F8 menu needs that." }
```

Auto Loot Plus redirects the game's `GetProcAddress` import in its `DllMain` (for its F8 menu), but only while that slot
still holds kernel32's own function. Ultimate ASI Loader redirects the same import when it loads and puts it back only
when the game first calls it, after Kiln's entry gate. So whichever loads second finds the slot taken, and Auto Loot Plus
must load first. Kiln's proxy always loads `[chain]` (where the installer put Ultimate ASI Loader) before `[profile]`
(where Auto Loot Plus is, a Library native), and its late phase keeps that order, so the switches alone order them right
only as "Ultimate ASI Loader late, Auto Loot Plus not". The rule writes exactly that:

- The launcher loads every chain entry the `target` names late (a `; kiln rule <id>` line in `[late]`) and keeps every
  entry the `subject` names early, whatever their "Load after Kiln and ShroudForge" switches say: the profile's late
  switch for a `[profile]` entry is not written while the rule applies, and the player's own `[late]` line for a
  `[chain]` entry becomes `; kiln rule <id> off: <line>` (back at the next activation without the rule). It pins both
  even when the order is already right, so a switch flipped later cannot undo it. The player's own `[late]` line for the
  target stays the player's.
- Matching: `module` by file name, `engine` by what the launcher reads in a chain DLL (Ultimate ASI Loader by its
  `IsUltimateASILoader` export, whatever it is called: `xinput9_1_0.dll`, `dinput8.dll`, `version.dll` or another name), `mod`
  by the Library id of a native mod of the profile. Auto Loot Plus's id `auto-loot-plus` comes from its package's
  `mods/auto-loot-plus` folder, under any proxy name of its DLL. Imported without that folder (only its `dinput8.dll`), or
  with its DLL renamed to a name that is no proxy name, it gets another id and the shipped rule does not fire: the switches
  decide as before. Write your own rule with that id (`{"mod": "native:<id>"}`) in that case. Installed as the game's
  `dinput8.dll` before Kiln, the installer chains it as `kiln\chain\chain-loader-dinput8.dll` (a `[chain]` entry without
  a Library id): a rule of yours with `{"module": "chain-loader-dinput8.dll"}` as the subject orders that one.
- On the profile page both switches show the rule ("Loads late: rule <id>", "Loads first: rule <id>"), the rule's
  message stands under both entries, and neither switch can be moved against the rule. The activation's notes and the
  launcher's log (`profile: note: <message>`) say the same sentence; without a `message` Kiln writes one from the file
  names.
- An order that cannot be made moves nothing and is a warning on the profile page and in the activation's notes: the
  target is EMF's own loader or shroudlink's client addon (neither ever loads late), it starts outside Kiln's chain (next to
  the game under a proxy name Windows loads, or from another loader), the subject and the target name the same DLL, two
  `before` rules ask opposite orders, or a `late` rule loads the subject late (the `late` rule stays). A side a `disable`
  rule switches off leaves nothing to order (a note, no warning).
- kiln-core reads the rule and reports it in `hooks.json` `rules` (with its `target`): `applied: true` when every subject
  entry loaded before every target entry (a late entry after all early ones, list order within a phase), otherwise
  `applied: false` and a kiln.log warning naming both (`activate the profile again`). The core knows Ultimate ASI Loader's
  chain entry by the same export, and a `[profile]` entry's native mod by its Library folder.
- Older readers: a Kiln launcher or core from before dev.29 drops a `before` rule as one that does not validate (the
  launcher shows "A rule file did not read: ... unknown variant `before`"; the core logs `rule #1: unknown key "target";
  dropped`) and keeps the file's other rules. Nothing moves there.

**Two auto loot mods (`warn`, 0.2.0-dev.32.3).** Kiln Auto Loot (`kiln:kiln-auto-loot`) and another auto loot mod both
pick up the same things. Five shipped rules warn when both are on in the profile: Auto Loot Plus (Full or Lite) as a
native mod (`auto-loot-plus-beside-kiln-auto-loot`, `native:auto-loot-plus`) or Full's EML part
(`auto-loot-plus-eml-beside-kiln-auto-loot`, `eml:auto-loot-plus`): "... both smash and loot the same things"; and XHL
Auto Loot, which picks up drops on the ground, as XHL's Kiln build (`xhl-auto-loot-beside-kiln-auto-loot`,
`kiln:xhl-auto-loot`), his own package as the Library imports it, an EML mod (`xhl-auto-loot-eml-beside-kiln-auto-loot`,
`eml:xhl-auto-loot`), or an XHL-Core plugin (`xhl-auto-loot-xhl-beside-kiln-auto-loot`, `xhl:xhl-auto-loot`): "... both
pick up the same things". Each message ends "Turn one of them off." and shows in the activation's notes and on the
profile's Native page, and kiln-core logs it (`compat: rule <id>: ...`) for the `kiln:`, `native:` and `eml:` ones (the
core names Kiln, native and plugin entries `kiln:<id>`, EML ones `eml:<id>`; `native/core/tests/test-native-defer.py`
checks these on the core's evaluator); the core has no `xhl` facts, so the XHL-Core plugin's rule is the launcher's only.
A copy installed by hand in the game's `mods/` is no profile entry: the support
report's `auto-loot-double` finding catches that one ([../launcher/support-report.md](../launcher/support-report.md)).

Limits: the core knows an engine from the profile's lists, ShroudForge's state, a few DLL names (`shroudforge-runtime.dll`,
`emf_core.dll`, `enshwick.dll`) and, since dev.29, Ultimate ASI Loader's chain entry by its `IsUltimateASILoader` export; a mod folder placed by hand (not in a profile list) cannot be switched off by a rule in
the core, and the report says so. A `disable` on a native mod whose DLLs load in phase dllmain does not stop the proxy
from loading them (it ran before the core): the rule is reported as not applied (`its DLL was loaded by the proxy before
kiln-core started`) and the mod shows as loaded. Activate the profile again so the launcher's chain.ini keeps them out.
A DLL that `[late]` defers is held back by the rule. A file with more than 512 rules keeps the first 512 and logs one line
for the rest. Schema: `schema/compat-rules.schema.json`.

## Mods that find game code by its bytes

Some native mods look game functions up by their first bytes, once, at startup, and turn a feature off when the bytes
are not there. A jump Kiln has already placed at that spot hides them, whatever Kiln does after it. Kiln therefore keeps
its hooks off those bytes where it can, and says so where it cannot.

**Building Tools (0.35.2; 0.34.0 until 0.2.0-dev.32.12).** It loads as a `dinput8.dll` proxy, a Library native mod or ShroudForge's
`mods/building-tools/BuildingTools.dll`, waits 4 s on a thread of its own, scans the live code once, and then
redirects the game's calls to what it found (it leaves the functions themselves alone). For some calls it also compares
the first bytes of the function they call before it redirects them. What Kiln has on those bytes:

| Building Tools looks for | Its feature | Kiln there |
|---|---|---|
| `CursorFlags`: the build cursor's flags function (`rules/CursorFlags`, client `+0x29BFB0`, server `+0x9FB20`), its first 42 bytes | overlap objects | since 0.2.0-dev.31.13 nothing: kiln-rules' cursor waivers hook entry + `0xfa` (`rules/CursorFlagsStored`, right after the game stores the flags), below this signature and below Building Tools' `MissingCall` one (which ends at + `0xfa`). Before, kiln-rules hooked the entry when it loaded, so the signature missed and overlap objects stayed off. Building Tools' redirected calls run the whole function, Kiln's waivers inside it included, in either load order. |
| `ScreenDispatch`: the HUD screen switch inside the play-state UI (client `+0xC60A1B`) | its menu (Home), tools wheel and exact placement window | nothing. Creative Mode 3.2.0 rewrites + 7 there for its own menu screen; after that Building Tools' fallback search finds nothing either. kiln.log warns when both run (compat rules `creative-mode-building-tools-hud-dispatch` and `creative-mode-building-tools-native-hud-dispatch`, `state/hooks.json` `rules`). Kiln's own `/creative` and its Creative screen do not touch that code. |
| `Stocks`: the material picker's builder (client `+0x40E5D0`), its first 35 bytes, then bytes at + `0x194`, + `0x78f`, + `0x867` and the calls at + `0x705` .. + `0xa76` (it redirects the last, the finalizer) | creative building's full material list, partial area actions | since 0.2.0-dev.31.13 nothing there: kiln-tools (the material filter of Kiln mods' building tools, the ammo picker) and kiln-items (the build menu's counts of building links) wrap the function from inside, with two mid hooks each: after the prologue (+ `0x23`, `tools/MaterialSelectorBody` = `build/client.MaterialRowsBody`) and at the epilogue (+ `0xa8a`, after the finalizer, on every path: `tools/MaterialSelectorDone` = `build/client.MaterialRowsDone`), paired by the function's rsp (`kiln_mid_frames.hpp`); since GitHub #148 kiln-items also hooks the stock loop's step (+ `0x87b`, `build/client.StockRowsRet`, right after the call at + `0x876` that Building Tools follows). Before, both hooked the entry (kiln-tools when it loaded on the client), and Building Tools logged `full material list no` and `partial area actions: not available`. |
| `UiBeginText`: the UI text line (`ui/NativeTextLine`, client `+0xB1DA10`), its first 28 bytes | its menu (required) | since 0.2.0-dev.31.13 nothing there: kiln-core's item-detail capture is a mid hook at + `0x1c` (`ui/NativeTextLineBody`, the text in rbx). Before, a detour on the entry went in when a mod first read an item's detail lines, which hid the function when that happened in Building Tools' first 4 s. |
| `PropPlaceCall`: the place-prop program's call of PlaceProp (`gameplay/PlaceProp`, client `+0x493770` on 27063612), and that function's first 12 bytes | object placement (objects along a line, a curve or a circle) and, through it, exact rotation and nudge of objects | since 0.2.0-dev.32.12 nothing there: kiln-gameplay's build hooks (zones that deny building, protected objects, `BuildEvent`) wrap PlaceProp from inside: a mid hook right after the prologue (+ `0x14`, `gameplay/PlacePropBody`; + `0x1b` on 26430625 / 26430253), where a denial resumes at the function's own `xor al, al` exit (`gameplay/PlacePropFalse`), and two at the places where al holds the result (`gameplay/PlacePropDone`, `gameplay/PlacePropDoneFalse`), paired by the function's rsp (`kiln_mid_frames.hpp`). Building Tools' redirected calls (one per object of a line) run the whole function, Kiln's checks included. Before, a detour on the entry went in once a mod asked for the build hooks, and Building Tools logged `object placement: not available` and `exact rotation and nudge of objects: not available`. |
| `UiDrawHints`: the chest window's footer (`ui/ChestFooter`, client `+0xC3A440`), its first 29 bytes | its menu, tools wheel and exact placement window | **hooked at its entry when a mod first adds a chest button** (Ui native chest entries). Only a hook that goes in before Building Tools' scan, in its first 4 s, turns those off; after it both work. Not moved: the hook counts the footer's nesting around the whole call and the function's code is split into chunks, so two mid hooks inside it are not a small change. |

The rest of what Kiln has on Building Tools' signatures is in `sigdb/foreign/building-tools.json`: functions Kiln only
calls, and entry hooks Building Tools accepts and chains to (ApplyMaterials, PlaceBlueprint, DismantleBlock, IterBegin).

**Another mod on Building Tools' bytes.** Transmog Station (1.1.3, a ShroudForge mod, `transmog_station.dll`) puts a
5-byte jump on the entry of the game's UI text line (`UiBeginText`, client `+0xB23C60` on 27063612) and a 10-byte patch
right after the call Building Tools' `PieceCheckCall` follows (`+0x2DC500`). Building Tools needs both exactly, so its
menu (Home), tools wheel and exact placement window stay off next to it, and so does its building pieces as blocks. Kiln
is not involved. kiln.log warns when both run (compat rules `transmog-station-building-tools-ui-text` and
`transmog-station-building-tools-native-ui-text`); nothing is switched off.

**Payments Building Tools makes for the game.** It redirects the building programs' calls of ApplyMaterials (the E8s at
the blueprint, place-prop, undo and dismantle payments, `PayPlace` .. `PayUndo` in its source) to its own code, which then
calls ApplyMaterials itself: to merge an area action's cost entries, cut an area down to what the inventory can pay, refund
what a Replace removed, skip the charge in its creative building. Kiln's hook on ApplyMaterials then sees Building Tools'
DLL as the caller, so until 0.2.0-dev.31.13 Kiln's building cost rules (`BuildCost`, `BuildRefund`) and the blueprint
program's payment from building links did not apply to placements while it ran. Since then, when the caller is another
module's code, Kiln walks the stack behind it by the unwind data of each frame (`native/core/abi/kiln_call_site.hpp`):
the first frame in the game's code must be a call of ApplyMaterials as the exe file has it (the call that module
redirected), and that call decides, as the game's own would (a building program for the cost rules, the blueprint program
for the links). Every payment Building Tools makes there is the game's charge it asked for, paid once: a placement pays
from the links only through the blueprint program's call, all or nothing, else through the game's payment. A payment that
cannot be traced is treated as before and kiln.log says so once per module (`costs: a materials payment from ... could not
be traced`, `build: a materials take from ... could not be traced`); a traced one is named once too (`... makes the
building programs' payments`). Its redirects of the blueprint program's payment call and of the build cursor's stock
count (its magic chests of all bases) change only those calls' rel32, which kiln-items follows instead of standing its
building links down (`build: ... is redirected to BuildingTools.dll's code`).

**The registry.** `sigdb/foreign/<mod>.json` lists such scans for one mod: the signature, how it is looked up (`exact`,
or `jump-tolerant` with the `head` bytes it accepts another mod's jump in), the feature, and every Kiln symbol on those
bytes with what Kiln does there (`OPEN ...` for a known conflict). `tools/sigport/tests/test_foreign_scans.py`
(`SIGPORT_SERVER`, `SIGPORT_CLIENT`: the pinned executables, read as files) checks that each signature still finds its one
match, that the bytes the mod checks after it (`checks`), the calls it follows (`calls`) and the first bytes of a function
it compares through a call (`target`) hold, that no Kiln symbol lies
on any of them without an entry, and that each site where Kiln hooks such a function instead (`kiln_sites`) resolves inside
it and clear of them, so a new Kiln hook there fails the test instead of a player's game. The next mod with this problem is one file (or one scan) there; a clash between two other mods that Kiln
can only report is one `warn` rule in `compat-rules.json` (it warns before the first start), and since 0.2.0-dev.32.12 the
launcher finds such clashes by itself after a start ([below](#when-two-other-mods-change-the-same-game-code)). The
runtime ships the registry as `<game>/kiln/sigdb/foreign/*.json` (core component) for that.

**For mod authors.** Kiln does not move or undo its hooks for a mod that scans later. If yours finds functions by their
bytes: accept a jump at the start and follow it (`E9 rel32`, `FF 25`, `mov rax/r11, imm64; jmp`), as Building Tools
does for most of its hooks; or scan the exe file's bytes rather than the live code; or, as a Kiln mod, use
`Symbols.Find` / `OriginalCode` (they read the file, so another engine's jump does not hide a match, [../hooks.md](../hooks.md)).
`state/hooks.json` `codePatches` lists every patched range in the game's code at runtime, with who made it.

## When two other mods change the same game code

Since 0.2.0-dev.32.12 the launcher's Mods page warns about any two mods that are not Kiln mods (ShroudForge, EML,
Greeneye, Library natives, any other DLL in the game) whose patches met at the last game start. ShroudForge, EML,
Greeneye and plain DLL loaders do not see each other's patches, so two mods on the same code can interfere
silently (Building Tools' menu stayed off next to Transmogrification Station, #general 2026-12-02). Kiln mods and Kiln's own
services are left out: they go through Kiln's registries and chained hooks. Mechanism, not policy: the warning names
both mods (as the Mods list shows them) and the place, and its fix is "switch one of them off", with a "Switch <mod> off"
button for each side the profile has on (the list's own switch). It never blocks a start and changes nothing by itself;
**Hide** folds it until another pair shows up. Backend `kiln_manage::foreign_overlap` (command `foreign_clashes`), banner
`components/ForeignClashNotice.tsx`, words `shell/foreignClash.ts`.

**What it reads.** `state/hooks.json` `codePatches` of the last start ([../services/hooks.md](../services/hooks.md)): each
place where the live code differed from the exe file's, and the module its jump or redirected call goes into (kiln-core
follows a relay stub to the module it serves: `jmp to a relay at ... for transmog_station.dll+...`). A row whose jump goes
into no module (Kiln's own detours) or into Kiln's own folder is left out. `kiln/chain/` and `kiln/profiles/` are
not Kiln ownership: foreign DLLs there count even when their names start with `kiln-`. A Library path must be below
this launcher's real Library root; an unrelated folder named `library` does not identify a mod. A module is its mod's
by Kiln's marker in its game-folder copy
(`.kiln-library.json`), by a Library or Copy-mode path (`library/<kind>/<id>/`, `kiln/profiles/<pid>/<kind>/<id>/`), by its
folder's name among the profile's mods (`mods/<id>/`, `greeneye/<id>/`, an EML or XHL mod's original folder), or as a
Library native by its DLL's name; else it is named by its file and folder. Unmanaged DLLs are identified by their
Windows-normalized paths (`ClashMod.modulePath`), so two folders' DLLs with the same file name do not disappear into
one owner. Patches of one mod (two DLLs of one mod too) never pair.
Before attribution, boot.json and hooks.json must both name the same nonzero PID, and boot.json must name this game
folder and profile. Missing or mismatched identity turns the warning off, with a reason, rather than offering another
profile's switches. Marker reads are capped and resolved inside the game or Library; external links are not read.

**When two mods meet.**

| Kind | Means | Needs |
|---|---|---|
| bytes | their patched ranges overlap; this can overwrite a change, but does not prove breakage (mods can chain hooks) | a matched last-start snapshot |
| function | both patch inside one function of the game: by the exe's own function table (its x64 exception directory, one entry per function chunk, as tools/sigport's `chunk_of`) | the exe that start ran: boot.json `exe.sha256` of the same `pid` equal to the game's exe now; else this test is off |
| needs | one changed bytes the other looks for when it starts: a Kiln symbol on a scan's bytes in `sigdb/foreign/<id>.json` (the scan's bytes from that symbol, at most the signature's length, by the build record `kiln/sigdb/builds/<side>/<sha>.json`), or a row on exactly that symbol. Wildcard-only changes do not count. A `jump-tolerant` scan accepts a jump of at most `head` bytes at its start | the registry in the game (an older Kiln has none) and the mod of that file's `id` (any kind) in the profile, on |

The last one is how Building Tools with Transmogrification Station shows, though Building Tools only reads there:
Transmogrification Station 1.1.3 jumps from `ui/NativeTextLine`'s first 5 bytes, which Building Tools' `UiBeginText` scan
(its menu, required) looks for, so the warning reads "Transmogrification Station changes game code that Building Tools
looks for when it starts (the game's menu and on-screen text code (ui/NativeTextLine)). This may stop part of Building
Tools from working: its menu (required)." The two also patch one function (client build 27063612, the chunk at `+0x2dbe24`: Transmog's
relay jump and Building Tools' redirected ApplyMaterials calls). Its 18-byte jump on `ui/PlayStateUi` is not a clash:
Building Tools accepts those bytes changed (`PlayUi` is jump-tolerant, `head` 18).

**The place in words.** The launcher says a sigdb symbol by its area ("the game's menu and on-screen text code
(ui/NativeTextLine)"; the areas are `shell.foreignClash.area.*` in the launcher's texts), by its name when it has no
words for the area, and "the same game code" without one. A `needs` place adds the feature of the other mod that may
stay off, as the registry says it. The snapshot does not prove scan failure or load order; warnings do not assert either.

**One warning per pair**, whichever way round, worst first (needs, bytes, function), with up to 8 places. A pair a compat
rule names, one `when` matcher for each side (`module` globs against the mod's DLLs, `mod` as `<engine>:<id>`), is left
to that rule only when all its conditions are accounted for by the pair: the curated rules (`compat-rules.json`, e.g.
Creative Mode with Building Tools) warn before the first start and say more. A pair with a side switched off in the profile since that start is gone: that was the fix.

**Limits.** It sees the last start only, and only patches that were still in the code when kiln-core wrote the map
(`codePatches`: after the boot, again at a world and on changes). Two mods writing the very same bytes leave one row,
the last writer's, so that case shows only through the function or the registry test. A function split into chunks
counts per chunk. `needs` knows only the mods in `sigdb/foreign` (Building Tools today). A mod Kiln does not manage has
no switch here: the warning names its DLL. Input limits are 4,096 patch rows, 256 owners and 32 DLL labels per owner;
8 places are retained per pair during calculation, not only when the result is returned. Registry reads inspect at
most 512 directory entries, 64 files of at most 1 MiB, 128 scans per file and 1,024 scan-symbol comparisons overall.
Signature matching uses at most 4,096 bytes per pattern. Over-limit or malformed data is ignored; no start is blocked.

## Off in the profile, the player's own folder

(0.2.0-dev.31.12.) A mod the profile has off can still have a folder of the player's where its loader reads, and Kiln
never writes into, switches, replaces or removes such a folder. What each engine does with it, and what its state file
says:

| Engine, who runs it | The player's own folder of a mod that is off | State |
|---|---|---|
| ShroudForge entries, Kiln hosts ShroudForge | kiln-shroudforge has the runtime skip it this start (`shroudforge_host_skip_packages`) | kiln.log line; `shroudforge.json` `profileOff` |
| EML entries, Kiln hosts ShroudForge | kiln-eml has the runtime skip it the same way | `eml.json` `disabled`, "… is skipped this start" |
| either, a runtime without the export, or ShroudForge's own loader | runs while ShroudForge's own switch is on | kiln.log warning; `eml.json` `own-loader`, "runs … although it is off in the profile" |
| EML, EML's own loader | runs (EML has no switch) | `eml.json` `own-loader`, the same words |
| EML, Kiln's own runner (drop-ins on) | skipped by kiln-eml (before 0.2.0-dev.31.12 it ran as a drop-in) | `eml.json` `disabled`, "… is skipped this start" |
| EMF, Kiln's own runner | not loaded: the profile's entry comes first and keeps the id, the folder is "a second copy … ignored" | `emf.json` `disabled` |
| Native mods (Kiln's loader, drop-ins on) | not loaded: "the profile lists … too (the profile wins over the drop-in folder)" | `native.json` |

Since 0.2.0-dev.31.12 the other loaders say it too (see "A mod the profile has off, while the engine's own loader runs"
above):

| Engine, who runs it | The player's own folder of a mod that is off | State |
|---|---|---|
| EMF's, Greeneye Loader's, Shroudtopia's or Flame's own loader | runs while that loader's own switch is on (Kiln reads the switch; it changes nothing) | `emf.json`, `greeneye.json`, `shroudtopia.json`, `flame.json` `status` `own-loader`, "runs (your own folder …; …) although it is off in the profile", and how to turn it off there; `disabled` when that switch keeps it off too |
| Native mods, a DLL of it also loads as a chain proxy (`kiln/chain.ini` `[chain]`, `dinput8-chain.ini`) | its DllMain runs whatever the profile says | `native.json` `chainProxy` (the proxy's file) and the reason; a phase dllmain mod is `loaded` |

The support report's `off-but-runs` warning names every such mod of a folder of the player's own (`own-loader` rows
with `state` or `status`, `chainProxy`), never Kiln's copy that is still there ("runs (Kiln's copy …"), which the next
Play takes out. Left for a later release: an enabled native mod whose DLL is also chained loads twice (Kiln and the
proxy).

## Status files and logs

Each plugin writes `kiln/state/<engine>.json` (every mod, its status and reason) and logs under its own tag in
`kiln/logs/kiln.log`: `[greeneye] ...`, and a mod's own lines as `[greeneye:<id>] ...`. Greeneye and Shroudtopia also
keep the log file their mod authors ask for in bug reports: `kiln/logs/greeneye-loader.log`,
`kiln/logs/shroudtopia.log`.

## Tests

`native/plugins/compat/tests/run.py` runs each plugin in a stand-in game process under plain Wine with test mods that
exercise API, path, malformed-file, lifecycle and concurrency regressions, and `native/plugins/compat/tests/lab.sh` puts read-only probes into a lab dedicated server.
