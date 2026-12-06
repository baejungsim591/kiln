# ShroudForge mods with Kiln

Kiln runs ShroudForge's Lua mods unchanged. Kiln ships ShroudForge's runtime, built from Kiln's official fork
([frostdev-ops/shroudforge](https://github.com/frostdev-ops/shroudforge)), so ShroudForge mods work even if you never
installed ShroudForge. If you have ShroudForge installed, you keep it: your mod folders and settings stay where they
are, and with one switch Kiln can run your own ShroudForge copy instead of the bundled one. Design and API coverage:
[shroudforge-compat.md](shroudforge-compat.md).

Kiln can also run ShroudForge mods itself, without a ShroudForge runtime: see
[kiln mode](shroudforge-kiln-mode.md) and the launcher's [ShroudForge card](launcher/shroudforge-backend.md).

## For players

1. Install Kiln. Its `shroudforge` component (on by default) puts ShroudForge's runtime in `kiln/plugins/shroudforge/`.
   If ShroudForge was already installed, Kiln replaces only its `dinput8.dll` and leaves `dbghelp.dll`, `winmm.dll`, the
   `shroudforge/` folder and `mods/` alone.
2. Put ShroudForge mods where ShroudForge reads them: `<game>/mods/<mod>/`, or the folder set in ShroudForge's settings.
3. In the game, open **Mods → ShroudForge**, pick a mod, and use its **Switch and settings** panel. This is Kiln's
   existing in-process menu, not a second window; no separate ShroudForge installation is needed. The Kiln Launcher
   and `mods/<mod>/extended.mod.json` edit the same settings. The panel says which changes need a game restart.
   Runtime-only mods normally accept changes within a second or two; startup patches and their switches need a restart.
   If the mod is in a Kiln profile, also change its enabled switch in the launcher profile to keep it across launches:
   the launcher sets that switch from the profile at every activation. Settings you change on the panel stay: they are
   in the copy ShroudForge runs (the panel's FOLDER line names it, `<mods>/<mod>/`), and profile updates keep them, a
   new version of the mod too. Before 0.2.0-dev.29.18, in Copy path mode (a Steam Deck with the game on an SD card, say)
   the panel changed a second copy under `kiln/profiles/<profile>/shroudforge/` that ShroudForge never read; the next
   activation keeps such a changed copy in `kiln/backups/` and says so in its notes.
4. To run your installed ShroudForge instead of Kiln's copy, switch on **Settings → Kiln (kiln.json) → ShroudForge mods
   → "Use my installed ShroudForge"** in the launcher (in the file: `"shroudforge": {"useInstalled": true}`), then
   restart the game. If your copy is missing or broken, Kiln uses its own and says so in `kiln.log`.
5. Start the game or the server through Kiln. `kiln/logs/kiln.log` names the runtime that runs
   (`ShroudForge runtime: bundled 1.8.2 ...` or `installed ...`) and shows ShroudForge's log as `[sf] ...` lines, with
   ShroudForge's own errors and warnings as kiln.log errors and warnings (0.2.0-dev.29.18; before, every `[sf]` line was
   logged as info, and the support report's count of errors left them out).
   `kiln/state/shroudforge.json` says how ShroudForge ran:
   - `hosted` (with `source` bundled or installed);
   - `self-hosted`: ShroudForge started itself through its own `dbghelp.dll`, next to Kiln;
   - `off`, `not-installed`, or `failed` with a `reason`. The game and Kiln run on in every case.

Notes:
- **Shortcut:** when Kiln hosts SF without a running Modloader helper, SF's menu key (**F9**, `SDL:66`, by default)
  and `shroudforge.ui.toggle_modloader()` toggle Kiln's ShroudForge page. Remap `shroudforge.menu` in Kiln's **Keys**
  tab. A supported configured keyboard chord is used initially; an explicitly empty, mouse-only, Meta or unsupported
  chord gets no Kiln default binding, not a surprise F9. The **Mods** entry remains available.
- **Installed / self-hosted SF:** an installed `shroudforge/shroudforge.exe` still supplies SF's own Modloader and
  World Editor windows, respecting SF's module switches. Kiln does not consume the real helper's toggle event.
  If that hosted helper exits, Kiln takes over the menu shortcut. Self-hosted SF retains its own shortcut behavior.
  The bundled runtime does not include the World Editor window or Debug Console.
- **Mod shortcuts:** ShroudForge mods with keyboard or mouse shortcuts (a `keybind` setting, read through
  `shroudforge.input`) get their key state from Kiln in the game: Kiln passes the game window's own key presses to
  the bundled runtime, so no separate ShroudForge installation is needed for them. `kiln.log` says where the key
  state comes from (`ShroudForge mod shortcuts: key state from Kiln: ...`), and so does `kiln/state/shroudforge.json`
  (`keys`). This has been checked with ShroudForge's real runtime in a test without the game, not yet in a game
  client. Shortcuts react only while the game window has the keyboard (as with ShroudForge itself); AltGr counts as
  right Alt. To record a new shortcut, type it in the setting (for example `Ctrl+SDL:66`) on the Mods page.
  - When you use your installed ShroudForge (an upstream release, which has no such interface), its own
    `shroudforge/shroudforge.exe` supplies the key state, as before. `KILN_SF_KEY_FEED=off` in the launch environment
    goes back to that exe with the bundled runtime too; without an installed ShroudForge the shortcuts then do
    nothing, and `kiln.log` shows `[sf] ... Keyboard shortcuts unavailable`.
  - Mods that read the game's own movement keys, such as SF Unlimited Flight's glider steering, use neither; this
    does not change the open W/S steering report ([shroudforge-compat.md](shroudforge-compat.md#55-held-ws-glider-steering-unresolved-client-check)).
- **Steam Deck / Linux:** when Kiln hosts ShroudForge you need no extra `WINEDLLOVERRIDES` beyond Kiln's own
  (`dinput8=n,b`). Its switches/settings use the game's existing Kiln overlay, so they do not depend on gamescope
  presenting a separate WebView window. Actual Deck rendering and controller navigation still need client testing.
  - If your launch options still have `dbghelp=n,b` and `winmm=n,b` from a ShroudForge installation, ShroudForge's own
    loader starts itself and Kiln stays out of its way. ShroudForge 1.7.9's own loader cannot write startup mods (the
    ones that change game data) into the game files under Wine or Proton: its log says `pregame phase failed: ...
    (os error 5)` and it marks those mods as failed, at every start. The ShroudForge that comes with Kiln does not have
    this fault. Take `dbghelp=n,b` and `winmm=n,b` out of the launch options and keep `dinput8=n,b`: Kiln then runs the
    ShroudForge mods of your profile itself. From 0.2.0-dev.27 the launcher says this when it happens: on the Deck's Home, in the
    engine list (Mods > Engines) and in the support report ([shroudforge-compat.md](shroudforge-compat.md#57-shroudforges-own-loader-under-wine-and-proton)).
- **One startup mod that fails no longer costs the others** (0.2.0-dev.29.18). ShroudForge writes its startup mods
  into the game data in one pass before the game starts. When that pass fails in one mod's own code (its own check,
  say, because another mod changed the same game data), the ShroudForge that comes with Kiln puts the game data back and
  runs the pass once more without that mod (and without the mods that need it): the other mods load. kiln.log has the
  `[sf]` line `ShroudForge: <mod> failed in the pregame pass (<error>); started the game without it, the other N mods
  loaded`, and the launcher's engine list (Mods > Engines), the Deck's Home and the support report warn with the mod's
  name, its error, and to turn it off or look for a clash with another mod. The pass runs again only once; failures that
  are not one mod's (access denied, `os error`, the game's files, the baseline backups) are not retried, and when the
  second pass fails too the game starts without the startup mods, as before. Details:
  [shroudforge-compat.md](shroudforge-compat.md#50-the-fork-frostdev-opsshroudforge-branch-kiln-kiln-submodule-third_partyshroudforge).
- **Mods that change the world's blocks in a game you joined** (Altar Cleanup, for example): only the server, or the
  player hosting, can change the world's blocks, in ShroudForge as with Kiln. Such a mod has to run there; in a game you
  joined it does nothing. Kiln says so once per joined game: a Kiln message over the game ("A ShroudForge mod tried to
  change blocks, but in a joined game only the server or host can. Run that mod there.") and a `kiln.log` line that
  names the mod when its own log line shows which one (0.2.0-dev.31.21). See
  [World edits in multiplayer](#world-edits-in-multiplayer) for mod authors.
- **Updates:** the bundled runtime updates with Kiln. While Kiln hosts your installed copy, ShroudForge does not update
  itself at game start, so its updater cannot replace Kiln's `dinput8.dll`. To update your own ShroudForge, run its
  updater (`shroudforge/shroudforge.exe`) with the game closed. If it puts its own `dinput8.dll` back, reinstall Kiln
  from the launcher; your mods stay.
- **Returning to standalone ShroudForge:** uninstall Kiln with the game closed. If the proxy is still Kiln's, the
  original SF proxy comes back byte-for-byte; installing twice or updating Kiln keeps the first backup. Reinstalling Kiln also recovers missing
  `dbghelp.dll` / `winmm.dll` from older switch-from-ShroudForge receipts, after checking their hashes. A newer helper
  or proxy you installed yourself is kept instead, with the original backup's recovery path in the result.
- **A ShroudForge mod with a `native-plugin.ini`** (Unified Tweaks): ShroudForge's own DLL loader loads the DLL it
  names, so the Mods page lists the mod once, under ShroudForge (0.2.0-dev.29.18; before, also under XHL as "Not
  loaded"). An XHL-Core plugin (an EML mod with that file and no ShroudForge `extended.mod.json` of its own, or only
  the EML switch `"launcher": "EML"`) stays under XHL.
- **Profile copies:** activation never changes switches or settings in a mod folder you installed yourself. It only
  changes Kiln's own copies. Deactivating a profile or uninstalling removes unchanged copies from SF's mods folder.
  Edited settings, extra files, changed code and old receipts without exact settings proof are kept in place; the
  launcher names each retained folder and why. **Those retained mods may still run in standalone SF.** With the game
  closed, review or move the listed folders if you do not want them. Your Library copies and `kiln/` settings stay.
- **Game archives:** uninstall does not blindly copy `.kfc.bak` over the game or delete `.bak.integrity`. These can
  belong to an earlier SF/EML setup. Runtime asset patches and SF's own state/config remain the runtime's responsibility;
  an installer roundtrip is not a claim that every startup asset mod has been reversed. Missing build-profile files
  seeded into SF's runtime folder at startup, plus SF's logs/cache/state, can remain; uninstall does not sweep them.
  Updated kiln-eml leaves SF-owned archive output alone when idle. Before its own archive changes, it invalidates only
  recognized SF prepared-asset cache state (SF's own shapes: an `applied` document of this target, root
  `schemaVersion` 1) under SF's write lock, which it holds until its last archive write, so SF reapplies its asset mods
  on its next start. It never takes SF's startup lease (`<runtime>/startup-assets.lock`). Unknown state, a busy write
  lock, an SF preparation in progress (`preparing`) and SF's own unfinished publication
  (`.<exe>.shroudforge-stage/pending.json`) refuse the handoff; pre-existing stale state is not automatically scrubbed. See
  [EML archive ownership](eml.md#the-run) for the restoration rules and verification limits.
- **Turning ShroudForge off for one start:** set `KILN_SHROUDFORGE=0` in the launch environment, or use play-once
  "without mods". Since 0.2.0-dev.32.25 a "without mods" start also puts back the game data your startup mods wrote,
  when ShroudForge can prove it wrote it in its last startup pass (otherwise the game starts anyway, and kiln.log says
  why), and the next start with mods writes it again. Your mods' own switches and ShroudForge's settings do not change.
- ShroudForge needs a game profile for your game build. The bundled runtime brings the profiles of its release, and a
  Kiln update brings new ones. Your own ShroudForge downloads them with its updates.
- **A game build ShroudForge has no profile for** (after a game update, until a Kiln update brings its profile;
  0.2.0-dev.32.8): Kiln checks before it loads any ShroudForge runtime. When neither Kiln's bundled profiles nor
  ShroudForge's runtime folder (`shroudforge/runtime/profiles/`) has a profile for exactly your game exe (same file
  name, SHA-256, PE timestamp and image size, as ShroudForge selects them), Kiln does not load ShroudForge at all: the
  game starts normally, and ShroudForge's mods are off for this start. Kiln's own mods and the other engines run on.
  `kiln.log` says `ShroudForge mods are off for this start: ShroudForge has no profile for this game build yet
  (enshrouded.exe <sha8>) ...` and lists the profile's ShroudForge mods as skipped; `kiln/state/shroudforge.json` has
  mode `off`, that reason, `gameProfile` (the exe identity and the folders checked) and the skipped mods under `mods`,
  which the launcher's ShroudForge card (Mods > Engines) shows as the last start; the capability row `shroudforge` is
  unavailable (reason `policy`) with the same words. Kiln's unverified-build prompt is not involved: answering
  "Continue" there still starts the game, and ShroudForge stays off until its profile arrives. The check needs the exe's
  SHA-256 from Kiln's core; without it (a test host) ShroudForge starts as before. Why: on such a build ShroudForge's
  runtime ran its whole profile discovery again every two seconds; in 0.2.0-dev.32.6 every client of game build
  27063612 hung at start. Kiln's fork no longer does that (one discovery per start; a result that cannot change is
  final for the session, [shroudforge-compat.md](shroudforge-compat.md)), but an installed upstream ShroudForge still
  does, so the check applies to both runtimes.
- Licences: Kiln is MIT. The bundled `shroudforge-runtime.dll` links kfc-parser and is GPL-3.0. Its licences, notice and
  source pointer are in `kiln/plugins/shroudforge/`, and every Kiln release includes its full source.

## For mod authors

Write your mod for ShroudForge exactly as its documentation says (`mod.json`, `extended.mod.json`, `src/mod.lua`,
`shroudforge.*`, `runtime.*` and the EML `game.*` API). Under Kiln the same runtime runs it, so you need nothing extra.
Things to know:
- `shroudforge.input` keybind queries get their key state from Kiln with the bundled runtime in a game client (see
  "Mod shortcuts" above), and from ShroudForge's own `shroudforge.exe` with an installed upstream ShroudForge. On a
  dedicated server they answer "not held" and "not pressed". Reading the game's own input components through
  `runtime.ecs` does not depend on either.
- Kiln's own services may change the same game data your mod changes (for example game settings). The last write wins.
  Use `runtime.overrides` so ShroudForge restores your changes when your mod is switched off.
- ShroudForge compares the game's code with the game's exe file before it offers some functions, such as
  `runtime.world.entity.spawn`. Since 0.2.0-dev.32.19 Kiln tells the bundled runtime which changes to the game's code
  are Kiln's own (its hooks for Kiln mods, and its stack and level guards), and ShroudForge accepts them as the original
  code, so they no longer keep such a function "not ready". A Kiln mod's own code patches through `kiln.hooks` (raw
  patches and gate patches) count as Kiln's changes and are passed to ShroudForge too. Changes that other mods' DLLs make
  to the game's code are still judged by ShroudForge as before.
- The Kiln Launcher and in-game Mods panel read your `extended.mod.json` metadata: label, description, control,
  min/max/step, text lengths, typed options, groups, `enabledWhen` and `applyAt` / `restartRequired`. Declare them fully.
  Kiln accepts whatever ShroudForge's own schema accepts (its 1.7.9 schema and every 1.8 snapshot), and refuses what
  ShroudForge refuses when it reads your package: a setting field the schema does not list (ShroudForge checks
  `extended.mod.json` against its schema; only unknown top-level fields are let through), a `control` outside its list,
  a non-text `applyAt`, a non-boolean `restartRequired` or `assetPreparation`. An option's label can be 1 to 120
  characters of text or, since ShroudForge 1.8, `{ "label": "Twigs", "group": "Materials" }` with nothing else in it
  (group 1 to 60 characters). The in-game panel draws a
  list's groups as headings over its checkboxes (ShroudForge's own Modloader shows them as tabs), and a single choice
  shows "Materials: Twigs" in its combo; the launcher's form gets the group as `x-kiln-enum-groups`. `applyAt` is
  optional: without it, a setting applies at a restart (live when `restartRequired` is false), as in ShroudForge. Kiln's
  panel does not use `presets`, `inputReservations`, tab groups (`tab: true`) or `assetPreparation`. It reads past
  them, leaves them as they are in the file, and notes them once in kiln.log. When Kiln does refuse a setting, the
  message names the field and what ShroudForge expects, for example
  `ShroudForge would refuse setting priorityPick: option "x"'s group must be text`.
  Package files must be strict JSON (no comments, trailing commas or byte order mark). A present extension requires
  numeric `schemaVersion: 1` and boolean `enabled`; an absent legacy EML extension is created with both. Kiln refuses
  malformed existing headers rather than silently adding a switch. `mod.json` needs a strict three-part version
  (`1.0.0`, optionally a prerelease or build suffix, not both). Conditions must name an existing non-list controller,
  match its type and options, and have no cycles: integer `5` cannot use `equals: 5.0`, though a fractional controller
  without options can use `equals: 5`. These refusals leave the package bytes unchanged; older Library packages may
  need a corrected release from the author before they can be used with SF. Edits splice only the changed value,
  preserving unrelated text and layout. A fractional setting keeps its fraction (`2.0`),
  as ShroudForge types a setting (and a list, by its first member) by the number it reads; a file in which an earlier
  Kiln wrote a whole value without it (`[2, 1.5]` next to option keys such as `"1.5"`, which ShroudForge refuses) is
  read as the fractional setting and repaired by the next change. The in-game panel uses checkboxes, sliders,
  numeric/text/multiline fields and choice lists; radio/segmented use a combo, colors use text. Keybind settings use
  editable canonical SDL strings, not press-to-capture (for example `Ctrl+SDL:66|Mouse:4`, empty to disable).
  Numeric and yes/no choice lists must keep at least one selection: ShroudForge infers the option type from the first
  member, so clearing one would turn its choices into text. Text choice lists may be empty.
  SF's SDL backend additionally checks keyboard availability. Group action buttons write SF's public UI action requests;
  the mod must be active and register `shroudforge.ui.on_action` to handle them. The panel does not promise execution.
- To write a Kiln (C#) mod instead, see the coverage table in [shroudforge-compat.md](shroudforge-compat.md#8-api-coverage)
  for Kiln's equivalent of each ShroudForge function.

### World edits in multiplayer

A game that joined a server has a read-only world: the server's world (a dedicated server's, or the hosting player's)
is the one that changes, and the game sends the change to every player. ShroudForge works this way, and so does Kiln.
In a joined game:
- `runtime.world.context_kind()` is `client-read-only`;
- `runtime.world.voxel.get_grid_spec("voxel")` answers `nil, "original registered voxel grid contract is unavailable"`
  (ShroudForge 1.8.1's own answer; it is not a wait: the grid never comes in a joined game);
- `runtime.world.voxel.write` is not available, and a call answers `false, "voxel write was rejected before changing
  the world"` (outcome 1, nothing changed).

These answers are ShroudForge's own and Kiln leaves them as they are. What Kiln adds (0.2.0-dev.31.21): the first
time in a joined game that a mod logs one of them (Kiln reads ShroudForge's log), or that Kiln's voxel writer refuses
its write, `kiln.log` has one line naming the mod (from the mod's own ShroudForge log line of it; unnamed when none
follows) and why, and the player sees one Kiln message. It says so once per joined game, however often the mod
retries. A mod that gets the grid answer and never logs it is told only when it writes; a mod that only reads the grid
in a joined game, or changes blocks through its server half and also logs the grid answer, is told the same.

In kiln mode (Kiln's interpreter for ShroudForge mods, [shroudforge-kiln-mode.md](shroudforge-kiln-mode.md)) there is
no voxel write yet, hosted or joined; its `get_grid_spec` gives a joined game ShroudForge's same answer, without the
Kiln message.

The way to change the world from a joined game is ShroudForge's own, and it is the mod's to write: the same mod on both
sides, the joined game asks, the server checks and changes the world.
1. Install the mod on the server too (`"targets": ["client", "server"]` in `extended.mod.json`).
2. In the joined game, find the server: `runtime.network.status().session_host_steam_id` (the game it joined, a
   dedicated server or a player's game), else `remote_dedicated_server_steam_id` (a dedicated server that runs
   ShroudForge names itself to its players a few seconds after they join).
3. Send the request to the same mod there: `runtime.network.send_mod(server_id, "<your mod id>", payload)`. `true` means
   Steam took the message, not that it arrived.
4. On the server, in `on_update`: `runtime.network.receive_mod()` gives each message with its sender's
   `peer_steam_id`. Check the sender before you change anything: `runtime.network.player_permissions(peer_steam_id)`
   gives the permissions the player logged in with (`CanEditWorld`, `CanEditBase`, ...). A dedicated server only takes
   messages from players Enshrouded authenticated, and ShroudForge's `allowedClientSteamIds` setting narrows that.
5. Make the change on the server (`runtime.world.voxel.write` works there) and answer with `send_mod` back to the peer.
ShroudForge's own World Editor works this way (`mods/world-editor/src/p2p.lua` in ShroudForge's source).

Under Kiln's hosted ShroudForge (bundled or installed; kiln mode aside), both sides run ShroudForge's own runtime and
its own Steam transport; Kiln adds nothing between them. What
has been checked: ShroudForge's network service starts under Kiln in a game client (`[network] Network service is
ready ... role=client`, netjunk's report from a client joined to a dedicated server, Kiln 0.2.0-dev.31.19) and on a Kiln
dedicated server (a Linux lab server, 0.2.0-dev.31.19: role `server`, `available`, the server's Steam ID, and
`send_mod`, `receive_mod`, `connected_peers` and `player_permissions` answering, with no player joined). A message from a joined game to a Kiln
dedicated server has not been seen yet: that needs a real game client. Kiln's repository has a test mod for it,
`mods/tests/sf-net-probe` (`kiln-sf-net-probe`, MIT): install it on the server and in the game, join, and both sides
log `net-probe:` lines in kiln.log (the joined game a `send ping N` every 10 s; the server `got ping N from <id> (...):
permissions ...` and its answer; the joined game `got pong for ping N`). It sends only to the server it finds (the game
it joined, a server on this PC, or the one ShroudForge's Network setting names) and answers those who message it.
