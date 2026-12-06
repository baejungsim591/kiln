# EMF mods on Kiln (kiln-emf)

Kiln loads unmodified mods for **EMF** (Enshrouded Modding Framework, MIT; API versions through EMF 0.6.22 / v49)
through the plugin `kiln/plugins/kiln-emf.dll`. It supplies an `EmfApi` v49 table built on Kiln's services:
of 144 C slots, the counts including enemy-order damage remain 103 full, 38 partial, and 3 that
answer "not available on Kiln yet" ([what that means for a mod](#mods-built-for-emf-063-to-0622)). v41, v42, v45 and
v48/v49 (EMF 0.6.10, 0.6.11, 0.6.14, 0.6.20 and 0.6.22) added no function. API coverage is not a guarantee for every mod
pairing or player-facing feature. Every function and its evidence: [emf-parity.md](emf-parity.md). You keep your EMF
DLL mods and EMF's Lua mods; you do not need EMF's own `dinput8.dll` or `emf_core.dll`.

Evidence, design and the mapping of each function: [docs/re/emf-compat.md](../re/emf-compat.md).

## Install a mod

1. Install Kiln as usual. `tools/deploy-server.sh` copies `kiln-emf.dll` to `kiln/plugins/`.
2. Put the mod where EMF would put it: a folder `<game>/emf/mods/<id>/` with its `mod.json` and DLL, or a single
   `<game>/emf/mods/<name>.dll`. For versions without the bundled host, EMF Lua mods also need the `lua` mod.
   With the Kiln Launcher, a profile's `emf` entries are loaded too (`kiln.profile`). The `emf/mods` folder still
   counts while the profile has EMF drop-ins on, which is the default.
   EMF's Lua mods can be added in the launcher too, one folder or EMF's whole zip (its Lua mods are in
   `game/emf/mods/`; its `examples/lua/` and `template_lua/` are left out, as EMF does not install them). EMF's `lua`
   mod finds a Lua mod only by its folder in `emf/mods`, so activation copies each enabled one to
   `<game>/emf/mods/<id>/` with Kiln's marker, with or without EMF's own loader, and the profile names that copy (a
   folder of the same mod you put there yourself is used as it is). EMF's DLL mods still run from the Library.
   Kiln bundles EMF's unmodified Lua 1.43.0 host from EMF 0.6.23, built for the game's 2026-12-02 update (EMF
   0.6.22's host refuses `world:get`/`world:template` there: "has N bytes in the game"). `kiln-emf` uses it when an
   enabled Lua script needs a host and no `lua` mod was selected by the profile or allowed drop-ins.
   An explicit Lua install or disable wins, and `Play without mods` does not run the host. Kiln hosts the mods
   itself, without chaining EMF's loader.
   For a different host version, add the built `game/emf/mods/lua` folder with both `lua.dll` and
   `mod.json`, not the DLL alone (which Kiln sees as `0.0.0`).
3. Switch it on. Most shipped EMF mods start switched off in `emf/mods` (a profile entry is switched in the launcher). Edit
   `<configDir>/emf/<id>.ini`:
   ```ini
   [big_stacks]
   enabled=1
   multiplier=4
   max=9999
   ```
   `configDir` is `<game>/kiln/config`, or the active profile's `configDir`. kiln-emf creates the file at the first
   start, with every setting at its `mod.json` default. If EMF ran in this folder before, the first start takes the
   values from EMF's own `<game>/emf/config/<id>.ini`. For a profile entry, only the other settings are imported:
   the game-wide mirror's `enabled` switch is not that profile's own choice. Kiln reads EMF's file as UTF-8, or as
   the UTF-16 EMF saves once a value is not plain ASCII; Kiln's own files stay UTF-8.
   A mod in `<game>/emf/mods` (not a profile entry) that was switched in EMF's own loader since Kiln last wrote its
   file: at the next Kiln start, `enabled` is taken from EMF's `<game>/emf/config/<id>.ini` once, when that file is
   newer than Kiln's and was written by EMF (Windows' `\r\n` line ends or UTF-16, which Kiln never writes). Only a valid
   boolean switch is imported. Kiln saves `kiln_imported_switch=1` alongside that switch in its own ini, so later EMF
   changes cannot import again, even after a restart. The other settings keep Kiln's values.
4. Start the server or the game. `kiln/logs/kiln.log` has one line per mod. Each mod logs under `[emf:<id>]`, for
   example `[emf:big_stacks] big_stacks 1.0.0 (big_stacks\, legacy): loaded in 1.4 ms`. Every mod's status is also in
   `kiln/state/emf.json`.

### Settings
- **Where values live:** `<configDir>/emf/<id>.ini` holds them, in section `[<id>]`. `enabled=0/1` is the mod's
  switch and applies at the next start. The other keys are the mod's settings.
- **The mirror:** kiln-emf copies the section to `<game>/emf/config/<id>.ini`, the file EMF uses. Shipped mods read
  their switch and values there directly (big_stacks, sleep, herald, clock). Edit the Kiln file, not the mirror: the
  mirror is rewritten at each start.
- **Validation:** values are checked as EMF checks them. Out of range is clamped when read from the file and refused
  when set by a command. A choice is stored as its index, a select as the option's value, and a colour as `#rrggbb`.
- **Schema for the launcher:** `<configDir>/.schema/emf/<id>.json` describes the settings (no values), as
  `docs/kiln/launcher/contracts.md` 5.5 defines.
- **Changing values while the game runs:** use the commands `emf.set <mod> <key> <value>` and
  `emf.settings <mod>` (below). A mod that marks a setting `live` sees the change at once.

### Which mods load
- **Switch:** `enabled` in the ini decides. Without a value, `mod.json`'s `"enabled"` decides (default on) for a mod
  in `emf/mods`. A profile entry is switched by the launcher: with `enabled: false` it is always off, and without an
  ini value it is on even when its `mod.json` says `"enabled": false`. kiln-emf never writes `enabled=0` into a profile
  entry's ini for it (older builds did at the first start, so the mod stayed off after the launcher switched it on;
  such a file needs `enabled=1`).
- **API version:** `"emf": N` above 49 is refused ("needs EMF API vN"). Older API prefixes are accepted; individual mods remain subject to the compatibility limits below.
- **Side:** `"side": "client"` mods do nothing on a dedicated server, so the server skips them (clock). Everything
  else loads everywhere, as in EMF.
- **Dependencies:** `depends` / `dependencies` take EMF's version ranges (`^1.2`, `~1.2`, `>=1.0 <2`, `1.2.x`,
  `1.2 - 2`, `||`). A mod whose required dependency is missing, off, too old or failed does not load, and the log
  says why. Mods load in dependency order, then by folder name. Since 0.2.0-dev.30.2 the launcher says so before Play,
  from the mod.json, with kiln-emf's own rules (`crates/kiln-manage/src/emf_deps.rs`, the profile preview's `emf`): the
  mod's row reads "Needs EMF's lua mod >=1.36, which isn't installed." For EMF's own mods (its `lua` mod and the nine
  Lua mods of its download) it adds that they come with EMF's release zip, to add with Add mods, and links EMF's page
  (github.com/matenm/emf-enshrouded); for another mod it opens the https link the dependency entry gives (`"url"`, which
  EMF ignores), if any; "Get EMF" always opens EMF's page. After a start, a mod kiln-emf rejected or failed
  (`kiln/state/emf.json` of that run) says so on its row when the preview has nothing to add, except for a reason the
  preview judges again and no longer finds (a dependency not installed, switched off in the profile, or out of range).
  EMF's ini switch, the EMF API version and a dependency that did not load are not part of the check, so their
  reasons stay. The check also runs when EMF's loader files are present: Kiln, not that loader, hosts the mods.
