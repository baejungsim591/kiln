# Kiln in the game client

Kiln runs in `enshrouded.exe` as well as in the dedicated server. In the client it boots the same way (dinput8 proxy,
entry gate, core, symbol database, services, .NET host). When the client **hosts** a world (single player or co-op
host), the game runs a full server world in the same process, and all of Kiln's server-side services work there. When
it joins someone else's world, only the client world runs locally. RE evidence: `docs/re/client.md`.

Status: first measured on client build 26404966 (`sigdb/builds/client/ce6fdba6….json`, `"verified": true`; the numbers
below are from it). The current clients, 27093864, 27063612 and 27054636, are checked from the game's code only and have not run
in a real game. **Runtime-verified** on 26404966: two launches through Steam (GE-Proton11-11), a new throwaway world
hosted online (Host_Online) and offline (Host_Offline), two hosted sessions in one process, two clean exits. The server
regression passes too: `build c5c9fe50…: verified`, all services load, tick-stats format unchanged. Not covered by
these runs: joining a remote world (REMOTE), service write paths on the client, kiln.ui / kiln.net. Joined sessions ran
later: see "Mods and sides" below.

Measured (kiln.log, tick-stats.jsonl, probe mod):
| | server world (hosted) | client world | prediction |
|---|---|---|---|
| thread | GameServer (692 / 688) | main (392 / 388) | main |
| steps/s | 60.0 (clock 60/s) | 60.0 (clock 60/s) | 80-90 (re-simulation) |
| step p50 / p99 | 2.4 / 10 ms | 1.06 / 2.0 ms | 0.2 / 2.1 ms |
| Kiln Pre p50 (13 subscribers) | 0.029 ms | 0.003 ms | - |

## Boot and side
- The proxy is the same `dinput8.dll` as on the server. The client imports `DINPUT8!DirectInput8Create` too. The entry
  gate patches the SteamStub `.bind` entry point and restores it before the stub runs.
- The **side** comes from the exe's PDB name (`enshrouded.pdb` = client, `enshrouded_server.pdb` = server), falling
  back to the exe name. `kiln.log`: `side: client (pdb enshrouded.pdb)`.
- The side selects the definitions (`kiln/sigdb/<side>.json` + `<side>.d/`), the build records (`sigdb/builds/<side>/`)
  and the `kiln.json` section for that side.
- Steam launch options: none are needed with GE-Proton11-11 or newer. Its wine loads a native `dinput8.dll` from the game folder
  without an override (tested on 11-11, see `docs/re/client.md`; also tested on 11-12 by a user, issue #77).
  The launcher checks Steam's GE-Proton11-11+ per-app compatibility mapping, or the global
  `CompatToolMapping/0` default when no app-specific mapping exists, in `kiln-manage::game`.
  It suppresses the routine warning for known compatible runners; unknown or older runners keep it. **If Kiln does not load**, the launcher still offers
  `WINEDLLOVERRIDES="dinput8=n,b" %command%` as the fallback, regardless of the runner. The user's entry already has
  `WINEDLLOVERRIDES="dinput8,dbghelp,winmm=n,b" DXVK_FRAME_RATE=117 %command%`, which works as is.
- The game's crash reporter is its own exe started again (`enshrouded.exe --upload-dump "<dir>" --process_duration <t>`, also on the
  dedicated server). The proxy leaves that process alone: no core, no chain, kiln.log, proxy.log and play-once.ini untouched, so the
  crashed session's kiln.log stays `kiln.log` until the next real start.
- `KILN_DISABLE=1 %command%` starts the game without Kiln (and without chained DLLs). Removing `dinput8.dll` does the
  same permanently. The launcher's "play vanilla once" does it for one start without touching Steam: it writes
  `kiln/play-once.ini` `mode=vanilla`, which the proxy deletes as it reads it ([profiles.md](profiles.md)).
