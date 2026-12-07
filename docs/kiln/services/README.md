# Writing a Kiln service

Kiln can hold a capability off until a real-game test. The core's list (`native/core/gates/*.json`) holds only the
release policy's `kiln-sfi.sf18`. Since 0.2.0-dev.32.6 a game build's record can also hold single features on that build,
with a reason players read ([sigport.md](../sigport.md#holds)). Each release's notes list what a real game has not
confirmed under "Not yet tried in a real game".

A service is one capability (teleport, items, chat, ...) with three layers. Which services and features a build has
available is generated from a boot's `capabilities.json`: [../status.generated.md](../status.generated.md). The template is `example`:

| Layer | Where | Template |
|---|---|---|
| Symbols | `sigdb/symbols/server.d/<svc>.json` (merged with `server.json` at boot) | `sigdb/symbols/server.json` |
| C table | `native/core/abi/services/kiln_<svc>.h` | `kiln_example.h` |
| Native | `native/services/<svc>/` → `kiln/services/kiln-<svc>.dll` | `native/services/example/` |
| Managed | `managed/services/Kiln.<Svc>/` → `kiln/host/Kiln.<Svc>.dll`, shared by all mods | `managed/services/Kiln.Example/` |
| Test mod | `mods/tests/<svc>-test/` (prints `PASS`/`FAIL` lines) | `mods/samples/Hello/` |

## Service pages
| Page | What |
|---|---|
| [abilities.md](abilities.md) | kiln.abilities: scripted abilities, per-cast tweaks of the game's spells, Kiln natives for Impact programs, action sequences |
| [assets.md](assets.md) | kiln.assets: mod resources, overrides, icons and retextures |
| [audio.md](audio.md) | kiln.audio / Kiln.Audio: sounds, music, voice-over and narration |
| [build.md](build.md) | kiln.build: world edits the game saves and replicates |
| [build-blocks.md](build-blocks.md) | kiln.build / Kiln.Build: block queries and controlled breaking (since 0.2.0-dev.30.6) |
| [caps.md](caps.md) | kiln.caps / Capabilities: what works here, and why not (in-core; every service has a row) |
| [character-data.md](character-data.md) | Character data: per-character mod data, and what travels with a character |
| [chat.md](chat.md) | kiln.chat: chat lines and commands |
| [combat.md](combat.md) | kiln.combat: health, damage, healing, kills, god mode and combat events; action speed per weapon category (`kiln.combat.speed`) and damage calculation (`kiln.combat.damage`, since 0.2.0-dev.32.9) |
| [content.md](content.md) | kiln.content: registries and data packs |
| [creatures.md](creatures.md) | kiln.creatures: one creature's values, variants, AI events, commands and arsenal rules |
| [engine.md](engine.md) | kiln.engine: which exact game build runs (`identity`, `gate_stats`) against per-build engine profiles (`sigdb/engine/`); the Kiln-internal kiln.internal.engine table (engine reads and the engine's own write gate) for Kiln's own services |
| [gamedata.md](gamedata.md) | kiln.gamedata: spells, abilities, creatures and their attacks as data |
| [gems.md](gems.md) | Gems: how a gem works, changing one with a data pack, the `Gems` read API and gem events; with [gems-new.md](gems-new.md) (new gems, `Gems.Register`), [gems-forge.md](gems-forge.md) (forge actions from code) and [gems-sockets.md](gems-sockets.md) (sockets on rings, armour, shields) |
| [gameplay.md](gameplay.md) | kiln.gameplay: player/world interaction events and protection zones |
| [hooks.md](hooks.md) | kiln.hooks v2: one registry for every hook |
| [items.md](items.md) | kiln.items: items in inventories |
| [knowledge.md](knowledge.md) | kiln.knowledge: the game's knowledge, the vanilla journal, dialogue events, the client veto |
| [client-building-input.md](client-building-input.md) | kiln.client / BuildingInput: the local player's building input (select, place, remove, undo, dismantle) on game client 26430625, hooked at the first request (since 0.2.0-dev.30.3) |
| [game-hud.md](game-hud.md) | kiln.ui.gamehud / `Ui.GameHints`, `Ui.GameCompass` (Kiln.Ui, client): a mod's entries in the game's own key-hint bar (key cap or controller glyph and a label, per screen and condition) and its marks on the game's own compass (since 0.2.0-dev.32.13) |
| [game-screen-rows.md](game-screen-rows.md) | kiln.ui.screenrows / `Ui.GameScreenRows` (Kiln.Ui, client): a mod's rows on the game's own screens drawn with its own widgets, value rows (label, value, optional next value) and clickable action rows, before or after the game's; screens are sigdb data (the Flame Altar's main and upgrade pages today) (since 0.2.0-dev.32.15) |
| [markers.md](markers.md) | kiln.markers / Kiln.Markers: markers on the game's map, Kiln's compass strip and world labels, following an entity, server markers to players with Kiln |
| [pins.md](pins.md) | kiln.pins v1: read/create/remove the current player's own character map pins, copied snapshots and sampled per-tick events; client only, writes at Pre; C# `Markers.Pins` (Kiln.Markers) and the Gate kind `personalPins` |
| [places.md](places.md) | Places (Kiln.Blocks): the game's named places at a position, and `PlaceChangedEvent` (since 0.2.0-dev.31.35, mod API 0.2.32) |
| [map.md](map.md) | kiln.map / Kiln.Map: the world map's view (centre, zoom, screen and world), clicks on it with the marker under the cursor, Kiln's right-click menu entries, map actions (an entry's server half with its permission check) |
| [net-steam-messages.md](net-steam-messages.md) | kiln.net / SteamMessages: Steam peer-to-peer messages on leased Steam channels, each lease its owner's (since 0.2.0-dev.30.3; C# mods opt in with `"steamMessages": true`) |
| [npcs.md](npcs.md) | Friendly NPCs and quests in the game's own UI |
| [npc-speech.md](npc-speech.md) | kiln.npcspeech / Kiln.Npcs: a mod's lines in the game's speech bubble over a friendly NPC (`Npcs.Say`, `Npcs.Speech` Suppress / Replace), host-decided, shown by Kiln clients (since 0.2.0-dev.31.16, mod API 0.2.23); since 0.2.0-dev.32 picks per greeting, farewells, the dialogue menu's own line, replies and talk-page topics (`Npcs.Farewells`, `MenuLine`, `MenuSay`, `Topics`) Guide: [modding/npc-dialogue.md](../modding/npc-dialogue.md). |
| [notices.md](notices.md) | Notices: short messages on a player's screen from the server, Kiln's toast (solo, co-op host and joined Kiln players; chat for the others; since 0.2.0-dev.31.33, mod API 0.2.30) |
| [loot-chests.md](loot-chests.md) | Loot chests (Kiln.Blocks): one chest instance filled from a policy of its own (loot table or entries, slots, gear level and rarest rarity, refill timer) and optionally locked behind an item the server takes once per unlock; kept with the chest in the world's data (since 0.2.0-dev.32.16) |
| [survivors.md](survivors.md) | kiln.survivors: recruit roster survivors, give their summon tool, summon them into a base, assign beds (since 0.2.0-dev.31) |
| [pacing.md](pacing.md) | kiln.pacing: where the game waits, and its task pools |
| [player-state.md](player-state.md) | Player state and actions |
| [player-storage.md](player-storage.md) | Kiln.Items: persistent storage for every player (a quiver, a spellbook, an extra bag) that is not part of the backpack (since 0.2.0-dev.30.7, mod API 0.2.16) |
| [playeranim.md](playeranim.md) | kiln.playeranim / PlayerAnimStates: mods' states in the player's animation graph, merged at boot, the same on the server and every client |
| [villager-moves.md](villager-moves.md) | villager combat's animation side: the player's combat machines merged into the villager graph (kiln.playeranim), the move sets per fight style (VillagerMoves) |
| [villager-bodies.md](villager-bodies.md) | villager combat bodies and the villager death guard: which villagers can fight in a start, what their template gets, how Kiln keeps a fighting villager alive (since 0.2.0-dev.31.33) |
| [players.md](players.md) | kiln.players: who is on the server |
| [progression.md](progression.md) | kiln.progression: levels, experience, skill tree, skill points |
| [quests.md](quests.md) | Kiln.Quests: the quest engine behind the game's own quest UI |
| [replication.md](replication.md) | kiln.repl / Kiln.Replication: the network inspector: what the server sends each player (counters, watches on one entity, captures), read only |
| [registry.md](registry.md) | kiln.registry / kiln.registry.live: Kiln-owned data fields, staged edits and explicit live changes with compare-before-write/revert |
| [rules.md](rules.md) | Kiln.Rules: what players may do, and what it costs them |
| [rule-zones.md](rule-zones.md) | Rule zones and altar classes (Kiln.Rules): areas with switchable rules (no building, no terraforming, no glider, no respawn here, visitors only), exemptions by group, the smallest zone deciding, kept with the world; a Flame Altar's class gating fast travel to it (since 0.2.0-dev.32.16) |
| [saves.md](saves.md) | kiln.saves: save events and persistent mod data |
| [screen.md](screen.md) | kiln.screen / ScreenEffects: full-screen effects |
| [settings.md](settings.md) | kiln.settings: the server's game settings, live |
| [skills.md](skills.md) | kiln.skills: the game's skill tree for mods, and Kiln talent trees |
| [spawn.md](spawn.md) | kiln.spawn: create and destroy entities from templates (creatures, item drops, props) |
| [steamguard.md](steamguard.md) | kiln.steamguard / SteamGuard: the achievement guard (game client only, experimental) |
| [surfaces.md](surfaces.md) | kiln.surfaces: building surfaces |
| [tasks.md](tasks.md) | kiln.tasks: Kiln-owned worker threads for off-tick work (`submit`/`cancel`/`status`/`release`/`drain_owner`), states, quiescence, AFTER_STEP sessions, exit and the `tasks.pool` capability |
| [terrain-tool-carving.md](terrain-tool-carving.md) | Terrain-tool removal: per-tool material filters, terrain-only carving and native mining yields (since 0.2.0-dev.30.5) |
| [time.md](time.md) | kiln.time: time of day and weather |
| [tool-actions.md](tool-actions.md) | kiln.tools: declarative terrain actions, native authority checks, capabilities and resident lifecycle (since 0.2.0-dev.30.5) |
| [tool-payment.md](tool-payment.md) | Terrain-tool placement: pool-item costs, normal building supplies and exact native undo refunds (since 0.2.0-dev.30.5) |
| [tools.md](tools.md) | Building tools: typed tool/brush/pool blocks, owned material observations and presentation qualification limits (since 0.2.0-dev.30.5) |
| [types.md](types.md) | kiln.types: the game's types, systems, events and components by name |
| [ui.md](ui.md) | kiln.ui, native side: window size constraints, the main menu's footer line, overlay images, looks and fonts, drag and drop, docking, popup panels and slot subscriptions (the managed guide is [../ui.md](../ui.md)) |
| [vfx-cook.md](vfx-cook.md) | VFX blocks: the builder |
| [vfx.md](vfx.md) | kiln.vfx / Kiln.Vfx: play any VFX from code |
| [world-progress.md](world-progress.md) | World progress: the world's flame, difficulty, spires, shrines, bosses, chests and a character's quests |
| [world.md](world.md) | kiln.world: ECS programs, entity and component access, teleport; `template_component` reads the entity's template value (since 0.2.0-dev.32.9) |
| [worldtables.md](worldtables.md) | kiln.worldtables: the game's shared building-material tables |

### Service pages added in dev.28
Each dev.28 package adds the page of its service here (sorted by page name); a service that existed before keeps its
row above and grows its own page.

| Page | What |
|---|---|
| [../ui.md](../ui.md#values-in-the-games-own-ui-dev28) | kiln.ui.values / `Ui.Values` (in-core, client): values in the game's own UI, tooltip lines in Kiln's Item details window, the slots of each UI frame; the player-UI stage for 09 |
| [queries.md](queries.md) | `Kiln.Queries`: voxel rays, ground below a point, voxel line of sight, entity origins in a sphere or box; the shared ray budget |
| [terrain.md](terrain.md) | `Kiln.Terrain`: bounded terrain overlays (a vein, a mound, a tunnel) applied once per world with a ledger of owned blocks; managed only, over kiln.build Guide: [modding/terrain-tiles.md](../modding/terrain-tiles.md). |
| [boot.md](boot.md) | kiln.boot (in-core): `Mod.OnBoot`'s one generation per process; the table, the collector contract (bind, prepare, destroy), `activation_fault`, exit code 0x4B01, `state/boot.json` |
| [creature-control.md](creature-control.md) | kiln.creature_control / CreatureControl: the one broker that owns a controlled creature body's AI-off layer and SteeringAgent; leases for pets, mounts, vehicles and NPC brains |
| [systems.md](systems.md) | `Kiln.Systems` / kiln.world v4: Before, After and Replace on the game's own ECS programs, per slice or per entity; entity views, write events, attribute formulas |

### Service pages added in dev.29

| Page | What |
|---|---|
| [decisions.md](decisions.md) | kiln.decisions / kiln.window_clock: refusing a death (`EntityDyingEvent`), a walk-over pickup (`ItemPickingUpEvent`) and an equipment input (`PlayerEquippingEvent`), each ending in one `DecisionCompletedEvent`; the native death guard and the native adapters' verdict route |
| [stations.md](stations.md) | kiln.stations / `Stations`, `Bases` (Kiln.Blocks): the production stations of a base, its Magic chests, and the game's own fill from chests, stop, resume and select for code; station events |

### Service pages added in dev.31

| Page | What |
|---|---|
| [camera.md](camera.md) | kiln.camera / `Kiln.Camera`: maintained stock-mode locks, render-only paths, follow profiles, lens and shake, final visual snapshots and projection helpers (since mod API 0.2.17) |
| [client-crosshair.md](client-crosshair.md) | kiln.client.crosshair / `Crosshair` (Kiln.Client): a read-only copy of the game client's own crosshair hit (hit or miss, position, normal, distance, entity, voxel material) with session, step, sequence and age; any thread (since mod API 0.2.22) |
| [client-game-input.md](client-game-input.md) | kiln.client.game_input / `GameInput` (Kiln.Client): the local player's game actions after the game resolved its input, pressed or released for one input step, repeated at an interval; menu, Kiln-UI and focus gates; stale presses cleared by Kiln (since mod API 0.2.28) |
| [mod-values.md](mod-values.md) | `Kiln.ModValues` / kiln.mod-values: mods' own per-character counters, currencies and experience with levels; server ledger saved with the character, the owner's synced copy, carried progress |
| [server-ui.md](server-ui.md) | `Kiln.ServerUi` / `kiln:server-ui` (Kiln.Blocks): windows a server mod offers its players, drawn in the Kiln menu's Server section; every message checked on the server, masked fields sealed with HPKE to the server's key, sensitive links to the client's (since mod API 0.2.30) |
| [villager-combat.md](villager-combat.md) | `VillagerCombat` (Kiln.Creatures): a mod's orders to villagers with a combat body (escort, hold, watch, attack, stand), the two brains one at a time (kiln.routines' worker skip, kiln.creatures' enemy brain gate), downings and their events (since mod API 0.2.30) |
| [routines.md](routines.md) | kiln.routines / `Routines`, `RoutineBlock` (Kiln.Blocks): villager day plans (windows of the game day with the game's own idle, roam, sit, inspect and sleep tasks), keep-awake, manual commands that suspend a plan until `Resume`, assignments saved with the world |

### Service pages added in dev.32

| Page | What |
|---|---|
| [item-costs.md](item-costs.md) | kiln.item_costs: exact costs from a selected slot, with receipts (since 0.2.0-dev.32). Guide: [modding/item-costs.md](../modding/item-costs.md). |
| [pets.md](pets.md) | Kiln.Pets / kiln.pets (since 0.2.0-dev.32): the pet framework: owned records, bodies through the broker, the native guard and target rule, revive with cost receipts, the owner's view and bar; every behaviour choice is the mod's. Guide: [modding/pets.md](../modding/pets.md). |
| [taming.md](taming.md) | Kiln.Taming (since 0.2.0-dev.32): the taming framework: attempts with exact-cost steps and receipts, replay-safe requests, timeouts, refund policies, tames bound to Kiln.Pets records, and the game's own taming as mechanism (NativeTaming); every policy is the mod's. Guide: [modding/taming.md](../modding/taming.md). |
| [skills.md](skills.md#from-the-local-players-client-unlock-unlearn-reset) | kiln.client.skill_input / `ClientSkills.Unlock`, `Unlearn`, `ResetAll` (Kiln.Skills): one skill request for the local player through the player's own input, as the game's skill screens send it; hosted worlds only (a joined client is refused with reason `session`); the server checks and pays the Runes; one request at a time, confirmed by the hosted world (since mod API 0.2.37) |
| [items.md](items.md#from-a-joined-client-since-020-dev3213) | kiln.items.client / `ClientItems` (Kiln.Items, since 0.2.0-dev.32.13): a game client's own view of inventories (read, find, container names, positions) and the local player's item moves sent through the game's own client request path, so they work on any server; the server checks and runs each move; paced one per 100 ms |
| [worldstate.md](worldstate.md) | worldState through the Gate (`Kiln.Gate`, experimental `KILNX032`): the running server world's live values and the actions that change them, owned by the mod that asks, journaled and reverted when it goes (since 0.2.0-dev.32) |
| [render-textures.md](render-textures.md) | `Render.CreateTexture` / kiln.render v6 `texture_*` (Kiln.Ui, client): owner-scoped GPU textures filled by captures of the presented frame (once or repeating, budgeted), CPU read-back, `RenderDraw.ImageQuad` and `WorldDraw.Image` (an image on a plane in the world); capabilities `ui.render_texture`, `ui.world_image` (since 0.2.0-dev.32.14) |
| [world-faces.md](world-faces.md) | `Render.CreateFaces` / kiln.render v7 `faces_*` (Kiln.Ui, client): owner-scoped batches of translucent faces in the world (`WorldFace`, `WorldFace.CellSide` for voxel sides), drawn by Kiln's overlay at every frame and tested against the game's scene depth (read at its upscaler pass), with a per-frame face budget; capabilities `ui.world_faces`, `ui.world_faces.depth` (since 0.2.0-dev.32.16) |
| [client-build-cursor.md](client-build-cursor.md) | kiln.client.build_cursor / `BuildCursor` (Kiln.Ui, client, since 0.2.0-dev.32.16): a mod's session-scoped target (world position and surface normal) for the game's own building cursor: the hammer's shapes and held props are placed there instead of under the crosshair; the server judges the placement as always |
| [gameplay-hammer.md](gameplay-hammer.md) | kiln.gameplay.hammer / `HammerMaterials` (Kiln.Gameplay, server, since 0.2.0-dev.32.16): a voxel material per player for the game's own hammer placements (any terrain or building material the game defines) |

### Kiln-internal pages

These describe seams between Kiln's own parts. No mod or plugin can use them.

| Page | What |
|---|---|
| [eml-archive.md](eml-archive.md) | `kiln.eml.archive` v1: the seam of Kiln's interpreter for ShroudForge mods into kiln-eml's startup pass (declarations only) |
| [eml-startup.md](eml-startup.md) | `kiln.eml.startup` v1: the startup handshake between kiln-eml and Kiln's interpreter for ShroudForge mods (kiln-sfi); an early export only |
| [eml-values.md](eml-values.md) | `kiln.eml.values` v1: the typed-value seam of Kiln's interpreter for ShroudForge mods (the mutable graph and the protected Lua-object reader) |
| [engine-call-recipes.md](engine-call-recipes.md) | the format and review checklist of the reviewed engine calls that Kiln's own services make inside a held write gate (`kiln.internal.engine`; [engine.md](engine.md)) |

## Native rules
- `kiln_plugin_main(api, owner, info)`: check `api->abi_version == KILN_ABI_VERSION`, resolve symbols with
  `api->symbol` / constants with `api->constant` / features with `api->feature`, install hooks through `kiln.hooks`
  (below), subscribe ticks, then `api->register_service(owner, name, &table)`. safetyhook is still linked into every
  service: mid handlers take its `safetyhook::Context&`, and hooks on system DLL exports (outside the game exe) use it
  directly.
  Missing pieces: return `KILN_ERR_UNAVAILABLE` (or publish a table whose functions return it). Never crash.
- Sides (since 0.2.0-dev.32.17): a Kiln service that serves only one side says so in Kiln's own code, and the core
  reports it `wrong-side` there instead of `service-missing`. A DLL in `kiln/services/` exports
  `kiln_service_manifest()` (`{"format":1,"sides":["client"],"services":[...]}`, the tables it publishes) and answers
  `KILN_ERR_UNAVAILABLE` on the other side; an in-core service registers with `KILN_SERVICE_ON(..., kClientSide)` or
  `kServerSide` instead of `KILN_SERVICE` (both sides). `native/core/tests/test-caps.sh` checks each manifest against the
  tables its DLL registers. Kiln-internal, not part of the plugin ABI ([caps.md](caps.md#client-only-services-on-a-dedicated-server-since-020-dev3217)).
- The server world and its singletons: `api->server_world()` (0 before the first server-world step) and
  `api->singleton(world, "ServerPlayers")` (exact registered name; tick thread). Use these instead of hooking
  RegisterSingleton yourself (core feature `singletons`, layout from docs/re/players.md).
- Hooks: place them through `kiln.hooks` v2 with `native/core/abi/kiln_hook.hpp` (`kiln::RawHook`, `kiln::MidHook2`),
  not with your own safetyhook calls. One registry owns one detour per game address, orders the links, gives you the
  game's call site with `caller()` (use it instead of `_ReturnAddress()`), and lists every hook in
  `state/hooks.json`. See [hooks.md](hooks.md).
- Other services: look them up in `info->on_ready` (`api->service("kiln.world", 1)`), not in `kiln_plugin_main`.
  `kiln.internal.*` tables resolve only for Kiln's own services ([Kiln-internal tables](#kiln-internal-tables)).
- Capabilities: the core gives your service a row (`kiln.<svc>`) and one per sigdb feature. Report what else it can or
  cannot do through `kiln.caps` (`<svc>.<thing>`; [caps.md](caps.md)), and a session-dependent row as pending before
  the mods load.
- Threads: game state only on the tick thread, in Pre (no world jobs running) or Post (after `WaitWorldJobs`), or
  inside an ECS program update with declared access. Calls from managed mods arrive on the tick thread.
- Tables only grow at the end. A new member is announced by a larger `header.size`: callers check it before reading the
  member, and the member's `since` mark names the release. The table's version changes only when an existing member's
  meaning changes. Strings are UTF-8 `KilnStr`. Entities are
  `KilnEntity` (u32). Positions `KilnVec3` in metres (engine: 32.32 fixed, `round(m * 2^32)`).
- Names you define in sigdb are prefixed with your service: symbols `items/InventoryCommit`, constants
  `items/tx.size`. Unprefixed names belong to the core file (`SimStep`, `world.storage`, `GetEntityTransform`, ...)
  and may be used, never redefined.

## Kiln-internal tables

A service name that starts with `kiln.internal.` is Kiln-internal:

- only an owner the core created for a DLL loaded from `kiln/services` **of this very build** may publish one: every DLL
  built with `kiln_service`/`kiln_plugin` exports `kiln_build_stamp()` (`native/cmake/kiln_build_stamp.cpp`, the
  version plus the build metadata), and the core gives internal access only when it equals its own build identity. The
  build metadata comes from `native/cmake/kiln_build_stamp.sh`, which CMake runs at configure time and before every
  build of a stamped target (`native/build.sh` builds through it): `+<yyyymmdd>.<commit>` in a git work tree, or
  `+nogit.<nonce>` in a source export without git (one random nonce per build directory, shared by that build's core
  and DLLs). A core without build metadata grants no DLL internal access (a matching version alone is not a build). A
  stale or foreign DLL in `kiln/services`, or any DLL under such a core, loads as before, without internal access, with
  a warning in kiln.log and the row `kiln.<svc>.internal` unavailable (`service-older`) saying why;
- `KilnApi.register_service` publishes it and `KilnApi.service` resolves it only through the `KilnApi` the core hands to
  those DLLs (whose `register_service` also checks the owner). Plugins, managed mods, early plugins and foreign DLLs get
  the other `KilnApi`: its `register_service` refuses every `kiln.internal.*` name with `KILN_ERR_INVALID_ARGUMENT` and
  a warning, whatever owner it is given (owner IDs are guessable), and its `service` answers NULL for one;
- its header lives with its owner (a service's `native/services/<svc>/include/`, or the core's `native/core/src/`),
  never in `native/core/abi`, `kiln-abi` or the SDK, and it may change between Kiln builds: consumers check
  `header.version` for an exact match and `header.size` for each member they call, and on a mismatch log it and report
  their own row unavailable with that reason;
- Kiln-internal tables get no public capability row and do not appear in `capabilities.json`.

Two tables are the core's own and named for one consumer each: `kiln.internal.tasks.host`, the managed host's task lease
table ([tasks.md](tasks.md)), and `kiln.internal.mod-values.backend`, through which Kiln.ModValues binds the native
facade's backend once ([mod-values.md](mod-values.md); `native/core/src/mod_values_host.h`, taken only at exactly its
version and size). Nobody may publish those names, and only the `KilnApi` the core hands to the managed host resolves
them. Owners the managed host creates through that `KilnApi` are marked as the host's: kiln.mod-values gives an owner
named `mod:<manifest id>` that id as its namespace only then. Two more are the core's own and resolve through the
services' `KilnApi` only, and nobody may publish them either: `kiln.internal.launch` ([launch.md](launch.md)) and
`kiln.internal.hooks`, the code ranges Kiln's services protect for their engine calls
([hooks.md](hooks.md#protected-code-ranges-kilninternalhooks-kiln-internal)).
One more is the core's own, resolves through the services' `KilnApi` only, and nobody may publish it:
`kiln.internal.tickstats` (`native/core/src/tickstats_internal.h`, since 0.2.0-dev.32.9): a service adds a section to the
server world's tick-stats.jsonl line (`add_section(owner, key, fn, user, &handle)`; fn writes one JSON object once a
minute on the tick thread; a broken one is left out of that line). kiln.net's `net` section is the first.
Its sibling `kiln.internal.tickstats.host` (same header, since 0.2.0-dev.32.17) is the core's own, resolves through the
managed host's `KilnApi` and (since 0.2.0-dev.32.25) the services' `KilnApi`, never the plugins', and nobody may publish
it: `note_slow(name, len, ms)`, Kiln.Host's slowest handler of a step or a slow part of kiln.content's Pre (50 ms or
more), which the world's worst step writes as `worst.hostSlow` ([architecture.md](../architecture.md)).
One more is the core's own and resolves through the services' `KilnApi` and the managed host's `KilnApi`, and nobody may
publish it: `kiln.internal.owners` (`native/core/src/owners_internal.h`), what the managed host admitted an owner to. Kiln.Host
grants the owner of a C# mod whose kiln.mod.json says `"steamMessages": true`, and kiln.net's `steam_open` admits it
([net-steam-messages.md](net-steam-messages.md#who-opens-a-lease)); the grant goes with the owner. Since dev.31 the same table (v2, appended at offset 24) also has
`owner_id(owner, buf, cap, out_len)`: an owner's id as the core keeps it (`mod:<manifest id>` for a Kiln mod's owner from
Kiln.Host, a native mod's or a plugin's own id); kiln.registry resolves it with min_version 2 and binds a caller to its mod
with it (the id without its kind prefix, lower case). An owner that is not alive is `KILN_ERR_REVOKED`, a buffer too small
`KILN_ERR_BUFFER_TOO_SMALL` with the needed length.

One table is a service's and is read by the managed host (Kiln.Host and, since v5, Kiln.Content): `kiln.internal.registry`
(`native/services/content/include/kiln_registry_host.h`), published by kiln-content.dll. Kiln.Host calls
`set_order` with its runtime load order (`[{"mod", "version"}]`, the order players see in the launcher profile; optional
`"registry": true` and, since 0.2.0-dev.31.17, `"side": "server" | "client"` for a one-side mod, whose boot fields the join's
registry fingerprint leaves out; an older kiln-content.dll ignores both) before the
boot phase, and `set_mode` when kiln.json says `"registry": {"stage": "onBoot"}` (`managed/Kiln.Host/RegistryHost.cs`). The
registry stage runs every mod's registry edits in that order; without the table (an older kiln-content.dll) it runs in the mod
folders' order and registry.json says `"orderSource": "folders"`. v2 (32 bytes) adds `read_pass`, a runtime pass's read
without the reading mod's own layers; v3 (80 bytes, 0.2.0-dev.32) adds what runs `Registries.Reauthor` off the world tick:
`epoch`, `read_pass_in` (a pass's read on a worker thread, in one world), `prepare` (the pass's turn parsed, composed, bound
and evaluated off the world thread), `install` (the world thread lands it in one turn), `discard` and `build_report`
(registry.json off the tick); v4 (88 bytes, 0.2.0-dev.32 round 3) adds `gate_reload(mod, phase)`: Kiln.Host says where a mod's
hot reload begins and ends, and kiln-content.dll passes it on to the Gate (`kiln.internal.gate` `mod_reload`), so the managed host
needs no Gate table of its own ([gate.md](gate.md)); v5 (96 bytes, 0.2.0-dev.32.2) adds `balance_revision()`, which moves once
per store batch that changed a balance value (restoration and sync included). Its one other consumer is Kiln.Content's content
sync, which reads it each step while it serves content to send a balance change at once ([content.md](content.md#resident-balance-synchronization));
it takes v5 or any later table of at least 96 bytes and otherwise keeps the periodic export. v6 (104 bytes, 0.2.0-dev.32.17,
host10s) adds `export_revision()`: another value whenever what kiln-content exports for the content sync (or the definitions it
sends with it) may have changed, the same while nothing did; the content sync builds its document again only after it moved
([sync.md](../sync.md#content-sync)). v7 (136 bytes, null-item) adds the four members of a Kiln client's "Missing mod item" report:
`missing_state()` (bit 0 answering, bit 1 overflow, bits 32-63 the lacking set's generation), `missing_index(json)` (the server's
`@kilnItems`), `missing_prepare()` and `missing_list(ids, cap, count)`; Kiln.Content reads them by offset
([content.md](content.md)). Kiln.Host checks the version (1 to 7) and the size it has (24, 32, 80, 88, 96, 104, 136) and logs a mismatch. Besides the core's own two, it is the one internal name the managed host's
`KilnApi` resolves, and only the published table of a Kiln service owner.

This is a reach rule, not a sandbox: it keeps tables that hand out game addresses or Kiln's own lock primitives away from
plugins and from stale or foreign service DLLs. It is no defence against arbitrary native code already in the process,
which can read memory anyway.

```sh
KILN_OUT=/path/to/build native/core/tests/test-service-access.sh   # the kiln.internal.* rule (real api.cpp block, stamped and without build metadata)
KILN_OUT=/path/to/build native/core/tests/test-build-stamp.sh      # the build metadata script (git, overrides, no git, nested export)
```

## Managed rules
- Public API as static classes in namespace `Kiln` (e.g. `Kiln.Teleport`), no pointers in public signatures.
- `Services.Get<T>(name, version)` gives the native table (null = unavailable: throw `KilnUnavailableException`
  naming the capability, `ServiceCaps.Unavailable("kiln.<svc>", ...)`; expose `Available`).
  `Services.RequireTickThread(api)` for game-state calls.
- The contract ([../modding/contract.md](../modding/contract.md)), as `Kiln.Example` and `Kiln.Spawn` show it: rows
  for what can be off beyond the table itself (`ServiceCapRows` with `ServiceCaps.Static` / `Session`, reported at the
  service's start when the service has rows of its own: a startup type in `ServiceTick.AutoStart` whose static
  constructor calls its rows' `ServiceCapRows.Ensure()`, like `GameplayStartup`; a row says "available" exactly when the
  call works, so a hook that can be off is part of it),
  `[RequiresCapability]` on the members that throw for one, `[ServerOnly]` / `[ClientOnly]` and
  `[TickThreadOnly]` / `[AnyThread]` on every member that has a side or a thread, the game's refusal as a result
  record that implements `IKilnResult`, a bus event for every write that changed something (posted through
  `ChangeNotices`, so a handler that writes again cannot loop), and a name of its own for a new shape rather than an
  overload of a released method. `managed/tests/Kiln.Contract.Tests` checks the rules that can be checked by
  reflection and the service's start on fresh assemblies: add the service to `Adopted.cs`.
- Async work: return `Task`/`Task<T>` completed on the tick thread. Anything that holds a mod's delegates or
  continuations must be dropped when that mod unloads: get the caller with `ModContext.CurrentMod` and subscribe to its
  `Retiring` event.
- Mods reference service assemblies with `Private="false" ExcludeAssets="runtime"`.

## Build, deploy, test
```sh
export KILN_OUT=<build dir>          # your own build dir
native/build.sh                                  # all native targets incl. your service
tools/lab/lab.sh new <lab> <port> [--save <savegame dir>]   # once
tools/deploy-server.sh ~/srv/enshrouded/labs/<lab> --policy any --samples  # builds host, services, mods in $KILN_OUT
tools/lab/lab.sh start <lab>; less ~/srv/enshrouded/labs/<lab>/kiln/logs/kiln.log; tools/lab/lab.sh stop <lab>
```
Test mods: `dotnet build mods/tests/<svc>-test -c Release -o $KILN_OUT/mods/<id> --artifacts-path $KILN_OUT/dotnet`;
the deploy copies every mod folder under `$KILN_OUT/mods/`. Offline symbol check:
`python3 tools/sigport/sigdb_check.py sigdb/symbols/server.json <exe>` (merge your `server.d` file into a temp copy, or
extend the tool to read `server.d`).