- **Script mods:** a `mod.json` with `"main"` instead of `"dll"` is a script mod. The `lua` mod runs it (status
  `script`).
- **Faults:** a mod whose `emf_mod_load` returns false or faults is marked `failed`. Its DLL stays loaded: Kiln never
  unloads an EMF mod.
- **Switching on in the launcher:** when a profile's EMF entry goes from off to on, or is added switched on (the profile
  page, Add mods, Found's "Add it", a mod pack: every one saves the profile), the launcher also sets `enabled=1` in that
  profile's `config/emf/<id>.ini` (`<id>`: the mod.json's) if kiln-emf would read its `enabled` there as off. Only that
  value changes; comments, other keys and sections, line endings and a byte order mark stay. No file: nothing is written
  (kiln-emf seeds `enabled=1` for a profile entry). Switching off writes nothing, and a save that leaves an entry on
  leaves its ini alone. The latest switch wins: an `enabled=0` the player set in the ini is replaced when they switch the
  entry on. A linked or junctioned folder or file is left as it is (the launcher's log says so). In game, a mod that is on
  in the profile but off by its ini says so on its row (Mods > EMF) and names the file.
  (`crates/kiln-manage/src/emf_content.rs` `switched_on`.)
- **Switching in game** (since 0.2.0-dev.32.24): EMF's console and its Mods tab are EMF's own and do not run under Kiln.
  The Kiln menu's Mods page (Insert) has an **Enable mod** / **Disable mod** button for each EMF mod. It sets `enabled`
  in `<configDir>/emf/<id>.ini` for the next start, with the reading rules above. Only that value changes: a missing
  key goes under the section header, a missing section at the end, and a missing file is made with the section. Links,
  junctions, UTF-16 and files over 1 MB are refused. For a UTF-16 ini, use `emf.set <mod> enabled 0|1` instead. A drop-in
  and a profile entry that is on can be switched. A profile entry switched off in the launcher stays off, so its button
  is disabled and points to the launcher's Profiles page. Switching off a mod others need (`lua`) names the mods that
  stop with it. The menu and kiln-emf share a persistent `<ini>.lock` sidecar across each read/edit/rename. A busy file
  waits up to two seconds, then the pane says "Not saved"; kiln-emf logs a failed save and retries on its next save.
  Unrelated native settings saves preserve the latest file switch, even after an earlier `emf.set <mod> enabled`:
  only an explicit switch operation overrides it. (`managed/services/Kiln.Ui/EmfSwitch.cs`.)

<a id="mods-built-for-emf-063-to-0611"></a>

<a id="mods-built-for-emf-063-to-0614"></a>

<a id="mods-built-for-emf-063-to-0619"></a>

<a id="mods-built-for-emf-063-to-0620"></a>

### Mods built for EMF 0.6.3 to 0.6.22
A mod built with EMF's SDK does not start on a host whose table is smaller than the one it was built with. Kiln
served EMF 0.6.0's table until 0.2.0-dev.26, so every EMF DLL built since 0.6.3 stayed off ("this mod was built for
EMF API v40; the core is v27"), and with EMF's `lua` mod every Lua mod of a current EMF. Since 0.2.0-dev.27 the table
is EMF 0.6.8's and they start.

EMF 0.6.10 (API v41) and 0.6.11 (v42) only raised the version: v41 gave move orders `stuck_seconds` and the flag
`EMF_MOVE_PEACEFUL_ALL`, v42 gave path results the door each point goes through (`EmfPathResult.doors`); the table
stayed 1088 bytes. Since 0.2.0-dev.28 kiln-emf says version 42, so a mod whose `mod.json` says `"emf": 41` or `42`
loads instead of being refused ("needs EMF API v42; kiln-emf provides v40"), and `emf::has_v41()` and `has_v42()`
answer true. Since 0.2.0-dev.31.13 `enemy_move` is carried and reads `stuck_seconds` when a 136-byte order has it (a
128-byte order gets the 15 s default); `EMF_MOVE_PEACEFUL(_ALL)` now clears matching fights synchronously through the native calm service.
`path_find` carries creature profiles, Guard, jump/door/swim options, used values and per-point doors ([path parity](emf-parity.md#v28-to-v40-emf-063-to-068)).

EMF 0.6.13 (API v43) and 0.6.14 (v44 to v46) grew the table to 1144 bytes: the game's own permissions of a player
(`player_permissions`), breaking player-built blocks (`break_blocks`, `block_at`, `find_wall`; v45 spares the world's
own ruins) and villager moves (`villager_move`, `villager_move_cancel`, `villager_moving`). A mod built with EMF
0.6.14's SDK, among them EMF's `lua` mod 1.39 (and with it every Lua mod), Night Raids 1.2 and Villager Jobs 1.5.2,
stayed off on Kiln's 1088-byte table ("this mod was built for EMF API v46; the core is v42: update EMF (the mod stays
off)"). kiln-emf serves that prefix, so that check lets them start (not yet run on Kiln), and a `mod.json`
that says `"emf": 43` to `46` loads. The
block queries and queued sphere/column breaking now translate onto `kiln.build` (since 0.2.0-dev.30.6).
Villager moves now use typed native motion and owner-scoped GoTo commands, including cancellation and HOLD,
without forcing wakeups or replacing the sleep/talk routine. `player_permissions` (Lua `world:permissions`) reads
`kiln.players` since 0.2.0-dev.32.17: Villager Jobs' "who may give jobs" check gets the game's admin bit, one server
step old at most ([parity](emf-parity.md#v43-to-v46-emf-0613-to-0614)). Night Raids can query
building walls and player-placed terrain through the adapter; its real gameplay needs the check below.

EMF 0.6.19 (API v47) appends `find_wall_ex` and `spawn_facing` (1160 bytes). The whole table is served so the SDK's
size/version check accepts Lua 1.40, Night Raids 1.3.0 and Beastmaster 1.19.0, which otherwise report "built for EMF
API v47; the core is v46". Their gameplay has not been checked. `spawn_facing` forwards yaw and extra components
through `kiln.spawn` at creation, not a later teleport. `block_at` returns cell facts including natural/player/unknown
provenance and raw material hardness/health;
`find_wall_ex(..., EMF_FIND_TERRAIN)` includes only player-placed terrain. Breaks never remove natural/unknown terrain,
even with `EMF_BREAK_WORLD`. Damage uses native building cracks and caller-configured terrain health ×250 / 20-second
healing. In the 0.2.0-dev.32.23 native-service pass, `EMF_BREAK_DROPS` uses reflected material yields and owned item pickups,
with fractional volume carried per package/server session. Missing drop prerequisites still refuse the entire request
before mutation. Pickup failures preserve actual delivery/removal counts and fail only that request, not future breaks.
Column pickups appear at each sphere centre rather than EMF's request midpoint; this and exact-cell differences keep
`break_blocks` partial.
Since 0.2.0-dev.31.13 `EMF_MARKER_BAR` used ten text cells; 0.2.0-dev.32.23 draws a graphical world-label bar (below). Kiln clears exactly selected cells, unlike EMF's possible isolated-terrain
cleanup just outside the box. Ruin protection still shrinks building spheres as EMF does; terrain keeps the original
radius and its own natural/unknown-cell protection. Spheres crossing a grid edge skip only the outside cells;
wholly outside or unloaded spheres are successful no-ops. A non-fault refusal fails only that request, not later
requests in the step. This follows EMF 0.6.19 `src/core/block_glue.cpp:447-535` (unreadable cells/spheres) and
`src/core/block_service.cpp:83-105` (only a kernel fault fails the remaining batch). A full terrain damage map reports
`EMF_BREAK_FAILED` for that request without disabling later breaks; earlier successful hits/removals remain counted. See
[the v47 table](emf-parity.md#v47-emf-0619).

EMF 0.6.20 (API v48) only raised the version: the table stays 1160 bytes. Path queries gained `as_entity` (plan the
path as a given creature walks, `EmfPathQuery` 52 to 56 bytes) and results the values the search planned with
(`EmfPathResult.moves`, `jump_up`, `jump_down`, `width`, `height`; 32 to 48 bytes); EMF's `lua` mod 1.41 gives them as
`emf.path_find`'s option `as` and `result.used`. Since 0.2.0-dev.30.8 kiln-emf says version 48, so a `mod.json` that
says `"emf": 48` loads and `emf::has_v48()` answers true; mods built with EMF 0.6.19's and 0.6.20's SDK both start (the
table size is the same). `path_find` carries used values, creature `as_entity`, calm/Guard state and jump/door/swim options through
the extended native service. Lua options are traced onto those C slots; the upstream Lua DLL was not executed.
Both hosts create the game query in a world program. `path_find` remains partial: Kiln checks the realm grid and anchor at admission and does not impose EMF’s 32-open/eight-creates-per-step limits.
See [the v48 section](emf-parity.md#v48-emf-0620).

EMF 0.6.22 (API v49, Lua host 1.43) adds **no C function slots**: the table remains 1160 bytes. The adapter
admits manifest requirements through `"emf": 49`; version 50 and later remain refused. All v48 slots and prefix
layouts are preserved. `has_v49()` now reports the contract version, **not path or movement availability**.
`EmfPathQuery.as_state` adds calm/Guard planning (56 to 60 bytes); `EMF_MOVE_CLEAR` requests wall-clear arrival.
Creature calm/Guard path planning remains unavailable: `as_entity` is refused with a reason, 0 and no callback;
ordinary walking queries are carried. Unknown states and Guard without a creature are also refused.
`enemy_move` now carries `EMF_MOVE_CLEAR` through `kiln.build.find_wall`: arrival requires a successfully read,
building-block-clear line 1 m above both feet positions. A blocked or unreadable line does not count as arrival;
without the wall-query service the order is refused before points are read.
Unknown states and flags are also no-action refusals, never downgraded to calm planning or movement without the flag.
This does not enable Kiln-native path/orders hooks or establish gameplay parity for EMF 0.6.22's mods.

Lua 1.42 adds `emf.offer(..., {sequence = "chest"})`; its C value (`EMF_SEQUENCE_CHEST`) already passes unchanged
through the existing offer component queue. Host tests verify the sequence bytes, **not opening a chest in game**.
Lua 1.43 parses `state = "calm"/"guard"` (requires `as`) and `clear = true`; creature-profile path calls still
receive the unavailable answer (`nil`); `clear = true` uses the carried enemy-move wall check. Neither upstream Lua DLL has been executed for this change.
EMF's new `keys` conflict listing and key-setting `"shared": true` are upstream diagnostic/UI features, not new
adapter API functions; kiln-emf does not provide that listing and ignores `shared`. When EMF's own loader runs,
0.6.22 leaves EML content building to Kiln if `<game>/kiln/kiln.json` exists. kiln-emf remains separate from that
content loader; since 0.2.0-dev.32.23 Kiln never chains EMF's loader, and kiln-emf always hosts EMF mods.

Exact source/header identities, ABI layouts, loader differences and audit limits are recorded in the
[pinned v49 audit](../re/emf-compat.md#pinned-emf-0622-v49-audit-issue-141); the [v49 parity section](emf-parity.md#v49-emf-0622)
distinguishes admission from implemented features.

Kiln does not carry every function EMF added since. Carried: plain chat lines under each recipient's own name
(`chat_tell`, `chat_broadcast`, and flags 0 of `chat_tell_ex` / `chat_broadcast_ex`), and nameless notices with
`EMF_CHAT_SYSTEM` (Lua `{system = true}`). The local host gets a notification for either mode, as under EMF.
Queued lines keep their mode, mod owner and world/session. Host tests cover these paths, not live rendering;
[remaining chat differences](emf-parity.md#c-api) keep all four slots partial. Also carried: `world_to_screen` and,
since 0.2.0-dev.30.3, hit observers (`on_hit`, Lua `emf.on_hit`: every hit the server applies to a creature, player
or placed object arrives after the server's step, as on EMF). The 0.2.0-dev.32.23 native pass adds actual environment-program
health decreases (fall, shroud, cold, drowning), also delivered after the step. Missing wraps, managed-held falls
released later outside their program and unknown fog provenance remain explicit [differences](emf-parity.md#hits-on-kiln-v31). Since 0.2.0-dev.31.13 also:
- buffs (`buff_types`, `buff_type`, `buff_text`, `buffs_of`, `buff_apply`, `buff_remove`, `on_buff`; Lua `emf.buffs`,
  `emf.apply_buff`, `emf.remove_buff` and the rest): giving and removing run the game's own buff natives, so the
  effect, the HUD icon and saving are the game's. The 0.2.0-dev.32.23 item-aware native request connects a catalog ItemId
  without consuming inventory. `buff_apply` remains partial for source-stat-copy differences; real food effects and
  timing have not been observed in this lane;
- `player_view` (the local player's position, heading and camera direction);
- markers (`marker_set` ... `marker_unsend`, Lua `emf.marker` ... `emf.unsend_marker`, and v47's bar) on Kiln's own
  marker service: a world label, Kiln's compass strip for the edge arrow, and the game's map with one of its icons;
  the mapping and what differs are in [emf-parity.md](emf-parity.md#markers-on-kiln-v33-and-v47s-bar);
- enemy orders and move orders (`enemy_order` ... `enemy_moving`) on `kiln.creature_control` leases: the game's own AI
  attacks or walks; peaceful move flags use synchronous player-only/all-target calm. Since 0.2.0-dev.32.23 an order's
  positive `damage` adds that bonus to every hit on its target through kiln-emf's shared entity-hit rules; 0 adds no
  rule. Cancel, replacement, timeout, death/despawn, world stop and mod disable/unload remove the rule. A full shared
  rule pool or unavailable native seam refuses the request without replacing the old order. Lease timing and AI-state
  differences keep `enemy_order` partial ([parity](emf-parity.md#v28-to-v40-emf-063-to-068)); host tests only.
- `path_find`/`path_cancel` on extended `kiln.queries`: creature calm/Guard, jumps/doors/swim, used plan and door IDs;
  results at server Post, with the native admission differences documented in parity. Former
  native request quotas are gone; EMF's output formatting and caller-selected timeout remain.
- `villager_move`/cancel/moving, including HOLD and quiet hold endings, on typed native NPC motion/GoTo/drop.
  These are host-tested adapters, not a live route, villager or Lua gameplay check.

In 0.2.0-dev.32.23, map clicks and cursor queries, fog sampling and the game's map-marker list now
use Kiln's native services. `marker_types` now lists the types observed in this world, not the entire icon catalog
(and gives 0 on the dedicated server). Both enumerators use native v3 entity identity to omit entity-less rows,
matching EMF's filter. 0.2.0-dev.32.23 adds local world-marker pictures, a distance line, shape glyphs and a native graphical bar (also carried by sent markers on schema-3 peers). Minimap drawing is still unavailable.
The cursor reads the current OS pointer but needs the game window in front and a map frame at most 120 ms old. EMF can also read an unfocused map and accepts a map observation up to 250 ms old. Fog uses the exact unrounded width on 0.2.0-dev.32.23. See the differences and host-test evidence in
[emf-parity.md](emf-parity.md#v28-to-v40-emf-063-to-068). This is not a client gameplay check.

0.2.0-dev.32.23 service-backed additions: character names (`player_character_name`, Lua `world:character_name`)
from the game's custom strings, and checked static-prop removal (`remove_building`, Lua `emf.remove_building`), including
inventory/drop refunds and forced contents drops that keep gear level and rarity. Host tests cover the adapters and
native readers; no game check has run. [Exact differences and service requirements](emf-parity.md#v28-to-v40-emf-063-to-068).

0.2.0-dev.32.23 native-service pass: entity `on_hit_before` and hit rules now run inline through the multicast native combat
service, without replacing managed combat events. Directional door state, queued open/close and persisted locks are also carried through native queries.
Door sidecar startup/matching differences keep the three slots partial. Environment **before-hit rules** are still refused; environment observations are carried. See the
[worker contract and enemy-order damage integration](emf-parity.md#hits-on-kiln-v31). Host tests only.

Not yet: `canvas_set` and `canvas_draw` (`ground_at` is carried since 0.2.0-dev.32.24, partial: the shroud there is
answered unknown). A mod that calls one of those gets
EMF's documented "not available" answer, as on a game build EMF does not know: the rest of the mod runs. `kiln.log`
says once per mod and function `emf: <mod> called <fn>, not supported (not available on Kiln yet)`, and
`kiln/state/emf.json` lists the calls under `unsupported`. A loaded mod's `reason` and its Mods-page row
also name unavailable functions it called. This warning does not mark the whole mod failed or stop its other features.

What that means for EMF's own mods of 0.6.8, read from their source (not seen with a player):
- **minimap** still draws nothing: `emf.canvas` is not carried. 0.2.0-dev.32.23 carries fog sampling and the
  game-marker list (with the parity differences above); `emf.player_view` is carried since 0.2.0-dev.31.13.
- **Beastmaster** (1.22.0): since 0.2.0-dev.31.13 it runs fully on Kiln alone, without EMF (read from its source; not
  yet seen with a player):
  - Taming: a tamed beast loses its debuffs (`emf.buffs` lists them, `emf.remove_buff` takes each one off through
    the game's own removeBuff, so a player's bleed no longer kills the wolf once its guard ends).
  - `beastmaster.spawn` puts the beast 5 m in the camera's direction (`emf.player_view`; on the host's console thread
    from the server world's copy of the host's player).
  - Markers (`/beastmaster markers on`, `/beastmaster stable_markers on`): each beast you have out gets its name and
    its health over its head (a native graphical bar in 0.2.0-dev.32.23; ten text cells on older Kiln), following it, on Kiln's compass strip (direction and
    distance) and on the map as one of the game's pin icons; the stables show on the map, and within 200 m in the
    world. Players who joined need Kiln 0.2.0-dev.31.12 or later on their own game (not EMF; Beastmaster there is
    not needed); a player without Kiln sees none.
  - `emf.enemy_order(world, beast, target, {seconds = ..., allies = true})` (grounds.lua: a beast at a Training
    Grounds attacks the dummy's invisible target, renewed every few seconds) answers the order's id: kiln-emf takes a
    `kiln.creature_control` combat lease on the beast, holds the target as its pick through `kiln.creatures` and
    sends the game's threat, so the beast goes for it; `emf.enemy_order_cancel` (grounds.lua, home.lua: the scene
    ends, the player pets it) ends it at once and gives the lease back. Before, every call answered `nil` and the
    beast sniffed about instead.
  - `emf.enemy_moving(world, beast)` (home.lua, pack.lua) answers another mod's move on the beast (its id, else
    `nil`), so Beastmaster does not turn, settle, leash or send back a beast that another EMF mod walks somewhere.
  - Orders and moves are server-side, as on EMF: a host or a dedicated server. A beast another Kiln mod controls
    (a Kiln pet's follow lease) cannot be moved by an EMF mod: the move answers `nil` and "creature control: Busy:
    ...". Orders with `damage` now carry a per-hit bonus (0 adds no rule); see the remaining order/move differences in
    [emf-parity.md](emf-parity.md#v28-to-v40-emf-063-to-068).
- **teleports**: 0.2.0-dev.32.23 carries its map-action registration and Shift-left hold through `kiln.map.actions`
  and Kiln.Map (the player also needs this Kiln bridge, not EMF alone). Since 0.2.0-dev.32.24 `ground_at` finds the
  ground (and a lake's surface) under the spot, so "Teleport here" and `/tp.mark` land instead of stopping at "the
  ground cannot be read here". The shroud there is answered unknown: by its source, Teleports' own check after the landing (the
  player's EnvironmentSensor) sends a player who lands in deadly shroud back. Host tests only, no joined-client check.

### When EMF itself is installed
Since **0.2.0-dev.32.23**, Kiln never chains EMF's own loader or `emf_core.dll`. It identifies a loader by its
exports or marker, even if renamed. Other chained DLLs still load. `kiln.log` explains the refusal, and kiln-emf
shows one note: **"EMF's own loader is not needed: Kiln runs EMF mods itself"**.

- Install and Repair keep EMF's displaced `dinput8.dll` in the install backup, never in the chain. Uninstall can
  restore that original file. EMF mods and settings are not deleted.
- Existing EMF entries in `kiln/chain.ini`, `kiln/chain/once.ini` and `dinput8-chain.ini` are commented with
  `; kiln: EMF loader not needed:`. The DLLs stay where they were. Removing that comment restores the entry for
  another loader; Kiln itself still refuses to load EMF. Other entries, player comments and the file encoding are kept.
  A linked shared list, or one that would become too large to read, stays unchanged; Kiln still skips EMF at startup.
- If another installer puts EMF back over Kiln's `dinput8.dll`, Play asks you to Repair Kiln first. The repair
  restores Kiln's loader and preserves EMF's file in a backup.
- kiln-emf no longer steps aside when it detects EMF. Do not arrange for another tool to inject EMF's core alongside
  Kiln: that is outside Kiln's hosting path and can still install competing hooks or load mods twice.
- Since **0.2.0-dev.32.24**, if EMF's own loader runs in the game anyway (EMF's `dinput8.dll` put back with Kiln's
  loader in its own chain, or an older Kiln loader left behind), Kiln finds it by its exports under any file name.
  `kiln.log` gets one warning and the game shows one note: **"EMF's own loader is running next to Kiln. Press Repair
  in the Kiln launcher to fix this."** `kiln/state/eml.json` names the loader's file as `emfLoader`. Kiln's EML layer
  and kiln-emf keep running.
- Since **0.2.0-dev.32.24**, Install and Repair also switch off EMF's own EML content building when the game has an
  `emf\` folder: `[content] mode=off` in `emf\emf_core.ini` (the file is created with just that when it is missing).
  Only that one value changes; other lines, comments, line endings and the encoding stay. The install receipt records
  what was there before (the value, no `mode`, or no file), and a later Repair keeps that first record. Uninstall puts
  it back while the value is still Kiln's `off`; a value you changed since stays as you set it. Section/key case,
  padded section names and duplicate keys follow Windows' profile lookup: only the first matching section and its
  first key count. Links and Windows junctions in the EMF directory or settings file are left alone, including on
  uninstall. ANSI values that are not UTF-8 carry their original bytes in the receipt; if you change such a file to
  UTF-16 afterwards, uninstall leaves it alone rather than guessing its old code page. Older launchers can read the
  receipt, but cannot restore this setting, and an older launcher's Repair loses the optional record.

This fixes kiln#187's tick loss caused by EMF's foreign trampoline. It does not fill missing API functions: see
[the parity report](emf-parity.md). A foreign hook's entry jump alone cannot prove that its trampoline reaches
Kiln; the hook-overlap log now says reachability is unknown, rather than claiming both detours run.

### What a mod costs
`kiln/state/emf.json` lists every mod with its status and reason, the time its callbacks take per server step
(`tickMsPerStep`, `tickMsMax`), the commands it registered, and the functions it called that Kiln does not support.
In the lab, server-admin cost about 1.1 ms per step and the lua mod with 8 scripts about 0.8 ms. Every other shipped
mod cost 0.1 ms or less.

Since 0.2.0-dev.30.7 each loaded mod also has `cost` in `emf.json`: how many components it read (`componentReads`,
`get_component`), how often it listed every entity (`entityScans`, `entityScanEntities`, `for_each_entity`), Kiln's own
time for those listings (`entityScanMs`), and `lastMinute` with the same per server step. A mod whose callbacks take
more than 2 ms per server step over a minute gets a line in `kiln.log` (a warning from 4 ms), again every 10 minutes
while it stays over, for example:

    emf mod lua costs 11.2 ms per server step (the last 3340 steps; ...); it lists every entity 1.0 time(s) per step
    (for_each_entity, 22866 entities each; kiln-emf's share 0.10 ms); it reads 45732 components per step ...

A step has 16.7 ms at 60 steps per second for the whole game, so a mod near that slows the server world. For Lua mods,
`lua.perf` in the game console says which script it is. Mod authors: listing every entity each step to find the players
costs one component read per entity (tens of thousands in a built-up base); list them less often (every second or so)
and keep the player entities between listings.

kiln-emf never waits for the disk on the server world's step (since 0.2.0-dev.29.17): `emf.json`, the mods' settings
files and `emf/commands.txt` are written and read on a thread of its own. When its part of a step still takes over
100 ms, `kiln.log` names the part (`slow tick: kiln-emf's server Pre took ...`, at most once a minute); a file that took
the disk thread over a second is logged too (`disk: ... took ... ms`).

### Through the Gate (since 0.2.0-dev.32)
Every EMF mod runs under its own owner in Kiln's Gate, `emf:<mod id>` (generation 0: it keeps the numbers it always had).
What it changes is named after it in `kiln.gate`'s report and the launcher's Conflicts page, and what it changes in the
world goes back when the mod is uninstalled or switched off (in the profile, or `enabled=0` in its ini), as for a Kiln mod
switched off, unless the value changed again since:
- world settings (`world_setting_set`/`_reset`), items, spawns and destroys, attributes, block breaks, teleports and the
  other calls kiln-emf makes for it go to Kiln's services under that owner;
- `write_memory` and the writes a mod makes **in place** through `get_component`'s pointer: kiln-emf compares the
  components a callback asked for when the callback returns (at most 256 components or 64 KiB per callback; past that its
  writes are not named, `emf.json` counts them in `gate.diffOver`), and records each changed range as the mod's raw entry.
  The write itself lands at once, exactly as under EMF;
- no limits for EMF mods' world settings (as for Kiln and SET mods): a value outside the game's own range is kept past a
  restart, also one set without `EMF_WS_PERSIST` that a `Settings.Save()` wrote into the world, as the mod's own layer
  `kiln-emf.<mod id>` in the difficulty registry. Uninstalling the mod takes that layer away.

## Commands
EMF mods register commands (`tp`, `herald.say`, `raids.status`, ...). On Kiln they run from two places:
- **Players' chat:** `/<command> args`. The line is consumed, so nobody else sees it. Replies come back as chat lines
  only that player sees (`[EMF] ...`).
  - **Who may run them:** commands a mod marks for players (`EMF_COMMAND_PLAYERS`: `/home`, `/unstuck`,
    `/players`, `/sleep.status`, ...) are for everyone. Every other command is for admins only.
  - **Admins:** players with the game's admin flag while Kiln's row `players.admin_rights` is on (0.2.0-dev.32.9;
    the same rule gives a mod message its `from.admin`), accounts listed in `[chat] admins=0x...` in
    `<configDir>/emf/emf_core.ini` (EMF's own `<game>/emf/emf_core.ini` is read when that file is missing), or
    everyone with `everyone=1`.
  - `[chat] deny=...` takes players' commands away from non-admins. Non-admins may send at most 5 commands in 10 s.
- **The console file:** `<game>/emf/commands.txt`, one command per line. It runs as the server owner, and replies go
  to `kiln.log` as `[cmd] ...`.

Built-ins: `emf.help [page]`, `emf.mods`, `emf.settings <mod>`, `emf.set <mod> <key> <value>`, `chat.players` (in
`commands.txt` also without the `emf.` prefix). `/help` stays Kiln's own command.

## Compatibility by mod
The following table preserves an earlier lab snapshot on svn 1285601, with a copy of a real world and no players
(`tools/emf/lab-check.py`). "Loads" means `emf_mod_load` returned true. "Works" means the
player-free check from its source passed. It is not the current API gap list; use [emf-parity.md](emf-parity.md).
The dev.20 mixed-server checks loaded Lua 1.19, Beastmaster 1.13 and ShroudForge in two boots, including the bear/beasts
asset packs. They do not establish taming, custom portrait display or joined multiplayer. Current messaging and
offline portrait evidence: [emf-network.md](emf-network.md), [emf-portraits.md](emf-portraits.md).
What only a joined player can show is in the client checklist below.

**EMF 0.6.8 on the v40 table** (0.2.0-dev.27, a lab server on Steam build 26430253, no players): EMF 0.6.8's own
mods, built from EMF's source with Kiln's toolchain against EMF's v40 SDK (EMF's released binaries were not used),
start on kiln-emf with no EMF installed. `lua` 1.33.0 loaded and runs 8 Lua mods (Beastmaster 1.17.1, Bounty Board
1.2.0, Champion 1.1.0, Grave Keeper 1.0.0, Hand-over 1.1.1, Kill Counter 1.0.0, Life Skills 1.1.0, Necromancer 1.2.0);
big_stacks, event_log, herald 1.0.1, raids 1.1.0, sample_mod, sleep and teleports 1.1.1 loaded and answered their
commands as in the table below; clock and minimap (client mods) were skipped by the server. teleports asked for
`map_action` and got "not available on Kiln yet". The probe passed 96 checks, the mod messages probe 14, the Kiln-side
cross-check 13; no callback faulted. With the earlier 728-byte table each of those DLLs refused to start. What a
player sees of them is not checked.

| Mod | Loads | Works (player-free evidence) | Limitation at that earlier check |
|---|---|---|---|
| big_stacks | yes | Raised 2252 items x4 (at most 9999). Kiln's own content registry agrees: wood logs 250 → 1000, 0 items off the formula. The stack guard is on. | - |
| server-admin | yes | Its file ops all work: `ping` (api 21), `items` (4213, wood max stack 1000), `settings.set` with read-back, `settings.reset`, an out-of-range refusal, `save` acknowledged through `on_save`. It publishes `state.json` with 38 world settings. | - |
| herald | yes | `players` answers, `herald.say` broadcasts, and `on_chat` is on. | - |
| sleep | yes | `sleep.status` answers, and `game_build` reports a known build, so it does not go idle. | - |
| teleports | yes | All 7 commands are registered (`/home`, `/unstuck` for players), and `tp.pos` answers. The teleport itself is verified on a villager by the probe. | - |
| clock | client: yes (server: skipped, side `client`) | In a client, offline: the time of day in the bottom-right corner through `kiln.ui`, following the game's clock (03:13 → 03:16 while Kiln's probe logged 3.18 h → 3.29 h). | - |
| lua | yes | Runs 8 Lua mods; `lua.status` lists them. | - |
| beastmaster, bounty, champion, grave, handover, kill_counter, life_skills, necromancer (Lua) | yes (script) | Running under `lua`. Their commands answer from the console ("could not tell which player you are"). | wheel (client) |
| quick_stack | yes | `qs.list` answers. Chest moves need a player. | wheel (client) |
| raids | yes | `raids.status` / `raids.world on` answer, and its program registered. At nightfall with raids on it logged `nightfall: a raid was due, but nobody is at a base` (time of day, kept per world). | - |
| loot_scale | yes | `hook_pattern` on the game's loot factor is installed as a link in Kiln's chain. | - |
| loot_magnet, bulk_craft, companion, villager_jobs | yes | Ready, and their mod programs (`emit_event`) registered. They act on a player's input. | wheel (client) |
| emf_probe (Kiln's test mod) | yes | 72 checks over the whole table, 0 failures (96 with the v28 to v40 answers in 0.2.0-dev.27). | - |

**Mods kiln-emf runs differently on purpose** (`native/plugins/emf/src/compat_ticks.h`, logged at load):

- **Expeditions (GronGM) up to 1.2.x:** its `on_tick` is called for the server world only. EMF (and kiln-emf) run a
  mod's `on_tick` after every world's step, each on that world's own thread. Expeditions returns at once for the
  client and prediction worlds, but first clears the world pointer its server-world work reads through, so in a
  game that hosts its own world a main-thread tick lands in the middle of a survivor search and empties it ("No free
  survivors nearby" next to the survivors, Send's "too far away"; seen on a Steam Deck, confirmed with a diagnostic
  build). Its other worlds' ticks do nothing else, so nothing is lost. Versions after 1.2.90 get every world's tick
  again.

## Hook order
`hook`, `hook_pattern` and `hook_address` put each mod's detour into [kiln.hooks v2](services/hooks.md): one physical
detour per game function, shared with Kiln's own services, and your detour is a **link** in it, owned by `emf:<mod id>` and
labelled with the signature name (`state/hooks.json` lists it). `*original` is the link's continuation: it runs the rest of
the chain and then the game's function. As EMF documents, a later hook on a function runs before an earlier one; mods'
links also run before Kiln's own links on that function. Kiln's services read the game's call site with `caller()`, so
your hook in front of them cannot confuse them. The log says `hook <name> at exe+0x... (in Kiln's hook chain)`.

A target outside the game exe (another DLL's code, through `hook_address`) is not in kiln.hooks' reach: it still gets a
plain detour and the log says `outside the game exe`. `kiln-emf`'s own hooks (ChatLogAdd and ClientOutboxFlush for the
v27 client chat bridge) are links too, `ChatLogAdd` after `kiln.chat`'s.

## Compatibility by function
The full table for EmfApi v49 (144 functions, and EMF's Lua API) is [emf-parity.md](emf-parity.md); v28 to v40 are
in [its own table there](emf-parity.md#v28-to-v40-emf-063-to-068), v43 to v46 in
[another](emf-parity.md#v43-to-v46-emf-0613-to-0614), [v47 here](emf-parity.md#v47-emf-0619) and
[v48 here](emf-parity.md#v48-emf-0620) and [v49 here](emf-parity.md#v49-emf-0622). v22-v27 in short:
player level and XP through `kiln.progression`; `change_component` and E-prompt offers through kiln-emf's own
`kiln.world` program; mod windows and pictures through `kiln.ui` in the game client (refused on a dedicated server, as
in EMF). API v27 adds mod messaging on the official `#!emf1` wire; joined-client handshake and gameplay still need checks.
The v21 prefix, with current implementations:

EmfApi v21 has 73 functions. **Full** means it behaves as EMF documents. **Partial** means the differences are
listed. **No** means it logs `emf: <mod> called <fn>, not supported` once and returns a safe failure.

| Function | Status | On Kiln |
|---|---|---|
| `log` | full | `kiln.log` under `[emf:<mod>]` |
| `server_world`, `client_world`, `world_kind`, `world_tick`, `ecs_time_ns`, `server_session`, `local_player` | full | core worlds/session, `kiln.client` |
| `singleton` | full | core singleton map |
| `get_component` | full | `kiln.world` (server), the game's GetComponent (client worlds) |
| `get_template_component` | full | the game's GetTemplateComponent; the size comes from the game's reflection |
| `for_each_entity` | full | the storage's entity map (layout from the side's sigdb, as `kiln.world` derives it); client worlds not yet checked in game |
| `on_tick`, `run_on_world` | full | Post of each world's step (server: after `WaitWorldJobs`) |
| `on_event` | partial | One `kiln.world` program per event type and world kind: the server world, and with `EMF_WORLD_CLIENT` the client world (since 0.2.0-dev.29, delivered after the client world's step on the main thread; not yet run in a game: check `programs.client-emf`, which delivers NotifyEnvFxEvent and HitEvent and checks the payload and thread, and an absent event's refusal). EntityDiedEvent arrives only near a player. |
| `register_program`, `register_program_def` | partial | `kiln.world` system programs: the server world; `EMF_WORLD_CLIENT` through `register_program_world` into every client world (since 0.2.0-dev.29, not yet run in a game: check `programs.client-emf` with the probe mods/tests/emf-client-test). Refused at the call on a dedicated server and where `world.programs.client` is off, as before. `program_write_other` answers nothing in a client-world program (kiln.world's other-entity write marks for the save and replication). |
| `emit_event` | full | the game's emitter, as `kiln.gameplay` uses it |
| `read_events` | full | multiple declared event inputs through `kiln.world` programs |
| `program_singleton`, `program_read_other` | full | `kiln.world` iterator slots |
| `program_write_other` | full | declared other-entity writes through `kiln.world` programs |
| `hook_program` | full | program-update pre/post callbacks through `kiln.types` |
| `resolve`, `hook` | full | EMF signature name → Kiln sigdb symbol (42 of 51 resolve on the server, 47 on the client; 4 `Post*` client names are open) |
| `find_pattern`, `hook_pattern`, `hook_address` | full | on-disk scan; the detour is a [kiln.hooks v2](services/hooks.md) link owned by `emf:<mod id>` (see [Hook order](#hook-order)) |
| `write_memory` | full | private data pages only, never code |
| `game_build` | full | `known` = Kiln verified this exe; `number` = its svn |
| `for_each_item`, `find_item`, `item_info` | full | `kiln.items` catalog, live max stack from `kiln.content` |
| `item_data` | full | `kiln.content` entry (2088 bytes) |
| `set_item_max_stack` | full | `kiln.content` layer of the mod (stack guard on) |
| `put_items`, `put_items_ex`, `take_items` | full | `kiln.items` transactions |
| `give_item` | full | `kiln.spawn` pickup 1 m above the player |
| `spawn`, `destroy` | full | `kiln.spawn` (not saved, except villagers) |
| `spawn_ex` | full | spawn-time extra components through `kiln.spawn` |
| `attribute_get`, `attribute_add` | partial | health, stamina and mana through `kiln.combat`; XP/level keep queued progression timing and request limits |
| `damage` | full | `kiln.combat` hit (light reaction, kill credit) |
| `teleport` | full | `kiln.world` teleport. `NOTIFY_READY` for players: READY 1 s after MOVED. |
| `chat_tell`, `chat_broadcast` | partial | `kiln.chat` typed lines: a private copy under each recipient's own name; the local host gets a `kiln.ui` note. 30 lines / 10 s per mod. Line budgeting and unspawned broadcast recipients still differ; see [parity](emf-parity.md#c-api). |
| `player_name`, `on_chat` | full | `kiln.chat` |
| `register_command`, `register_command_ex`, `command_reply`, `command_sender` | full | players' chat via `kiln.chat` + `emf/commands.txt` |
| `on_save`, `on_load`, `request_save` | full | `kiln.saves` events / request |
| `world_setting_get/set/reset/info`, `on_world_setting_changed` | full | `kiln.settings` (short names, minutes; `persist` per world slot) |
| `setting_*`, `on_setting_changed`, `mod_info`, `mod_info_at` | full | kept by kiln-emf (`<configDir>/emf/<id>.ini`) |
| `hud_set`, `notify` | partial | `kiln.ui` overlay on the client (`hud_set` verified in game with clock; `notify` not yet seen); a server keeps HUD lines and logs notes |
| `wheel_open` | full | radial wheel through `kiln.ui`; host checks pass, client drawing/input still need a player |

## Client checklist (needs a joined player)
- A mod of a current EMF runs with no EMF installed: put EMF 0.6.20's `lua` mod (1.41.0) and a Lua mod (Kill Counter) in
  `emf/mods`, start through Kiln, and kill something: the counter's line shows. `kiln.log` has
  `[emf:lua] ... loaded` and no `built for EMF API` line.
- Turned spawns: on a disposable world, ask a v47 mod to spawn a door/target at yaw 0 and 90 degrees with the
  same extra components. Check both the visible facing and a creature's interaction with the target, not just its
  drawn transform. Check terrain queries and no-drops breaks with the guided block-family check below.
- The mod check on join: join a server that runs EMF 0.6.8 with `[net] mods_check=refuse` and a mod with a channel,
  with the same mods in your own game. You stay connected after 60 s; `kiln.log` has `EMF mods check: against the
  server's mods: same mods`. With a mod missing on your side that the server requires, one note names it.
- A system line (`chat_tell_ex` with `EMF_CHAT_SYSTEM`, a Lua `emf.tell(..., {system = true})`) shows as its text
  alone, also on a server with text chat off.
- The clock shows the time of day in the bottom-right corner (`hud_set` through `kiln.ui`, client and
  hosted server world ticks, `singleton` on the client world).
- Notes (`notify`) appear at the top of the screen.
- Players' chat commands: `/home`, `/unstuck` (teleports), `/players` (herald). Replies arrive as `[EMF] ...` lines.
- Admin commands are refused for a non-admin account, with the account hash in the log.
- The herald MOTD and join/leave lines; `on_chat` sees players' lines.
- `EntityDiedEvent` mods: herald death lines, companion, server-admin graves, and a kill counted by kill_counter.
- `put_items` / `take_items` into a player inventory (server-admin `inventory.add` / `inventory.remove`), and
  `give_item` drops.
- Teleporting a player: server-admin `teleport`, `tp.pos`, and READY after the destination loads.
- loot_magnet, bulk_craft, quick_stack and villager_jobs while a player plays. Their wheels (`wheel_open`) use kiln.ui's radial
  wheel since dev.20: see the wheel items below.
- Radial wheel (client, a world you host): open a mod's wheel (a Lua `emf.wheel`, e.g. quick_stack's). It shows in the
  middle with its title; the pointer lights the sector it is in and the camera does not move; a left click on a lit entry
  picks it (the mod's callback runs, log line); Esc and a right click cancel (callback with -1). With a mod whose wheel
  has a hold key: holding the key, moving to an entry and letting go picks; letting go in the middle cancels; a quick tap
  leaves it open for a click. With more than 8 entries the mouse wheel turns the page. "Name (details)" labels show the
  details on a second line. While it is open a mod window under it gets no clicks, and `window_open` is refused.
- Window right clicks (v24, client): right-click a row or a button with a key in a mod window (beastmaster's Beasts window
  rows): the mod's callback gets `EMF_UI_RIGHT_CLICK` with the widget's key (log line); a left click still sends `EMF_UI_CLICK`.
- Stamina and mana of a real player: `attribute_get` / `attribute_add` of `EMF_ATTR_STAMINA` / `EMF_ATTR_MANA` on a joined
  player (a mod that spends mana, or `emf.attribute_add`): the bar follows (the lab shows stamina on a creature only).
- v24 windows (client, a world you host): mark a prop as a stable with beastmaster's `beastmaster.stable mark`, look
  at it and press E: the Beasts window opens with its rows; a click on a row reaches the mod; Esc and the X close it;
  the mouse returns to the game.
- v26 pictures: a mod window with a picture (`image_load` of a PNG in the mod's folder) draws it; a folder of frames
  with `fps` turns.
- v25 E prompts: a marked stable (beastmaster) shows the game's "E <verb>" prompt within 32 m; pressing E runs the mod's callback (log line), for the host and a joined player.
- v22: blessings' level reward (`set_level`) queues the level for the next step; nonzero XP towards that level follows
  after the result, several steps later (see [parity limits](emf-parity.md)). Given XP
  levels the player up with the game's own level-up message.

## Guided block-family check (since 0.2.0-dev.30.6)

Use a disposable copied world and EMF Lua 1.40 or a small C API test mod; only the owner runs this check. Record
`kiln.log`, `state/emf.json.blocks` and the `build.*` capability rows. Do not use a valued save for destructive checks.

1. In a callback on the host/server world, query `block_at` on air, an unpainted player building block, a natural
   ruin, natural ground and Stone/dirt placed where the shipped world had air. Expect kind/material/fill, raw
   hardness/health and `world` 0/1/-1 as appropriate; paint 0 must not make a building empty. A joined-only client
   cannot perform server queries or breaks.
2. Trace the same line with `find_wall` and `find_wall_ex(..., EMF_FIND_TERRAIN)` (Lua's `{terrain = true}`). The first
   ignores terrain; the second stops at the first player-terrain cell before the wall, but passes natural ground.
3. Queue an instant sphere and a column without drops. Confirm no edit/callback inside `break_blocks`, at most eight
   spheres run per step, and one result after the executing step on the server thread. With `EMF_BREAK_TERRAIN`, only
   player-placed ground is removed. Natural ground remains with `EMF_BREAK_WORLD` too; nearby ruins are protected
   unless that flag is set. Check excluded sphere corners remain untouched and edits save/reload and replicate.
4. Repeat without instant mode: building cracks advance; player terrain uses material health ×250 and heals after
   20 seconds without a hit (`block_at.damage` remains -1 for terrain). Check Unbreakable cells never go. If a mode's
   capability is unavailable, expect id 0 with a reason, no callback and no partial damage.
5. Drops use qualified material item/rate facts and count delivered items; if prerequisites are unavailable, expect
   id 0 and `not available on this game version`, no edit or callback. Queue more than eight
   spheres, then close the world; waiting requests cancel at the next server Post, without editing the next world.
6. Optionally use Night Raids 1.3.0 with a disposable player-block and player-Stone wall: verify wall discovery and
   requests/callbacks. Any unavailable drop request is a refusal, not evidence that a raid broke a wall successfully.

The adapter and Windows stand-in tests do not establish game effects, saving, replication or mod gameplay.