- **The game data of "play once without mods" and "play once vanilla".** EML mods and ShroudForge's startup mods
  change the game's data files themselves (`<exe>.kfc`, `.kfc_resources` and added `.dat` files). Since
  0.2.0-dev.32.24 a no-mods start puts them back before the game runs: the core loads Kiln's two data writers, and
  nothing else, in a restore-only mode. kiln-eml puts back its own output ([eml.md](eml.md)); then kiln-shroudforge calls
  ShroudForge's restore-only entry, which puts ShroudForge's clean copy back over the output it can prove its last
  startup pass left, and runs nothing else
  ([shroudforge-compat.md](shroudforge-compat.md#510-play-once-without-mods-puts-the-clean-game-data-back-020-dev3224)).
  No mod runs, and no mod's switch changes; the next start with mods writes the modded data again, as after any profile
  change. Output either cannot prove is its own stays as it is, and so does data without a trustworthy clean copy (a
  backup of an earlier game build): the start goes on anyway, with one kiln.log warning, and `playOnce` in `kiln/state/eml.json` or
  `kiln/state/shroudforge.json` names the reason and says that the data may still be modified (the support report
  carries both). Steam's "Verify integrity of game files" then puts the original files back. Not covered: on a game
  build Kiln has not verified a no-mods start is safe idle and restores nothing, and a vanilla start loads no Kiln code
  at all, so the archives keep the last patches there: those starts are vanilla in code, not in game data.
- **A modded world loaded without Kiln's mods loses their content** (vanilla, without mods, or Kiln idle on an
  unverified build): the game has no template for a block, prop or item a Kiln mod added, drops them as the world loads
  and saves about 30 s later. The launcher says so where you pick such a start and backs up the saves and Kiln's world
  records (`kiln/data/worlds`, `worldtables/worlds`, `kiln.build/regions`, `kiln.terrain`, `characters`) before every
  one (0.2.0-dev.32.8, `kiln_manage::launch::without_mods`); a Steam Play start makes no backup, except the first start
  of a game version Kiln has not verified, which Kiln backs up itself ([below](#a-new-game-version-backs-up-your-saves-first-020-dev3214)).
  Getting a world back: [launcher/custom-game-folders.md](launcher/custom-game-folders.md#getting-a-worlds-kiln-content-back).

## A new game version backs up your saves first (0.2.0-dev.32.14)

The first time a game build starts that Kiln has no verified record of (a game update Kiln does not know yet), Kiln
copies your saves before anything of Kiln's or of a mod touches the game. It does that whoever started the game: the
Kiln Launcher, Steam's Play button, or a dedicated server's own start (the same on a server,
[dedicated-servers.md](dedicated-servers.md#a-new-game-versions-first-start-backs-up-the-world-first-020-dev3214)), and
whatever you answer to the unverified-version question. Kiln's mods on an unknown game build are where a save can go
wrong (a field that moved in the update), so this copy is from before the first such session.

- **What:** the save folders the game uses (every Steam account's `userdata/<account>/<app>/remote` of the app Steam
  started, the game's own rolling copies in `remote/backup` left out; `Saved Games/keen games/Enshrouded` and
  `Saved Games/Enshrouded`) and Kiln's records of your worlds (`kiln/data/characters`, `worlds`, `worldtables/worlds`,
  `kiln.build/regions`, `kiln.terrain`), each file with its checksum, read only: nothing in your save folders is ever
  moved, changed or deleted.
- **Where:** in the game folder, `kiln/backups/new-build/<UTC time>-<build>/`, in the launcher's backup format. The
  launcher's **Saves**, **Backups** list shows it as "before a new game version", and **Restore** puts it back like any of
  its own backups (your saves as they are now are backed up first). By hand: close the game and copy each folder's files
  back (`steam-<account>/` into that account's `remote/`, `local/` into `Saved Games/keen games/Enshrouded/`,
  `kiln-worlds/` into `kiln/data/worlds/`, and so on).
- **When:** once per game build: `kiln/backups/new-build/builds/<exe sha256>.json` marks a build as done (delete it to
  back up that build again at its next start). A verified build never backs up here.
- **The question names it:** on a client the copy is made before Kiln's unverified-version question, which then ends
  with "Kiln backed up your saves before this question, in the game folder: kiln\backups\new-build\<id>." instead of
  "Only a start from Kiln's launcher backs up your saves first."
- **Bounds** (`kiln.json` `"new_build_backup"`, also in a side section): `"keep"` (default 3, 1 to 50) automatic backups
  stay in that folder, the newest; `"max_mib"` (default 4096, 1 to 1048576): a bigger copy is not made; and it is made
  only with 2 GiB still free on that disk afterwards. `"enabled": false` turns it off.
- **kiln.log** says what happened in one line starting `save backup:` (copied, nothing to copy, too big, not enough room,
  failed), and `kiln/state/boot.json` `newBuildBackup` has the outcome. Not enough room and a failure try again at the next
  start; a failure is also one of boot.json's errors, and the start goes on (an idle Kiln would load a modded world
  without its mods, which is no safer). On Windows a start while the launcher restores a backup of this game's saves copies
  nothing either (the launcher holds `kiln/backups/new-build/.lock`; under Proton the game's Wine lock and the launcher's
  Linux lock do not see each other): the next start backs up. The launcher refuses a restore while the game runs, so
  never during that copy.
- Not covered: a start where Kiln cannot read the game exe at all (Kiln stays idle and copies nothing), and later starts
  of the same build (the launcher's own backups cover those: before every start without mods or with a changed mod set).
  A start Steam did not make (the launcher's direct start of a folder no Steam library knows) names no Steam app, so its
  copy has no Steam account folder, only the local folders and Kiln's records, and it still counts as the build's one copy.

## Profiles, chain loading, native mods
On a client, the Kiln Launcher activates a **profile** by writing `<client>/kiln/profile.json`: the managed, native,
plugin and EMF mods to load (usually `Z:\…` paths into the launcher library), the config folder and the per-mod data
folder. Steam's Play button then boots that profile. No profile.json = the drop-in folders as before. Another tool's
`dinput8.dll` (EMF's loader) is moved to `kiln/chain/` and loaded by Kiln's proxy from `kiln/chain.ini`. Details:
[profiles.md](profiles.md), [native-mods.md](native-mods.md). What the last start did: `kiln/logs/proxy.log`,
`kiln/state/{boot,mods,native}.json`, or `tools/client/client.sh status`. For a bug report: the launcher's Logs page,
"Save report...", or `kilnctl report --dir <client>` ([launcher/support-report.md](launcher/support-report.md)).

## Install, remove, inspect: `tools/client/client.sh`
```
tools/client/client.sh status                 # build record, installed?, kiln.json, profile, play-once, chain.ini,
                                              # last boot (state/boot.json, mods.json), game running?, launch options
tools/client/client.sh deploy --real --policy any [--core-only] [--probe]
tools/client/client.sh undeploy --real [--purge]
tools/client/client.sh deploy --real --policy any --mod <built mod folder>   # extra mods; undeploy removes them
                                              # (an active profile with kiln drop-ins off gets "dropins" on; undeploy
                                              # puts it back)
tools/client/client.sh logs [n] | report [n] | check | backup-saves
```
- The default target is the Steam folder (`~/.local/share/Steam/steamapps/common/Enshrouded`). Writing there needs
  `--real`. `--dir <folder>` targets a copy instead; a copy only needs `enshrouded.exe`, not the 40 GB of data.
- Status reads launch options only from an explicitly set `STEAM_ROOT` for the lab's own Steam client. Without it,
  that section is skipped. The owner's `~/.local/share/Steam` config (including symlink aliases) is never read.
- Deploy writes only `<client>/dinput8.dll` and `<client>/kiln/` (core, services, Kiln's own plugins such as
  kiln-emf, recorded in `kiln/.kiln-plugins`, sigdb, .NET, host). A `dinput8.dll` that is not Kiln's (another loader) is
  copied to `~/.local/share/kiln/client-backups/<time>/` first, along with the previous `kiln.json`.
- Undeploy removes Kiln's `dinput8.dll` and restores the original one. `--purge` moves `kiln/` into a backup folder;
  it never deletes it.
- Both refuse while the game runs. Saves are never touched: they live in Steam's `userdata/<id>/1203620/remote/` and the
  prefix. `backup-saves` only copies them out.
- `--core-only` deploys no service DLLs (staged tests). `--probe` adds the read-only probe mod `tools/client/probe`.

## kiln.json per side
```json
{ "policy": "ask", "clr": true, "plugins": true, "log_level": "info",
  "server": { "policy": "verified-only" } }
```
A `"server"` or `"client"` section overrides the top-level keys on that side (`config.cpp: apply_side`).

On an unverified build, `ask` (the default) asks the player whether to load mods for this launch, with Yes as the
default button (Enter continues with mods; 0.2.0-dev.32.9, `kUnverifiedPromptDefaultYes`). A launcher start
whose Continue the player already pressed does not ask again (`kiln/unverified-start.json` plus a random per-launch
command-line nonce, that start only). A leftover file cannot approve a later Steam Play start. The dedicated server always warns and continues under `ask`. Set `any` to skip the client prompt or `verified-only` to start
unverified builds with Kiln idle. The question's second paragraph (0.2.0-dev.32.8, `native/core/src/unverified_prompt.h`)
says what No does: "Starting without mods: blocks and items that mods added to a modded world are deleted when the game
saves. Only a start from Kiln's launcher backs up your saves first." (Since 0.2.0-dev.32.14 the first start of a build
backs up before the question, and the question names that backup instead: [above](#a-new-game-version-backs-up-your-saves-first-020-dev3214).) `verified-only` on an unverified build is such a
start every time, and so is a dedicated server's idle under it: the world's Kiln content goes at its next save (since
0.2.0-dev.32.9 the server's start backs the world up first, [dedicated-servers.md](dedicated-servers.md#a-start-without-kilns-mods-backs-up-the-world-first-020-dev329)). A top-level `"policy": "verified-only"` now also means `ask` (kept for old
files). Put the opt-out in the `client` or `server` section as above. The launcher saves the
setting to the selected game's side. Verification and record holds still come from sigdb.

`"preview"`: lifts the client gate ([services/caps.md](services/caps.md#the-client-gate-dev28)) for capabilities that
are held until their game test (the core's list holds only `kiln-sfi.sf18`, a release-policy veto that `preview` does not lift): `true` for all of them, or a list of capability names. In a side section it
replaces the top-level value.
`"new_build_backup"` (0.2.0-dev.32.14): `{"enabled": true, "max_mib": 4096, "keep": 3}`, the save backup at a new game
version's first start ([above](#a-new-game-version-backs-up-your-saves-first-020-dev3214)); a side section replaces it key by
key, a wrong type or a value out of its bound gives the default and one kiln.log warning.
`"mapLayersTrace"`: `true` makes kiln.map write, per map screen and rate-limited, what each stage of its map-layer draw pass saw
(`kiln.map trace` lines in kiln.log); the environment variable `KILN_MAP_LAYERS_TRACE=1` does the same; off by default, a side
section's value replaces the top-level one ([services/map.md](services/map.md#diagnosing-a-layer-that-never-draws)).
`"developer_debugging"`: `true` writes `kiln/state/debug/<pid>.json` and serves a local control pipe, so `kiln debug` can prove which process it attaches to ([modding/debugging.md](modding/debugging.md)); default `false`, and a side section's value replaces the top-level one.
`"cooked"`: what kiln.assets does with a mod's cooked file no cook of this game made (no receipt lists it,
[modding/cooking.md](modding/cooking.md)): `"warn"` (the default, `kCookedDefault` in `native/services/assets/cooktrust.h`)
loads it with one warning per mod, `"local"` does not load it, `"any"` loads it (development servers); read by
kiln.assets itself, with the same side sections.
`"ui": {"chatHistory": true}`: Up/Down history in the game's chat field ([chat-history.md](chat-history.md)); off by
default, read by kiln.ui at start (top level only), shown in the launcher's Settings.
`"ui": {"chatCompletion": false}`: Tab completion of Kiln commands in the game's chat off
([chat-history.md](chat-history.md#tab-completion)); on by default (0.2.0-dev.29.22), needs Kiln on the server, read by kiln.ui at start
(top level only), shown in the launcher's Settings.
`"ui": {"chatColors": false}` (0.2.0-dev.32.11, GitHub #44 phase 5): the extra chat colours (ten more of the game's own
styles for servers' coloured lines) and players' name colours (a server's ranks or groups) off; on by default, with rich lines
only, `KILN_CHAT_COLORS=0/1` wins where it is set; read by kiln.ui at start (top level only). A build without sigdb feature
`chat.ui.colors` (extra colours) or `chat.ui.namecolor` (name colours), a fault, or a game that ended while they were
drawn (`kiln/state/chat-colors.trying`: off for one start) turns that part off by itself
([services/chat.md](services/chat.md#name-colours-and-the-extra-colours-since-020-dev3211)).
`"ui": {"chatRich": false}` (GitHub #44 phase 2): Kiln's rich lines in the game's chat off (a server's coloured,
bold or image lines then show as plain text, and the server is told so); on by default, `KILN_CHAT_RICH=0/1` wins where
it is set; read by kiln.ui at start (top level only). A build without sigdb feature `chat.ui.rich`, a fault, or a game that
ended while Kiln's lines were drawn (`kiln/state/chat-rich.trying`: off for one start) turns them off by itself.
`"ui": {"chatPad": false}` (GitHub #44 phase 5, 0.2.0-dev.32.11): the controller buttons in the game's chat field off
(D-pad history, RB/LB completion, B closing the match list, Y asking the game for its controller keyboard;
[chat-history.md](chat-history.md#with-a-controller-or-on-a-steam-deck)); on by default, `KILN_CHAT_PAD=0/1` wins where
it is set; read by kiln.ui at start (top level only). Y needs sigdb feature `chat.ui.padkeyboard` on the game build.
`"ui": {"chatClicks": false}` (0.2.0-dev.32.11, GitHub #44 phase 3): clickable chat lines off; on by default,
`KILN_CHAT_CLICKS=0/1` wins where set. Read by kiln.ui at start, shown in the launcher's Settings. Clicks need chat-field
geometry (Tab completion or history search enabled); a frame whose line rectangles fail a check takes no clicks in that
chat (checked again every frame). Guarded memory faults or a renderer-frame mismatch turn clicks off for the game.
`"ui": {"chatLog": false}`: the in-memory chat log off; on by default, `KILN_CHAT_LOG=0/1` wins where set. Read by
kiln.ui at start, shown in the launcher's Settings. `"ui": {"chatLogLines": 2000}` sets its ring size (200-10000 lines).
Rich bodies, including bodies waiting for their game chat line, share a 4 MiB budget. Nothing in this store is saved or
written to kiln.log; it is lost when the game exits. The scrollback panel is a separate phase.
`"ui": {"chatLinks": false}` (0.2.0-dev.32.11, GitHub #44 phase 3): links in servers' chat lines off: they are not offered
when a line is clicked. On by default, and each link still asks first (the Open/Copy/Cancel dialog with the full host,
https only); read by Kiln.Ui when kiln.json changes, shown in the launcher's Settings ("Links in chat").
`"ui": {"overlay": "off"}` (0.2.0-dev.29.18): Kiln's overlay drawing off, as `KILN_UI_OVERLAY=0` (which wins where it
is set); `"auto"` by default; read by kiln.ui at start (top level only), shown in the launcher's Settings
([ui.md](ui.md#frame-generation-mods-and-drawing-off)).
`"ui": {"overlayMemoryCheck": false}` (0.2.0-dev.32.29): the overlay's graphics-memory check off, as
`KILN_UI_MEMORY_CHECK=0` (which wins where it is set; `KILN_UI_MEMORY_CHECK=1` turns the check on over kiln.json). On by
default, read by kiln.ui at start, not shown in the launcher's Settings; with it off kiln.log has one line saying so.
In the game it is the toggle "Graphics memory check for Kiln's menus" in Kiln's menu, Settings > Kiln, which writes this
same key to kiln.json and applies at the next game start (the variable, where it is set, still wins; the toggle's text
says so). Once the check has switched the overlay off, Kiln's menu cannot be opened, so the toggle cannot help then:
set the key in kiln.json by hand, or `KILN_UI_MEMORY_CHECK=0`, and start the game again. The
check, since 0.2.0-dev.32.21: before each large allocation of the overlay's (ImGui's textures and draw buffers) Kiln asks
Vulkan (`VK_EXT_memory_budget`) how much of the heap that allocation would live in is left, and if it is not enough the
overlay's drawing is off for the rest of the session (the Mods entry says "not enough graphics memory for the overlay",
kiln.log has the numbers). A card with 4 GB (a GTX 1650) is already at its budget with the game alone, so nothing was left
and every Kiln menu was gone. The rule now: the allocation goes ahead when it is at most `left + slack`, slack =
`max(256 MiB, heap size / 8)` of that heap (`vkmem::allowed` in `vk_memory_budget.h`); Windows pages memory over the budget
out to system memory instead of failing, so a little over is safe. Only an allocation beyond that is refused. With the
check off the overlay never asks: a card that is truly out of memory can then stutter, or crash the game, where the check
would have switched only the overlay off. Turn it off only if the looser check still switches the overlay off on a card
that runs the game and the overlay fine without it.
`"ui": {"fogPatch": false}` (kiln#203): Kiln's change to the game's fog shader off, as `KILN_FOG_PATCH=0` (which wins where it is
set; `KILN_FOG_PATCH=1` turns it on over kiln.json). On by default, read by kiln.ui at start, not shown in the launcher's Settings.
While the game loads, kiln.ui makes a copy of the one shader that adds the point lights up in the volumetric fog, so a mod's
light can say how much fog glow it makes (`fog` on a light block; [modding/vfx.md](modding/vfx.md#lights-and-fog)). With it off, a
light's `fog` has no effect and the fog looks as the game makes it. The same is true while Kiln's overlay is off
(`"overlay": "off"` or `KILN_UI_OVERLAY=0`): the patch is installed with the overlay's hooks, so with the overlay off it is not
installed either, and every light's fog looks as it does today. Where a patched shader fails, the game's own is used and the shader
is written to `kiln/state/fog-patch.off` (a game that ended while one was being compiled leaves `kiln/state/fog-patch.trying`,
which becomes an entry in that list at the next start); delete `fog-patch.off` to let Kiln try again. The details and kiln.log lines
are in [render.md](render.md#the-fog-shader-patch-kiln203).
`"ui": {"imguiErrors": "show"}` (0.2.0-dev.32.17, for mod authors): Dear ImGui's own error tooltip over the game again for
a mistake in a mod's drawing (a Begin with no End, a SetCursorPos with no item after it); `"break"` also breaks into an
attached debugger at each new one. `"log"` (the default; also for a missing or unknown value): each such error is one
kiln.log warning the first time, nothing on the screen. `KILN_IMGUI_ERRORS=log|show|break` wins where it is set. Read by
kiln.ui at start ([ui.md](ui.md#dear-imgui-errors-since-020-dev3217)).
`"ui": {"outlines": "game-first"}` (0.2.0-dev.30.3): mods' outlines on entities (`Ui.World.Outline`) against the game's
own highlight (the building cursor's). `"game-first"` (the default; also for a missing or unknown value): the game's
highlight wins. `"mods-first"`: mods' outlines win over the game's highlight (never over another tool's, such as Quick
Deposit's or Find's). `"off"`: mods' outlines are accepted and wait (state `Waiting`,
reason `SwitchedOff`). Read by kiln-ui.dll at the first outline request of the game's run (top level only), so a change
applies at the next start ([render.md](render.md#outlines-since-020-dev303)).
`"impacts"` (0.2.0-dev.31.33, kiln#116): the game's impact memory, on the side that simulates hits (a dedicated server,
or the PC that hosts). Read at start (top level only: a `"server"` or `"client"` section doesn't change it), so a change
applies at the next start; a value of the wrong type keeps the default, with a warning in kiln.log.
`"staminaLifeTime"`: `true` by default: kiln.content gives the four stamina-damage hit templates of Chain Lightning and
Lightning Channel a 2 s `LifeTime`, so each hit ends after it lands; `false` keeps the game's data, where every such hit
that doesn't empty the target's stamina stays for the session.
`"orphanCleanup"`: `false` by default; `true`: kiln.abilities ends, every 10 s, hits the game can no longer end whose
hit entity has been gone for `"orphanCleanupAfter"` seconds (default `60`, 10 to 3600; outside that, the nearer bound),
through the game's own end of a hit.
Details: [services/abilities.md](services/abilities.md#makers-and-orphaned-instances-since-020-dev3133-kiln116).

## Symbol database per side
- `sigdb/symbols/client.json` is the core set. It is the server's core set unchanged (all of its patterns match the
  client once, and the functions are the same), plus `WorldDestroy` (feature `world.lifecycle`) and `IsLocalPlayer`
  (`client.local_player`).
- `kiln/sigdb/client.d/` is **composed** at deploy (`tools/sigport/sides.py`):
  - `server.d/<name>.json` is used unchanged, unless `client.d` has a file of the same name.
  - `client.d/<name>.json` with `"extends": "server.d/<name>.json"` is an overlay. Its entries replace the base's by
    name, and `"remove": {"symbols": [], "constants": [], "features": []}` drops base entries.
  - `client.d/<name>.json` without `"extends"` is a standalone client definition (e.g. `net.json`, `ui.json`).
- Overlays today: `assets`, `chat`, `content`, `emf`, `gameplay`, `pacing`, `quests`, `rules`, `saves`, `skills` and
  `time` (`.json`; patterns that differ on the client). The newest client build records are 27093864
  (`sigdb/builds/client/12360f80….json`, a static port from 27063612), 27063612
  (`sigdb/builds/client/20f1d447….json`) and 27054636 (`9dc2f50d….json`), all verified, with 410 features declared and
  all 410 on (`skills.canvas` also needs a qualified build: all three are; `ui.entity_screens.nav`, since
  0.2.0-dev.32.16, is on for all four client builds). Since 0.2.0-dev.32.14
  `ui.gemforge.sources`, `stations.stock_ui` and `net.client_guard` are on there (the guard ported to the newer create
  reader, [network](../re/network.md) "The guard on a Kiln client"), as are the new `limits.altar_ui_layout`,
  `rules.active_altar_placement` and `rules.active_altar_removal` (and since 0.2.0-dev.32.16 `markers.map_delete`, the
  map's Remove on a Kiln marker: [markers](services/markers.md#the-players-map-remove-playerdeleted)), and the client no longer declares
  `net.disconnect`, the dedicated server's ([network](network.md#admission)). All
  are static ports, ported and checked from the game's code, not seen in a real game ([release notes
  0.2.0-dev.32.5](release-notes/0.2.0-dev.32.5.md) to [0.2.0-dev.32.9](release-notes/0.2.0-dev.32.9.md)). 26430625
  (`5d9ef2f1….json`, 388 of the 410 features on) is the last build seen in a real game: it booted in a real
  client on 2026-11-05 with Kiln's checks passing; on 26404966 (`ce6fdba6…`) `content.loot` was off.
- Tools:
  - `tools/sigport/sigdb_check.py sigdb/symbols/client.json <exe>` resolves exactly what the core will see.
  - `tools/sigport/sidecompare.py <server exe> <client exe>` compares the two sides function by function.
  - `tools/sigport/build_record.py client <exe> [--verified --note ...]` writes the build record.

## Worlds, threads, ticks
| World (kind) | where | thread | Kiln API |
|---|---|---|---|
| server (0) | dedicated server; a client **while hosting** | the game's server thread ("GameServer" in a client, created at start-up) | `subscribe_tick` / `post` / `on_tick_thread` (unchanged), `Context.Tick`, `Scheduler`, every service |
| client (2) | a client in game (hosting or joined) | the game's main thread | `subscribe_world_tick(…, KILN_WORLD_CLIENT, …)`, `post_world`, `on_world_thread(2)`, kiln.tasks `submit_in`; managed `Client.Tick`, `Client.Post`, a Kiln task's client-world hops ([modding/tasks.md](modding/tasks.md#which-world-a-hop-goes-to)) |
| prediction (1) | a client in game | main thread | `subscribe_world_tick(…, 1, …)`; not a full world: only a storage (`world(1) + world.storage`) inside an object the client world owns, on the client world's singletons and entity tables; it stops with the client world. **It steps first in each frame, before the client world's Pre**: what it reads must be in place before that (docs/re/content.md section 9) |

- A world **starts** at its first step: a new world pointer of that kind, logged
  `tick: client world 0x… started (session N, thread T)`.
- It **stops** when the game destroys it (hook on `WorldDestroy`), logged `tick: server world 0x… stopping`. This
  happens when you leave to the menu, and at exit.
- In the **main menu** no world steps, so nothing of Kiln runs: no Pre/Post, no posted tasks, no managed mods' ticks.
  A native caller that must act there (Greeneye's hot reload revoking an old generation's owner) uses `run_idle` below.
- Hosting again gives a new session. The world pointer may even be the same address, since the allocator reuses it.
  Seen at runtime: session 2 had the same server, client and prediction addresses as session 1.
- `KilnTickInfo.clock_delta` and `wall_delta_ms` are 0 at a world's first step, and `clock_delta` is never negative
  (the prediction clock steps back when it re-simulates).
- Kiln skips SimStep calls that do not advance the world (`ticked == 0`). Client-world ticks therefore follow its
  fixed step, not the frame rate.
- EMF measured the hosted server world at 60 Hz (the dedicated server: 24.5 Hz). Use `ClockDelta`/`WallDelta` for
  time, never step counts.
- `tick-stats.jsonl` lines carry `"world": "server" | "client" | "prediction"` on a client. A dedicated server's lines
  keep their old shape.

### C ABI (`kiln_api.h`, appended to `KilnApi`; check `size`)
`side()`, `world(kind)`, `on_world_thread(kind)`, `subscribe_world_tick(owner, kind, phase, fn, user, out)`,
`post_world(owner, kind, fn, user)`, `subscribe_world(owner, KilnWorldEventFn, user, out)` (KilnWorldEvent:
`KILN_WORLD_STARTED` before the world's first Pre on its thread; `KILN_WORLD_STOPPING` on the destroying thread, world
still intact) and `session(KilnSessionInfo*)`. Since 0.2.0-dev.32.24 also `run_idle(owner, fn, user)` (check `size`).
- `session` gives the state, the per-kind worlds/sessions/steps and whether stops are seen. States:
  - `NONE`: booting, menu or loading.
  - `DEDICATED`: a dedicated server with its world running.
  - `HOST`: a client hosting; the server world is here.
  - `REMOTE`: a client joined elsewhere; there is no server world here.
- Set `out->size = sizeof(KilnSessionInfo)` before calling `session`. After a world tick fault it returns
  `KILN_ERR_UNAVAILABLE` and leaves `*out` untouched, including `side`. Check for `KILN_OK` before reading any field:
  a zero-initialized `side` is not evidence of a server. Unlike `session`, `side()` still returns the process's side
  from its executable identity, even after a fault or with hooks off. This is not the filled-on-unavailable contract
  of `kiln.client.state` below.
- `run_idle` runs `fn` at once on the calling thread, but only while no world of any kind is live: a client in its main
  menu, or before its first world. No world starts until `fn` returns: a world's first step waits for it (the core
  publishes a new world under the same lock, before its `KILN_WORLD_STARTED`). Otherwise it answers
  `KILN_ERR_UNAVAILABLE` and `fn` does not run: a world is live, another idle task is running, a dedicated server, hooks
  off, no world tick, or a build without `world.lifecycle` after its first world (a world never counts as gone there).
  Admission never waits for another thread's idle task: retry later when it is busy, or use `post`/`post_world`.
  Inside `fn` `owner_revoke` may be called (`kiln_api.h` lists where it may run). Keep `fn` short and never wait in it
  for a game thread or a world. A fault in `fn` is caught and answers `KILN_ERR_INTERNAL`.
- `KilnBuildInfo.side` is now real (0 server, 1 client).
- `unsubscribe` removes these handles as well.

### In-core service `kiln.client` v1 (`abi/services/kiln_client.h`)
- `state` (any thread): side, session, generation, `local_player`, per-kind sessions and steps.
- When Kiln cannot tell the session, `state` answers `KILN_ERR_UNAVAILABLE` (since 0.2.0-dev.32.18). That happens after
  its world tick faulted, which stops tick delivery until the game restarts. The record is still filled: `side` is this
  process's own (from the exe, never the other side), the session is `KILN_SESSION_NONE`, `local_player` and `flags` are
  0, and the generation and the counters keep the last values Kiln knew. Before, that case answered `KILN_OK` with side
  0 (`KILN_SIDE_SERVER`) in a game client.
  The Gate's `localPlayer` fields `entity` and `session` read from `state`, so they are refused then too
  (`KILN_ERR_UNAVAILABLE`; in C# `Gate.Read` throws `KilnUnavailableException`) instead of answering 0.
- `subscribe_tick`, `unsubscribe` and `post` for the client world, plus `on_client_thread` and `client_world`.
- `local_player` is read at each client-world Pre from the client world's `LocalPlayerData` singleton (`+4`). On a host
  the same id works with server-world services; EMF confirmed that ids are shared.

### Managed: `Kiln.Client` (assembly `managed/services/Kiln.Client`)
```csharp
if (Client.IsClient && Client.IsHosting) Log.Info($"single player / host; me = {Client.LocalPlayer}");
Client.Tick += (in TickInfo t) => { /* main thread, client world step */ };
Client.Post(() => { /* main thread */ });            // from the server tick thread or anywhere
Context.Scheduler.Post(() => { /* server tick thread: call services here */ });
```
- `Client.State` is `Menu`, `DedicatedServer`, `Hosting` or `Remote`.
- `IsClient`, `IsHosting`, `IsRemote` and `InGame` are shortcuts. `LocalPlayer` and `HasLocalPlayer` give the local
  player.
- `IsClient` and `IsDedicatedServer` always follow the game's exe. After a fault of Kiln's world tick (Kiln stops
  ticking until the game restarts), `State` reads `Menu`, `LocalPlayer` is `EntityId.None` and `HasLocalPlayer` is
  false, because Kiln cannot see the world any more. The session counters keep their last values.
- **Is this the host?** `Game.IsHost` and `Game.IsHostPlayer(player)` (Kiln.Api, since 0.2.0-dev.32.11) answer from the
  same state without Kiln.Client, on any thread, from client or server code. Use them instead of a peer-id bit test
  (the one inside `Network.Kick` is not a contract).

  | Where the code runs | `Game.IsHost` | `Game.IsHostPlayer(p)` |
  |---|---|---|
  | single player, or the host of a co-op game | true | true for the host's own character (once it is known: spawned, and `Client.HasLocalPlayer`), false for joined players |
  | a dedicated server | false (no player hosts it) | false for everyone |
  | a client that joined another machine's world | false | false |
  | the main menu, loading | false | false |

  ```csharp
  // a server-side message handler: only the host (or a server admin) may change the world's respec policy
  var host = Game.IsHostPlayer(ctx.Player) || Players.Find(ctx.Player) is { IsAdmin: true };
  if (!host) return;
  ```
- `ClientWorldSession`, `ServerWorldSession` and `ClientWorldSteps` count worlds and steps. `IsClientThread` tells
  whether the caller is on the main thread.
- `NextTick()`: `await Client.NextTick()` continues on the main thread. An `await` inside a `Client.Tick` handler also
  comes back to the main thread.
- `Client.Tick` handlers belong to the subscribing mod and end when it unloads. A handler that throws five times in a
  row is removed.

### Opening a link (`Client.OpenUrl`, since mod API 0.2.30)
`await Client.OpenUrl(url)` (any thread, game client only) asks the player in a Kiln dialog that shows the full host (its
ASCII form, so a look-alike name shows as what it is) with **Open**, **Copy** and **Cancel** (Escape), then opens the link in
the system browser (Windows: `ShellExecuteW` "open"; under Proton that is the host's browser through winebrowser).
- Only an absolute `https` URL (`http` only for 127.0.0.1, ::1 or localhost), at most 2048 characters, with no user name or
  password, no spaces, backslashes or control characters.
- The dialog, the browser and Copy all get the link's ASCII form: the scheme, the ASCII (punycode) host the dialog shows,
  a port that is not the scheme's own, and the path, query and fragment percent-escaped. No quote, space, angle bracket
  or other non-ASCII or splitting character ever reaches `ShellExecuteW`, which puts the link into the browser's
  registered command line.
- `UrlOpenResult`: `Opened`; `Declined` (Cancel, or Copy: the link went to the clipboard and was not opened); `Refused` (a
  URL that breaks the rules, or the game window does not have the focus: a warn-once log line says why, never the URL,
  which may be a one-time link); `Unavailable` (no overlay to ask: a dedicated server, or a game without Kiln's overlay).
- One dialog at a time, at most 4 waiting. Capability `client.open_url`. Server windows' links use the same path
  ([services/server-ui.md](services/server-ui.md)).

### The clipboard (`Client.CopyToClipboard`, since 0.2.0-dev.32.12)
`Client.CopyToClipboard(text)` (any thread, game client only) puts text on the player's system clipboard, with the same
Windows call Kiln's own Copy buttons make (under Proton or Wine, Wine hands it on to the desktop's clipboard). A map mod's
"copy the position" is one line:

```csharp
var copied = Client.CopyToClipboard($"X {(int)p.X}, Z {(int)p.Z}");
if (copied == ClipboardResult.Copied) Hud.Toast("Position copied", ToastKind.Info);
```

- Only while the game window has the focus, so a mod copies in answer to the player (a key, a click, a menu entry) and
  never fills the clipboard while the player works in another program.
- Text: 1 to `Client.ClipboardMaxBytes` (4096) UTF-8 bytes, well-formed (no lone surrogate), no control characters but
  tab, line feed and carriage return. A null text throws `ArgumentNullException`.
- `ClipboardResult`: `Copied`; `Refused` (text that breaks the rules, or the game has no focus: a warn-once log line says
  why, never the text); `Busy` (another program holds the clipboard open: try again a moment later); `Unavailable` (a
  dedicated server, or no clipboard Kiln can write: `Client.ClipboardAvailable` is false).
- The call opens and closes the clipboard itself on the calling thread and returns at once. It associates the open
  clipboard with the foreground game window (Win32 permits that window to belong to another thread); it creates no
  window and needs no overlay or game-memory reads. It prepares the terminated UTF-16 allocation before emptying the
  clipboard, frees it on failure, and transfers ownership only on a successful system write. Reading the clipboard is
  not offered. Capability `client.clipboard`.

### Game input (`GameInput`, since 0.2.0-dev.31.30, mod API 0.2.28)
The local player's game actions after the game resolved its own input (bindings, controllers, menus), read from any thread, pressed or released for one input step in an `OnSample` handler, or repeated with `Repeat`. In-core service `kiln.client.game_input` v1 (`abi/services/kiln_client_game_input.h`); it shares kiln.client's observation of the local input writer with building input. Reference: [services/client-game-input.md](services/client-game-input.md); guide: [modding/game-input.md](modding/game-input.md).

### Mods and sides
The core gives the side to the loader (`KilnBuildInfo.side` / `KilnApi.side`; Kiln.Host logs `side client`).
Manifests say `"side": "server" | "client" | "both"`.

| Process | `client` and `both` mods | `server` mods |
|---|---|---|
| dedicated server | `both`: at the first server-world step, for the whole run (`client`: skipped) | the same |
| client, main menu | load once in the menu (kiln.ui's UI frame; else at the first world step) and stay loaded until the game exits | skipped: `side 'server': loads while this client hosts a world` |
| client hosting a world | still loaded; the hosted server world drives `Context.Tick` (server thread) | **load at the hosted server world's first step, unload when that world ends** |
| client joined to another server | still loaded; the client world drives `Context.Tick` (main thread) | not loaded (no server world here) |

**Server mods on a hosting client.** Kiln.Host (`ModManager.StartHosting/StopHosting`, driven from
`HostRuntime`):
- Start: the hosted server world's first step, on its thread (GameServer), during the game's loading screen. The
  `server` mods resolve against the mods already running (they may depend on `both` mods), then the `client`/`both`
  mods that failed in the menu for want of one of them. Then `ServerStarting` and `ServerStarted` (`Source`
  `world-started`) reach every mod. kiln.log: `hosting: N of M server-side mod folder(s) loaded for the hosted world in
  X ms: ...`, `lifecycle: hosted server world started (step S); N server-side mod(s) loaded for it`.
- Paused: the pause menu of a world hosted offline stops the server world, and with it everything Kiln runs on its tick
  (the service tick, `Context.Tick`, the requests Kiln's menus queue for it). Since 0.2.0-dev.32.17 kiln.log says so
  once per pause, from the game's UI frame (which still runs): `lifecycle: hosted world paused at step S (no step for N
  ms; the pause menu of a world hosted offline stops it)` when it has not stepped for a second, then `lifecycle: hosted
  world resumed at step S after N s` at its next step. This is a no-step heuristic, not the game's pause flag: a save
  or stall lasting a second can also produce this pair, even in a hosted co-op world that does not pause at Esc.
  It observes only; it never drives services or changes world state.
- Stop: the game destroys the server world when the player leaves to the menu, joins another server or quits.
  `KILN_WORLD_STOPPING` arrives on the server thread with the world intact: `ServerStoppingEvent` (`Reason`
  `world-stopping`) to every mod, then each `server` mod unloads (dependents first, `OnUnload`, its owner revoked: its
  ticks, commands, event handlers, god-mode holds, hooks go). kiln.log: `hosting: the hosted world ended (...): N mod(s)
  unloaded in X ms: ...`. Mods that came with them go back to `failed` ("a server-side dependency unloaded with the
  hosted world; it loads again with the next one"); `client`/`both` mods stay loaded (`Lifecycle.Phase` = `Idle`).
- The next hosted world loads new instances: static state of a server mod does not survive between hosted worlds (keep
  it in `Context.DataDirectory` or world data). A server mod that failed or was unloaded by hand in one hosted world is
  tried again in the next.
- `load`/`reload` (control folder, `Mods.LoadAsync`/`ReloadAsync`) accept `server` mods while hosting; in the menu they
  answer the skip reason. A new version with another `"side"` is refused (`RestartRequired: mod <id>'s new version changes
  "side" ...`, 0.2.0-dev.31.18), at a `load`, a `reload` and the next hosted world alike: the registry stage ordered the
  start's `server` mods with their side ([architecture.md](architecture.md#what-reload-id-covers)). `state/mods.json` and `Mods.All` show `skipped` in the menu, `loaded` while hosting.
- kiln.json `"mods": {"hosted": false}` keeps `server` mods off on a client (`side 'server': not loaded on a client
  (kiln.json mods.hosted is false)`). Both reasons are `HostedReasons` in managed/Kiln.Api/Mods.cs (Kiln.Host writes
  them, Kiln.Ui reads them; kiln-manage's `profile::GAME_HOSTED_*` copies are checked against that file).
- What players read (a player took Loot Leveler and Enemy Leveler for server-only when the launcher said "not loaded
  on a client", 2026-11-11): the launcher and the in-game Mods page never call a Kiln `server` mod skipped or
  server-only on a client (kiln.log and `state/mods.json` keep `skipped` and the reason above).
  - In-game Mods page (`ModCatalog`): state **Waiting**, "Starts with your own world, when you play alone or friends
    join you. It does not run in someone else's world."; the side chip says "Your world only" (other engines' `server`
    mods keep "Server only"). With `hosted` false: "Not loaded", "Off in this game: its kiln.json turns off mods that
    start with your world (mods.hosted is false)." and how to turn it back on.
  - Launcher, profile Mods page, Client: the mods that start with the world come after the load order, lit and
    unnumbered, "Starts with your world" (the long sentence above on hover); the aside counts them ("2 mods load on a
    client. 1 starts with your world."). Play: "3 of 3 mods load on this client. Loot Leveler starts with your world."
    `kiln_manage::profile::resolve_preview_for` predicts it: the menu resolution, then server mods resolved against the
    menu mods already running, then failed dependents retried against both sets, as `ModManager.StartHosting` does.
    These later resolutions use `Environment.hosting` (the Rust twin of `ResolveEnvironment.Hosting`; fixtures
    `side-server-hosting.json`, `side-server-hosting-loaded.json`). What loads in those later phases starts with the
    world (`ResolvePreview.withWorld`: server mods and the mods that need one); a server mod that fails there says
    "Will not start with your world: <reason>". `profile_resolve` takes the game's id
    to read its kiln.json `mods.hosted`.
  - Support report: a note `hosted-mods` ("... starts with the player's own world ..., so "skipped" in the main menu is
    expected"), a warning `hosted-off` for `hosted` false.
  - Not reworded: a `client`/`both` mod that needs a server mod is `failed` in the menu (`dependency ... did not load
    (skipped: side 'server': not loaded on a client)`, the resolver's text) and in-game shows Failed until the world
    starts and loads it; the launcher shows it as starting with the world.
- Without the WorldDestroy hook (`world.lifecycle` off) the stop is seen late: when the next hosted world starts (its
  first step unloads the old instances first), or when the client world steps with no live server world (joined
  elsewhere; `session()` counts a world that stopped stepping 3 s ago as gone). Then no `ServerStopping` is posted (the
  world is gone).

**Why load-when-hosting and not at boot.** What the code and the game allow decided it:
1. A server mod gets the contract it has on a dedicated server: `OnLoad` on the server tick thread at the server
   world's first step, with the world there (services answer), then `ServerStarting`/`ServerStarted`. At boot or in the
   menu no server world exists: world services answer `unavailable`/`wrong thread`, and a mod written for a dedicated
   server fails in `OnLoad` or faults on its first tick.
2. Joined to someone else's server there is no server world and nothing a server mod may touch; loaded at boot it would
   keep running there (the client world drives `Context.Tick`) against a world it does not own.
3. The game gives a clean stop: the WorldDestroy hook runs on the server thread before the world goes, so mods save and
   unregister with the world intact, exactly once per hosted world.
4. A client hosts several worlds in one process and entity ids repeat (the host's player is entity 1 in each);
   services reset their per-world state at `KILN_WORLD_STOPPING`. A new mod instance per hosted world gives server mods
   the same guarantee without extra work in every mod.
5. Mods live in collectible load contexts, so unloading is cheap and leak-checked (Kiln.Host.Tests `HostingTests`:
   two hosted worlds, 0 leaked contexts).
Cost: one `OnLoad` per hosted world, during its loading screen.

**`both` mods.** Loaded once, they see every hosted world through the lifecycle events: do server work between
`ServerStartedEvent` and `ServerStoppingEvent` (`Lifecycle.IsServerRunning`), client work in `Client.Tick` /
`Client.State`. `Mods.Side` is the process side (`Client` on a host), so do not use it to decide whether to do server
work. Sample: `mods/tests/hosted-both-test`.

**Native mods** (`native.json`) keep the process side: a `server` native mod is skipped on a client. A DLL cannot be
unloaded when the hosted world ends, so it could not follow hosted worlds; a native mod that should work on a hosting
client declares `"side": "both"` and checks `api->session()` (`KILN_SESSION_HOST`) or `subscribe_world`.

Loading client mods in a joined (remote) session works the same as in a hosted one (menu load); the client world
drives their ticks.

Test mods: `mods/tests/hosted-test` (`server`: lifecycle lines, `/hosted status|deadcheck|revive`) and
`mods/tests/hosted-both-test` (`both`: server part per hosted world, `/hostedboth`).

Runtime-verified (client 26430625, build verified; a LOCAL world hosted Offline twice in one process):
- Menu: `mod hosted-test 0.1.0 skipped: side 'server': loads while this client hosts a world`; `mods: 6 loaded, 0
  failed, 1 skipped`.
- Hosted world 1 and 2: `hosting: 1 of 1 server-side mod folder(s) loaded for the hosted world in 11.6 ms` / `5.7 ms`,
  hosted-test `OnLoad: side Client, client Hosting, server world session N, ... phase Booting, tick thread True`, then
  ServerStarting/ServerStarted (`world-started`), `the host player alive: GetHealth(1) = 293/293, game mark False`,
  `/hosted deadcheck` 8/8 in each world. hosted-both-test: `server part starts (session 2)` with the same instance.
- Back to the menu (each time): ServerStopping (`world-stopping`) to both mods on the server thread, hosted-test
  `OnUnload ... summary: 13 PASS, 0 FAIL` / `12 PASS, 0 FAIL`, `hosting: the hosted world ended (the game is closing it): 1 mod(s) unloaded
  in 10.5 ms` / `5.4 ms`, `6 mod(s) stay loaded`; in the menu `/hosted` answers `Unknown command`, `/hostedboth`
  answers (phase Idle). kiln.combat: `server world closed (the game is closing it)`, then `world singletons: ...` at
  the next world's first step. 0 `[E` lines; the game quit normally.
- Not run here: a joined (remote) session. Other runs had a Kiln client join a dedicated lab server on the same PC
  (`127.0.0.1`, Join > Dedicated server > Search by IPv4): the sync run on client 26404966 ([sync.md](sync.md),
  "Runtime (real client)"), the human checks of 2026-11-04, and the round 2 tests of 2026-11-04/05 (client 26430625,
  server 26430253), with joins as the first and as a later world of one process. Not run: a joined session on a server
  on another machine or over the internet, and a joined session with `server` mods among the client's own mods.

### For service authors: what changes in a client
- Hooks on engine functions fire for **every** world: client and prediction worlds too. Check the world kind
  (`world + world.storage + storage.kind`) or compare with `api->world(KILN_WORLD_SERVER)` before treating a world or a
  singleton as the server's.
- A client process can run several server worlds one after another. Reset per-world state on
  `KILN_WORLD_STOPPING` (`subscribe_world`) or when `api->world(0)` changes. Never keep a world, singleton or
  GameServer pointer from a previous session.
- Kiln's own services do this (players, time, chat, settings, spawn, saves, items; world already did): see
  `docs/re/client.md`, "Services in a hosted world", and each service's "In a game client" section.
- kiln.combat: at the server world's `KILN_WORLD_STOPPING` it drops held hits and damage requests (their
  status becomes Dropped), deaths, kills, corpses, falls and god-mode holds, and forgets the world's `ImpactSystem` and
  `AttributeRegistry`; the next world binds its own at its first Pre (before its first hit conclusion). kiln.log:
  `server world closed (the game is closing it): N held hit(s) ... forgotten; waiting for the next server world`.
  Before, the old singletons stayed bound for up to 250 steps of the next hosted world.
- `Combat.GetHealth(...).Dead` reported a dead-then-healed host player as `413/413 dead` (session 7, `abt heal` after the
  player died from a fall). Cause: `Dead` was the Actor's raw dead bit, which only the game's `death` program rewrites,
  once per step (Health < 1: set; Health >= 1: cleared). Any health change outside it (Kiln's Heal/SetHealth, god mode)
  left it one step behind; not a wrong world or a stale offset (`actor.state` 0xBF8 is captured on both svn 1287369
  builds, and kiln.combat reads the server world). `Dead` is now the mark as that program will leave it, read through
  the game's own state test (`combat/ActorStateTest`, with the actor's override layer): see
  `docs/kiln/services/combat.md` and `docs/re/combat.md` "Death".

## Runtime verification
The steps below are the checklist for a new game build. Results: `docs/re/client.md`, "Runtime".

First run (core + services + probe, policy any, saves backed up first):
1. `client.sh backup-saves`, then `client.sh deploy --real --policy any --probe`, then start through Steam.
2. Main menu, about 1 min. `kiln.log` should show:
   - `side: client (pdb enshrouded.pdb)`, `sigdb: N/N symbols`, `build ce6fdba6…: UNVERIFIED (policy any) [client]`.
   - `SimStep hooked`, `WorldDestroy hooked`, every service loaded, `boot complete`.
   - No `world … started` while in the menu; `tick-stats.jsonl` stays empty. The game is responsive.
3. Host a world (single player). The log should show:
   - `server world … started (thread T1)`, then `client world`, `prediction world` (thread T2 = main thread).
   - Services' first-step lines and `client: local player entity N`.
   - Probe lines every 10 s: `state Hosting`, the server world at about 60 steps/s, the client-world rate, the entity
     count, the player list (the local player), the time of day. No faults.
   - After 60 s, `tick-stats.jsonl` lines per world.
4. Back to the menu: `client world … stopping`, `server world … stopping`, probe state `Menu`. In the menu no further
   ticks (the stats stop). Optional: host again, check `session 2` and that the services follow.
5. Quit: the game exits cleanly (enshrouded.log `Shutdown 'Steam'`, no crash dialog, process gone).
6. `client.sh undeploy --real`.
7. If all of this holds, re-run `build_record.py client … --verified --note "…"`, deploy the record, and test once more
   with `client.policy` set to `verified-only`.

Session 2: join the client-core lab server (`tools/lab/lab.sh start client-core`, UDP 25870) to check `REMOTE`: no
server world, the client world ticks, the local player id. This needs a way to reach the lab from the client: a LAN or
direct connect.
