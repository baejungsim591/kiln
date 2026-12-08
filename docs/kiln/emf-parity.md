# EMF API parity (EmfApi v49)

kiln-emf (`native/plugins/emf`) hands every EMF mod an `EmfApi` table built on Kiln's services. This page lists
every function of EMF 0.6.22's C API (v49, 144 functions, `sdk/include/emf/emf_api.h`; v41, v42, v45, v48 and v49 added none) and every function of its Lua
API (`docs/modding/lua.md` in matenm/emf-enshrouded), with the Kiln service behind it, the nearest Kiln C# API, and the status.

- **full**: behaves as EMF documents. **partial**: the difference is in the row. **not yet**: Kiln does not carry
  the function; it logs `emf: <mod> called <fn>, not supported (not available on Kiln yet)` once per mod and returns
  EMF's documented failure (false / 0 / an empty buffer / a reason in the request), as EMF's own core does on a game
  build where the feature is off. A callback handed to such a function is never called.
- **tested**: `probe` = the conformance probe (`mods/tests/emf-test/probe`, lab server), `host` = host test
  (`native/plugins/emf/tests/run.sh`), `client` = only a joined player can show it (client checklist in
  [emf.md](emf.md)), `lab-mod` = a shipped EMF mod uses it in the lab check (`tools/emf/lab-check.py`).
- Counts (including enemy-order damage and kiln#142's `ground_at`): **103 full, 39 partial, 2 not yet out of 144.** The v27 prefix has 90 slots (75 full, 15 partial). v28 to
  v40 append 45: twenty-one full (`world_to_screen`; since 0.2.0-dev.31.13 `buff_types`, `buff_type`, `buffs_of`,
  `buff_remove`, `on_buff`, `marker_remove`, `marker_clear`, `marker_unsend`, `enemy_order_cancel`,
  `enemy_move_cancel` and `enemy_moving`; since 0.2.0-dev.32.17 `on_player` and `game_language`;
  0.2.0-dev.32.23 `player_character_name`, `hit_rule_remove`, `path_cancel`, `on_map_click`, `map_markers`,
  `marker_types` and `fog_at`), twenty-two partial (`chat_tell_ex`, `chat_broadcast_ex`,
  `on_hit` since 0.2.0-dev.30.3; since 0.2.0-dev.31.13 `buff_text`, `buff_apply`, `player_view`,
  `marker_set`, `marker_send`, `enemy_order`, `enemy_target` and `enemy_move`; since 0.2.0-dev.32.17
  `item_name`; 0.2.0-dev.32.23 `path_find`, `map_action`, `map_cursor`, `remove_building`,
  `on_hit_before`, `hit_rule_add` and the three door functions; 0.2.0-dev.32.24 `ground_at`) and two not yet
  ([the table below](#v28-to-v40-emf-063-to-068)). v43 to v46 append 7: five full, two partial and none not yet
  ([their table](#v43-to-v46-emf-0613-to-0614)). v47 appends 2, both full (`spawn_facing`,
  `find_wall_ex`; [v47](#v47-emf-0619)); v48 and v49 append none ([v48](#v48-emf-0620), [v49](#v49-emf-0622)). Counts are C table slots, not
  grouped rows or attribute constants.
  The two attribute slots remain partial because the XP/level ids use the queued progression path below. The four
  chat line slots remain partial: plain lines now use each recipient's own speaker and SYSTEM lines have none,
  but line budgeting retains the differences below; a plain broadcast cannot address a
  connection before it has a player entity. Full means
  the implemented contract matches EMF; the evidence column separately names host, server and pending client checks.

API 27 messages use EMF's official `#!emf1` chat wire. Kiln peers can speak to EMF peers without Kiln's own network
protocol. Host checks use the upstream wire peer; the dedicated-server API probe checks the five functions. Two mixed
server boots (dev.20) loaded unmodified Lua 1.19, Beastmaster 1.13 and ShroudForge once each. Those boots do not verify
a joined player's handshake, hidden chat, taming, portraits, UI or multiplayer behaviour. See
[emf-network.md](emf-network.md), which also has the mod check on join (EMF 0.6.3).

## Version negotiation

One table, `version = 49`, `size = sizeof(EmfApi) = 1160`. Slots are only appended (v22 at
byte 592, v23 616, v24 624, v25 648, v26 672, v27 688, v28 728, v29 736, v30 752, v31 776, v32 808, v33 864, v34 920,
v35 952, v36 992, v37 1000, v38 1016, v39 1040, v40 1064; v41 and v42 appended nothing; v43 1088, v44 1096; v45
appended nothing; v46 1120; v47 1144; v48 and v49 appended nothing). Every earlier prefix is unchanged. A mod's `mod.json` `"emf": N` above 49 is refused
("needs EMF API vN"). Mods built with EMF's C++ SDK also check
`api->size >= sizeof(EmfApi)` of their own header and do not start on a smaller table, whatever they then call: this
is why Kiln serves the whole table although it does not carry every function yet. A mod built for EMF 0.6.3 or
later, EMF's Lua host among them, did not start on Kiln's earlier 728-byte table; one built for EMF 0.6.13 or 0.6.14
(EMF 0.6.14's Lua host 1.39, Night Raids 1.2 and Villager Jobs 1.5.2 among them) did not start on the 1088-byte v42
table ("this mod was built for EMF API v46; the core is v42"). `emf::has_v45()` and `emf::has_v48()` go by the
version (v45, v48 and v49 did not grow the table), so the table now says 49. The table is a shared, immutable prefix-compatible view; it is not shrunk for an
older mod. EMF 0.6.19 SDK mods (Lua 1.40, Night Raids 1.3.0 and Beastmaster 1.19.0) need the new
1160-byte v47 table, replacing the 1144-byte v46 table that refused them. EMF 0.6.20's SDK mods (its `lua` mod 1.41,
which runs Beastmaster 1.20.0) check for the same 1160 bytes. Since 0.2.0-dev.30.8 the table says 48: a `mod.json`
with `"emf": 48` loads, `has_v48()` is true, and Lua 1.41's `as` option gets `nil` instead of a script error. This is
ABI acceptance, not a gameplay check of those mods.
Structs passed in are read up to their `size` field (EMF's `api_sizes.h` rules): an `EmfUiWidget` array is walked by
`widget_size` (44..4096 bytes, at most 256 widgets), and a v24/v25 mod's 56-byte widgets read `icon`, `fps` and
`height` as 0. A v36 to v46 request (`EmfRemoveBuilding`, `EmfEnemyOrder`, `EmfMoveOrder` for `enemy_move` and
`villager_move`, `EmfBreakBlocks`) whose `size` is smaller than EMF's minimum (144, 120, 128 and 160 bytes) is refused
untouched, as in EMF. v41's `EmfMoveOrder.stuck_seconds` (136 bytes) is read by `enemy_move` when the order's `size`
covers it (since 0.2.0-dev.31.13; a v40 mod's 128-byte order gets the 15 s default and nothing past `why` is read);
v42's `EmfPathResult.doors` is NULL for walking-only results.
`path_find` copies 52/56/60-byte query prefixes without reading past `size`, carries creature calm/Guard profiles
and jump/door/swim moves through the extended native service, and delivers the 48-byte result with used planning
values and per-point doors. Unknown states and Guard without an enemy profile refuse without a walking fallback. v45's `EmfBlockInfo.world` (40 to 44 bytes) is written only when covered by the caller's size; the block
queries and `EMF_BREAK_WORLD` are translated onto `kiln.build` since 0.2.0-dev.30.6. v46's
`EmfMoveOrder.hold_seconds` (in `pad2`'s place, still 136 bytes) and `EMF_MOVE_HOLD` are carried by
`villager_move` using normal owner-scoped GoTo commands, not routine holds or forced wakeups.

## C API

| EMF function (since) | Kiln implementation | Kiln C# equivalent | Status | Tested |
|---|---|---|---|---|
| `log` (1) | `kiln.log` under `[emf:<mod>]` | `Logger` | full | probe |
| `server_world`, `client_world`, `world_kind` (1) | core worlds | `Kiln.World`, `Kiln.Client` | full | probe |
| `world_tick`, `ecs_time_ns` (1) | core tick info | `TickEvents` | full | probe |
| `singleton` (1) | core singleton map | `Kiln.Api` game types (singletons) | full | probe |
| `local_player` (1) | `kiln.client` | `Kiln.Client` | full | probe |
| `get_component` (1) | `kiln.world` component / the game's GetComponent | `World.TryRead<T>` | full | probe |
| `for_each_entity` (1) | the storage's entity map | `World.Find` | full | probe |
| `on_tick`, `run_on_world` (1) | Post of each world's step | `TickEvents` / `Scheduler` | full | probe |
| `resolve`, `hook` (1) | EMF signature name → Kiln sigdb (`sigdb/symbols/*.d/emf.json`) | `Kiln.Hooks` | full | probe |
| `hook_program` (1) | `kiln.types` runner pre/post callbacks | `GameSystems.Hook(name, before, after)` | full | host; server probe |
| `register_program`, `register_program_def` (2/16) | `kiln.world` programs: server world; `EMF_WORLD_CLIENT` through `register_program_world` (since 0.2.0-dev.29, host tests only) | `Kiln.Api` ECS programs | partial: the client world is built and not yet run in a real game (guided check `programs.client-emf`); refused at the call on a dedicated server, as before | probe |
| `spawn`, `destroy` (2) | `kiln.spawn` | `Kiln.Spawn` | full | probe |
| `spawn_ex` (12) | `kiln.spawn` components copied into the spawn request | `SpawnOptions.Components`, `SpawnComponent.Of` | full | host; server probe |
| `on_save`, `on_load` (2) | `kiln.saves` events | `Kiln.Saves` events | full | probe |
| `emit_event` (3) | the game's emitter (as `kiln.gameplay`) | `Kiln.Gameplay` | full | probe |
| `read_events` (3) | `kiln.world` programs v2, multiple event inputs | `Kiln.Api` ECS programs with multiple event inputs | full | host; server probe |
| `on_event` (4) | one `kiln.world` program per event type and world kind (`emf_ev_<Event>`, client world `emf_evc_<Event>`, delivered after that world's step on its thread) | `Events.On<T>` (service events) | partial: the client world is built and not yet run in a real game (guided check `programs.client-emf`) | probe |
| `for_each_item`, `find_item`, `item_info` (5) | `kiln.items` catalog | `Kiln.Items` | full | probe |
| `give_item` (5) | `kiln.spawn` pickup | `Kiln.Items` | full | probe |
| `register_command`, `command_reply` (6) | players' chat (`kiln.chat`) + `emf/commands.txt` | `Kiln.Chat` commands | full | probe, lab-mod |
| `get_template_component` (7) | the game's GetTemplateComponent | `Kiln.World` | full | probe |
| `item_data`, `set_item_max_stack` (7) | `kiln.content` | `Kiln.Content` | full | probe, lab-mod (big_stacks) |
| `write_memory` (7) | private data pages only | `Kiln.Hooks` | full | probe |
| `program_singleton`, `program_read_other` (8) | `kiln.world` iterator slots | `Kiln.Api` ECS programs | full | probe |
| `put_items` (8), `put_items_ex`, `take_items` (11) | `kiln.items` transactions | `Kiln.Items` | full | probe |
| `server_session` (9) | core session | `Kiln.World` | full | probe |
| `wheel_open` (10) | `kiln.ui` radial wheel; server refusal as EMF | `Ui.OpenWheel`, `UiWheel` | full | host; client drawing, mouse/keyboard/gamepad selection pending |
| `notify` (10), `hud_set` (12) | `kiln.ui` overlay | `HudLine` (`Kiln.Ui`) | partial: a server keeps HUD lines and logs notes | client |
| `setting_declare/_int/_float/_text/_set`, `on_setting_changed` (13) | kiln-emf (`<configDir>/emf/<id>.ini`) | `ModConfig` | full | probe |
| `mod_info`, `mod_info_at` (13) | kiln-emf | `ModEntry` | full | probe |
| `find_pattern`, `hook_pattern`, `hook_address` (14) | on-disk scan; the detour is a kiln.hooks v2 raw link owned by `emf:<id>` (newest first, also against Shroudtopia's detours, and before Kiln's own links; outside the exe, or when kiln.hooks has no free target slot: plain safetyhook) | `Kiln.Hooks` | full | probe, lab-mod (loot_scale) |
| `game_build` (14) | Kiln's verified build records | `Diagnostics` | full | probe |
| `command_sender` (15), `register_command_ex` (17) | `kiln.chat` | `Kiln.Chat` | full | probe |
| `program_write_other` (16) | `kiln.world` programs v2, declared other-entity writes | `EcsProgramContext.TryWriteOther<T>` | full | host; server probe |
| `attribute_get`, `attribute_add` (18) | `kiln.combat` health, stamina and mana; v22 ids through `kiln.progression` | `Attributes.Get/Set/Add`, `PlayerProgression` | partial: health/stamina/mana supported; XP/level timing and limits below | probe; host |
| `damage` (18) | `kiln.combat` hit | `Kiln.Combat` | full | probe |
| `chat_tell`, `chat_broadcast` (19) | `kiln.chat.say_by` (legacy `say` fallback): each recipient is the speaker of their own private copy, as on EMF (`Ember: Welcome!`), never one player's name broadcast to everyone. Local host: `kiln.ui` notification, as EMF's host path. Calls made off the tick thread retain their package owner and world/session until delivery. Native send errors return false synchronously (queued calls are accepted, later failures logged). | `Chat.Tell`, `Chat.Broadcast` | partial: plain broadcasts skip connections with no spawned entity (native `say` needs one); failed sends still spend the reserved line budget (EMF returns it). The existing budget is rolling, 30 lines per 10 s for every mod; EMF uses a fixed window and allows the Lua host 120. Host notification drawing uses Kiln's overlay, as `notify`; no in-game check. | host `tests/chat_test.cpp` (plain tell/broadcast, queued delivery, legacy services, local host, line rules and budget); earlier probe/lab-mod evidence is for nameless notices, not this change |
| `player_name`, `on_chat` (19) | `kiln.chat` | `Kiln.Chat` | full | probe, lab-mod (herald) |
| `request_save` (19) | `kiln.saves` | `Kiln.Saves` | full | probe |
| `teleport` (20) | `kiln.world` teleport | `Kiln.World` teleport | full | probe |
| `world_setting_get/_set/_reset/_info`, `on_world_setting_changed` (21) | `kiln.settings` | `Kiln.Settings` | full | probe, lab-mod (server-admin) |
| `player_xp_required` (22) | `kiln.progression` `xp_for_level` (cached per session, any thread) | `PlayerProgression` | full | probe |
| `player_level_cap` (22) | `kiln.progression` | `PlayerProgression` | full | probe |
| `player_level_set` (22) | `kiln.progression` SET_LEVEL + SET_EXPERIENCE | `PlayerProgression` | partial: level queued for the next server step, even in a world callback (EMF: at once there); nonzero XP is a second request after the level result (several steps later), suppressed if superseded or the session/level changed | probe (refusals), host |
| `EMF_ATTR_XP_PENDING` / `_XP` / `_XP_REQUIRED` / `_LEVEL` (22) | `kiln.progression` get / ADD_EXPERIENCE | `PlayerProgression` | partial: pending XP is queued, at most 100,000,000 per call (`kiln.progression`); reads require the server thread | probe (refusals), host |
| `change_component` (23) | kiln-emf's `emf_components` program on `kiln.world` (`queue_add` / `queue_remove`), EMF's list and queue | `Kiln.Api` ECS program `QueueAdd` / `QueueRemove` (low level) | full | probe, host |
| `window_open`, `window_update`, `window_close` (24) | `kiln.ui` ImGui window, capture, keys | `UiWindow` | partial: plain ImGui look; fixed width, content-following height capped at 85% of the frame (scrolls past it) on size-constraint-capable kiln.ui; older UI keeps appearing-only sizing; movable, appearing-only Kiln placement/settings retained rather than upstream pinning; left/right clicks implemented; refused on a dedicated server (as EMF) | probe (server refusal), host, client |
| `spawn_offer` (25) | `kiln.spawn` + the offer below | `Offers.SpawnWithOffer` | partial: the prompt appears a step or two after the spawn | probe |
| `offer`, `offer_remove` (25) | the three offer components through `emf_components`; `InteractionAcceptedEvent` listener | `Offers.Add/TryAdd/Remove` | full | probe (components), host, client (the prompt, the accept) |
| `image_load` (26) | `kiln.ui` `image_load` (PNG frames), EMF's limits and paths; encoded files also limited to 64 MB | `UiImage` | partial: encoded-file limit in addition to EMF's decoded-pixel limit | host, client |
| `offer_active` (25/26) | kiln-emf's offer registry | `Offers.IsActive/Status` | full | probe, host |
| `net_channel` (27) | upstream EMF channel registry, caller ownership and version checks | `Network.Channel` (Kiln wire; not the EMF protocol) | full | host wire/ownership checks; server probe |
| `net_to_server` (27) | EMF wire on host loopback or the game's client chat outbox | `NetChannel.SendToServer` (Kiln wire) | full | host + production client-detour fixture; joined-client check pending |
| `net_to_player` (27) | EMF wire through `kiln.chat`, checked peer/channel | `NetChannel.SendTo(player, message)` (Kiln wire) | full | host upstream-peer interop; server probe; joined-client check pending |
| `net_to_players` (27) | EMF wire to every compatible peer | `NetChannel.SendToAll` (Kiln wire) | full | host; server probe; joined-client check pending |
| `net_peer` (27) | EMF peer/channel-version snapshot | `Network.PeerOf`, `NetPeer.HasChannel` (Kiln peers; presence only) | full | host; server probe |

## v28 to v40 (EMF 0.6.3 to 0.6.8)

What a mod gets from each function EMF added after 0.6.0. "Answer" is the value a mod sees from a function Kiln does
not carry yet. Host tests check every answer (`tests/glue_test.cpp`, `test_v40`; the v32 buffs and v35:
`tests/buffs_test.cpp`; the v33 markers: `tests/markers_test.cpp`; the six order functions: `tests/orders_test.cpp`); the probe checks them on a dedicated server.

| EMF function (since) | On Kiln | Status | Tested |
|---|---|---|---|
| `chat_tell_ex`, `chat_broadcast_ex` (30) | Flags 0: the v19 typed/private-per-recipient path above. `EMF_CHAT_SYSTEM`: `kiln.chat.send_by` (legacy `send` fallback), a notice with no speaker and visible with text chat off. Local host: the same notification path as v19, for either flag. Unknown flags refuse without sending, queuing or consuming budget. Mode, package owner and world/session survive a queued call. | partial: the v19 line-budget and unspawned-connection differences above (the last applies only to flags 0). No live rendering check. | host `tests/chat_test.cpp` (both modes, per-recipient identity, owned/legacy services, refusals, local-host notifications and stale queued worlds); prior probe evidence covers the previous adapter |
| `world_to_screen` (33) | `kiln.render`'s camera: display pixels, false behind the camera or before a frame. False on a dedicated server. | full | host; client |
| `on_player` (28) | Since 0.2.0-dev.32.17. EMF's roster on the server world ([below](#players-on-kiln-v28)): `kiln.players`' list (account, and `KILN_PLAYER_IN_GAMEPLAY` for "ready to play"; the host, the local player on a hosted world, at once, whatever that flag says for them), read at most every 250 ms while a callback is on; nothing before the world's load (`kiln.saves`' LOADED), then everyone there 1 s after the first step that follows it, the host first; left when the account's entity is gone (back as another entity: left, then joined); died from kiln-emf's own EntityDiedEvent relay, the killer the root source of the last HitEvent on them within 10 s (not themselves). A callback added later is told who is there at its next step; a faulting one is switched off. False for a null callback, and on a game build where `kiln.players` cannot tell when a player's game is ready (capability `players.gameplay` off; the reason is logged). | full ("died" also for a mod that calls it after the worlds started, where EMF gives only joined and left) | host (`tests/players_test.cpp`); probe (the call on a dedicated server; joins and deaths need a joined player, not run yet) |
| `item_name` (29) | Since 0.2.0-dev.32.17. `kiln.content` `item_name`: the name the game shows (its text pool, Kiln's texts of new items first) in the language shown, EMF's cleaning (markup out, `<u+XXXX>` in, trimmed, 255 bytes), cut between characters, the whole length returned. Flags 0: English where EMF's screens cannot draw the script; on Kiln those are `kiln.ui`'s overlay, which draws Chinese, Japanese, Korean and Cyrillic once `kiln.ui` reports that language's glyphs ready, and Thai never. `EMF_ITEM_NAME_GAME_TEXT`: the language shown always. 0 on the dedicated server, before the game's text is known, for an item without a name or an unknown item, and without a world. Any thread. | partial: for a few steps after a language change (while Kiln copies the names on the main thread) it answers 0, as before the game's text is known; a Cyrillic name on EMF's screens is English until `kiln.ui` has the Cyrillic glyphs (EMF's own fonts have them) | host (`tests/text_test.cpp`); probe (0 on a dedicated server); client check pending |
| `game_language` (29) | Since 0.2.0-dev.32.17. `kiln.content` `text_language`: the language the game's texts come in (the selected one while its table is loaded, else the fallback, En_Us), its keen::LanguageId, and EMF's code from the game's reflection ("en_us", "es_419"). 0 and "" on the dedicated server or before the game's text is known. | full | host (`tests/text_test.cpp`); probe (0 on a dedicated server); client check pending |
| `player_character_name` (30) | Upcoming native service: `kiln.players.character_name`, the game's custom character text through kiln.items' qualified string-table read, never the platform name. Current server world on its own thread; buffer size at least 2. Unknown/invalid text clears the buffer and returns false; a known truncated name returns true with only whole UTF-8 characters. Missing native slot/reader logs unavailable. Lua `world:character_name` gets the same text or nil. | full | production adapter `tests/character_name_test.cpp` (17 checks); owning service `native/services/players/tests/character_name_test.cpp` (64 checks, ASan/UBSan); no live-player check |
| `on_hit` (31) | Since 0.2.0-dev.30.3. The game's HitEvents of the server world, as EMF's core takes them: kiln-emf's own relay program for HitEvent (the one `on_event` uses: a `kiln.world` SYSTEM program, host only) copies them in the step, and after the step, on the tick thread, each becomes EMF's `EmfHit`: attacker = root source, part, target = root target (else the part), amount and stamina (positive = damage), the game's flags (`EMF_HIT_KILLED` on the killing blow), damage types, attack kinds, weapon category, program, impact, reaction, target faction, position; `health_before` -1; `health_after` = `kiln.combat` `health()` of the part, else of the target; `weapon_item` = the weapon entity's ItemState `itemId`, where kiln.types puts it on the running build (0 on a build without it); `from_mod` = a `damage()` hit (kiln.combat's impact ids, so a Kiln mod's damage counts too). Terrain and building hits are never passed. At most 16 callbacks, null refused; a faulting callback is switched off. A call before the worlds are set up is kept (EMF: any time). | partial: native environment observations now arrive after the step for actual decreases in fall_damage_infliction, fog_resistance_update, bodyheat_depletion and oxygen_update. Missing/disabled wraps omit those kinds (active mask/reason exposed); a managed-held fall released later outside its program is not observed; unknown reflected fog provenance omits the instant flag. `health_after` of a placed object whose Health is gone remains -1 (EMF: its maximum). No live environment check. | host (`tests/hits_test.cpp`, including 13 environment checks; native `environment_damage_test.cpp`, 50 checks); probe (entity hits only, lab: passed 2026-11-21, the Vukah killing blow reached `on_hit` with `EMF_HIT_KILLED`) |
| `on_hit_before`, `hit_rule_add` (31) | Upcoming `kiln.combat.hit_subscribe`: worker-safe copied health, item and classification facts, rules first then callbacks in registration order. Amount/stamina/reaction and whole-hit cancellation write back inline, once at the first handling part. Native protections still take priority. No managed listener is replaced. | partial: entity hits only; any rule requesting environment kinds is refused whole. Before callbacks cannot use tick-only APIs. | production `tests/hits_test.cpp before`; native `combat/tests/inline_hit_test.cpp` (118 checks, ASan/UBSan); no live hit check |
| `hit_rule_remove` (31) | Removes an installed rule by id, any thread; false if unknown or already removed, as EMF. | full | `tests/hits_test.cpp before` |
| `buff_types`, `buff_type` (32) | Since 0.2.0-dev.31.13. The world's BuffRegistry collection (the game's buffs and kiln.gamedata's buff clones), any world kind, any thread: each record read field by field where this game build keeps EMF's fields (kiln.types, since 0.2.0-dev.32.16; [below](#buffs-on-kiln-v32)). 0 / `false` when the collection cannot be read, or when sigdb `gamedata/buffreg.collection` or one of the fields is not on the running game build (kiln.log says which, once). | full | host (also native Windows); probe (not run yet) |
| `buffs_of` (32) | Since 0.2.0-dev.31.13. `kiln.playerstate` `buffs()` (BuffContainer and each buff entity's BuffNetworkData; players, creatures, NPCs) on the world's own thread, in slot order with each buff's place in its slot group; time left against the world's ECS time, -1 while BuffNetworkData has no end. A client world answers 0: BuffContainer is a server component (EMF reads the same component there). Another thread: 0. | full | host (also native Windows); probe (not run yet) |
| `buff_remove` (32) | Since 0.2.0-dev.31.13. The game's `removeBuff` native (what the game's own programs call: the buff entity, its effect and HUD icon go) in kiln-emf's Impact program through `kiln.abilities`, on the game's generic impact entity spawned at the target (`kiln.spawn`). Queued from any thread, started in the server's next Pre (16 a step, 64 waiting); `done` once, after the step on the server thread: REMOVED (`cleansed` 1, the instance taken) or REFUSED (`the target does not have it`, a target not in the world, a world that closed, 120 steps without an answer). False at once (logged): not the server world, entity or type 0, an unknown type, 64 waiting, `kiln.abilities` without its instance hooks on this build. Before a world has loaded its ImpactRegistry a request waits up to 60 steps. | full | host (also native Windows); probe (refusals, not run yet); in-game check pending |
| `buff_apply` (32) | Since 0.2.0-dev.31.13. The game's `applyBuff` native in kiln-emf's second program, as `buff_remove`, with the duration (0 = the type's default) and the source (0 = the target) as the impact's root and faction; then the target's buffs are read back (EMF's check: the game answers "ok" without giving to an excluded faction). APPLIED with the new buff entity, or REFUSED with EMF's reasons. | partial: an `item` now uses the appended owned `kiln.abilities.buff_apply_item` request, connecting the game's actual ItemId argument without consumption; older tables refuse. The source's stats still reach the buff only as the impact's root, not copied as EMF's own ApplyBuffCtx does. | production `tests/buffs_test.cpp` (195 checks plus client/server modes); native `abilities/tests/buff_item_test.cpp` (20 checks) and full owning-service host suite; managed wrapper validation; actual food stats/time/save/replication unverified |
| `buff_text` (32) | Since 0.2.0-dev.31.13. The type's name or description tag through `kiln.content` `text()`, the game's own lookup (Kiln's texts of clones first) in the player's language, cut to whole UTF-8 characters. On the game's main thread at once; on another thread the copy of what the main thread looked up, a new tag looked up at the next client step. False on the dedicated server. | partial: off the main thread the first call for a tag answers false, and after a language change the old text until the next client step | host (also native Windows); client check pending |
| `on_buff` (32) | Since 0.2.0-dev.31.13. After each server step on its thread: every in-game player's (`kiln.players`) buffs through `kiln.playerstate`, compared with the step before (EMF's diff: APPLIED, REFRESHED when an end moves on by more than 1 s, REMOVED with `cleansed` / `replaced`; the first sight says nothing). At most 16 callbacks; a faulting one is switched off. On a joined client nothing is called (no server step there), as on EMF. | full | host (also native Windows); probe (registration, not run yet) |
| `marker_set` (33) | Since 0.2.0-dev.31.13. `kiln.markers`' local store (`set_local`) of the client world, under the mod's own namespace `emf:<id>`: [markers on Kiln](#markers-on-kiln-v33-and-v47s-bar) has the mapping. False on the dedicated server (it draws nothing, as EMF), for EMF's bad ids and numbers, without a client world, or over Kiln's limits. | partial: 0.2.0-dev.32.23 adds native world glyphs/pictures, distance and a graphical bar; compass remains Kiln's strip, no minimap; no limit on a mod's markers or on all of them since 0.2.0-dev.32.24 (128 and 512 before; EMF 256 and 1024); a mod's markers end with the client world (EMF keeps them across worlds) | host (`tests/markers_test.cpp`); probe (dedicated-server answers; not run yet) |
| `marker_remove`, `marker_clear` (33) | Since 0.2.0-dev.31.13. The mod's own markers on this game (`remove_local`, `clear_local`): false / how many it had. | full | host; probe (not run yet) |
| `marker_types` (33) | 0.2.0-dev.32.23: ascending unique ids observed in this client world's own `kiln.markers.map.game_rows_detail`, filtering entity-zero rows and remembered across steps (up to EMF's 256) and cleared on world stop. Includes fast-travel types if observed, independent of icon-catalog readiness; dedicated server: 0. `flags` and `name` zero, matching upstream's implementation rather than catalog metadata. | full: uses the v3 detailed snapshot; missing identity capability returns 0 rather than guessing | host (`markers_test.cpp`, `test_types`); no client run |
| `marker_send` (33) | Since 0.2.0-dev.31.13. `kiln.markers`' server layers (`send`): player 0 = the broadcast layer (also players who join later), else that player's own value; a followed entity is a server anchor, so the player sees it move where their game does not know it. Answers how many players with Kiln it reached; players without Kiln get nothing, as EMF's answer for players without EMF. At most 256 a call; bad markers are left out. Off the server's tick thread: carried out at the next server step, in order, answering 0. | partial: the receiving game needs Kiln 0.2.0-dev.31.12 or later, not EMF (EMF's `emf/markers` channel is not spoken: a player with EMF but no Kiln sees none); 128 per mod per player, 512 per player in total (limits of the marker link; per player since 0.2.0-dev.32.24, 128 per mod across all players before; the broadcast, player 0, counts for every player; no limit in all since 0.2.0-dev.32.24, 1024 before); the drawing differences of `marker_set` | host; probe (not run yet); client (a joined player sees them) |
| `marker_unsend` (33) | Since 0.2.0-dev.31.13. One player: their own value goes (`unsend`); a marker sent to every player is hidden from that game (`suppress_sent`) until it is sent to every player again. Player 0: from every game (the broadcast and every player's own value or hiding). How many players it reached. | full | host; probe (not run yet) |
| `map_cursor` (34) | Project the current OS pointer through `kiln.map.cursor` on an open, session-matching map. A refused query leaves both outputs untouched. Older native tables without this slot use the last frame's saved cursor instead. | partial: Kiln requires the game window in front and a map frame no more than 120 ms old. Upstream uses the game window even without focus and accepts an open-map observation up to 250 ms old. At 121–250 ms, or with the pointer over an unfocused map, Kiln can therefore return false where EMF returns coordinates. | host (`map_test.cpp`, `test_cursor`, `test_current_cursor`; `ui_map_test.cpp`, stale view and unavailable window); upstream `api_map.cpp`, `marker_capture.h` and `overlay/input_hook.cpp`; no client run |
| `on_map_click` (34) | 0.2.0-dev.32.23: `kiln.ui.subscribe_pointer_press`; left/right mapped to EMF 0/1, Shift/Ctrl/Alt translated, press pixels converted with `kiln.map.view`'s viewport/scale/clip. Inline on the window thread, always passes the press; no world-callback privileges. Null callback or 16 listeners: false; a fault disables only that listener; shutdown unsubscribes outside the registry lock. | full | host (`map_test.cpp`, `test_clicks`); no client run |
| `map_action` (34) | 0.2.0-dev.32.23: owner-scoped `kiln.map.actions` registry; id validation, replacement/removal, default 1000 ms (also upstream announcements below 100 ms) and maximum 10000 ms hold, guarded callback on the server thread with EMF mod/world context and EMF admin rules (the local host always admin). Kiln.Map propagates declarations on `kiln:map.actions`, uses the first action as upstream does, owns Shift-left from press to release, draws progress, cancels on focus/ownership loss, capture, map/session change or teardown, then routes through `MapActionServer.Serve` and its authenticated sender/rate gate. | partial: peers need Kiln with the new native/managed bridge, not EMF alone (no upstream map-action wire); no registration-count cap (EMF documents 16); ring uses Kiln styling. C# programmable hold definitions remain follow-up, not a thin wrapper. | host: `actions_test.cpp` (production EMF adapter + registry), `map_actions_test.cpp` (production native service), `NativeActionsTests.cs` (dispatch, chunks and gesture lifecycle); no client/game run |
| `ground_at` (34) | Since 0.2.0-dev.32.24 (kiln#142). EMF's MIT ground search and service, ported (`ground_model.*`), walked after each server step on `kiln.queries`' voxel rays (the column read of Kiln.Map's `FindGround`: from 1500 m down to -200 m, an origin inside solid is not a surface) under the mod's own frame budget; two readings on different steps within 0.5 m are the ground, readings that keep moving give up after 20 s of monotonic wall time from admission (as EMF, not game time; deadlines are checked on server Post). Where the column is not loaded `kiln.build` is asked for its tiles each step (also with nobody near); still not read after 12 s of the same wall time: FAILED. Water: `kiln.queries` water 0.5 m over the ground, a surface 1 to 64 m over it is water to land on (`water`, `water_y`); unreadable water lands on the ground, as EMF. Water height uses the native sampler's precision (within 1/64 m); an extra owner-budgeted wet test preserves the inclusive 1 m threshold without rounding shallower ponds up. Any thread; answered once on the server world's Post under the mod's context. False at once: no callback, not the server world, x, z outside 0..10 240, no `kiln.queries`. A stopping or replaced server session answers what waits ("the world changed", without world-callback privileges); session identity also protects against a reused world address with no stop event. Unload drops pending and not-yet-delivered results without calling the mod. | partial: since kiln#142 G2 the shroud and the reset box are read through `kiln.queries`' `playable_bounds` and `shroud_sample` (EMF's `fog_check` at six points round the landing, six more at a lake's bed, each until loaded, at most 5 s; EMF's "outside the playable area" refusal at admission and "out of reach" at or over the box's top less 4 m, the box taken once at the request as EMF). Where `kiln.queries` has no `shroud_sample` or the world no fog, `fog` is `EMF_FOG_UNKNOWN` and `deadly` 0 at once (as EMF with its sampler off); where the box is not known (no `playable_bounds`, or the game has not set it in this process) both box checks are skipped, while EMF refuses ground_at ("the world's height limit is not known yet"); never `EMF_GROUND_NOT_LOADED` (Kiln loads the place itself, so no hop height is offered); no limit of 64 waiting (EMF refuses a 65th). | host (`tests/ground_test.cpp`: flat ground, step up, occupied origin, water, nothing found, loading, ray budget, moving readings, the production adapter on fake `kiln.queries`/`kiln.build`, worker-thread admission, session replacement and unload during completion delivery); probe (a spot outside the world refused); since G2 also the box checks and the shroud's state machine (model and adapter on fake `playable_bounds`/`shroud_sample`) and the two `kiln.queries` answers over fake game leaves (`native/services/queries/tests/ground_test.cpp`, `ground_sigdb_test.py` on server 27094742 and client 27093864); no game run yet (lab: Teleports "Teleport here", outside the box, under its top, into deadly shroud) |
| `player_view` (35) | Since 0.2.0-dev.31.13. `kiln.client`'s local player and its CurrentTransform (position, heading from its orientation: 0 north, 90 east), read in the client world on the game's main thread or in the server world on a host's tick thread; `camera_yaw_deg` with `EMF_VIEW_CAMERA` from `kiln.render`'s camera while it is valid; `world_size` 10240 m. Another thread: the copy of the latest client step, kept while a mod asked in the last 10 s. False on the dedicated server, at the menu and before the player is known. | partial: off those two threads the first call (and the first in a new world) answers false; `world_size` is always 10240 (EMF reads it from its fog grid once it has one) | host (also native Windows); probe (dedicated server: false, not run yet); client check pending |
| `fog_at` (35) | 0.2.0-dev.32.23: `kiln.map.fog/fog_read`; a client-Post copy at most twice a second while a mod asked in the last 10 s, then any-thread sampling (north-up, byte / 255). False before the first copy, without a client world, after its stop, on a dedicated server or when unavailable; output untouched. Finite points outside the grid and non-finite coordinates sample 0, as EMF does. Session/generation checks prevent a previous world's copy leaking. | full with 0.2.0-dev.32.23's native `fog_extent` tail: exact unrounded eastern boundary; older native hosts retain the padded-grid boundary difference | host (`map_test.cpp`, `test_fog`, `test_fog_lifetime`, `test_fog_extent`); native unrounded-width case; no client run |
| `map_markers` (35) | 0.2.0-dev.32.23: `kiln.markers.map.game_rows_detail`, the game's original normal map list before Kiln's presentation rules, not Kiln publishers' markers. Counts all available rows up to EMF's 512; fills up to cap, null allowed to count; type 0 and entity 0 skipped; SHOWN for Visible/Completed, not Hidden/Hint; coordinates retained. 0 on a dedicated server or without the native snapshot. | full: the new native entity field provides EMF's exact filter; missing v3/capability returns 0. Lazily available from the next client step, as EMF's captured list. | host (`map_test.cpp`, `test_game_markers`); no client run |
| `canvas_set`, `canvas_draw` (35) | Answer: `false`. Basic kiln.ui drawing exists, but no native service exposes the game's map picture for `EMF_CANVAS_MAP`; full canvas clipping/drawing and minimap marker integration are not implemented. Part 4 remains stopped at the [map-image ownership gap below](#part-4-stopped-native-prerequisites), not replaced by a screen capture. | not yet | host; source trace of native services |
| `remove_building` (36) | 0.2.0-dev.32.23 adapter: native `kiln.build.prop_info/prop_remove_by`, qualified component presence, linked `kiln.items.read`, the reflected placing-item consume flag in `kiln.content`, and owned `kiln.spawn.spawn_item_ex`. Checks precede destruction: server world callback, known prop/UsedItem, never a player or altar, refund player, flags, unreadable/filled inventories, and required drop support/items. Same-step repeats pay once. DROP refunds at the prop +0.5 m; PLAYER queues native give and falls back to a drop on confirmed non-delivery in the same session; an indeterminate inventory fault is never replayed. FORCE spreads contents, splits counts at the game's 65535 pickup limit and preserves gear level/rarity. `refunded` and `why` follow EMF, including true/refunded 0 after a post-destroy refund-drop failure; short requests remain untouched. | partial: native build removal is static-prop-only (it refuses creatures/NPCs even if a mod attached UsedItem); EMF's offer registry notices the removed entity at its next after-step pass rather than being forgotten inline. Native inventory reads also expand virtual links; unsafe/unavailable facts refuse rather than destroy blindly. | production `tests/remove_building_test.cpp` (66 checks, ASan/UBSan); native extended pickup covered by spawn service tests; no live removal/save/replication check |
| `path_find` (37) | `api_paths.cpp` on native `path_submit_ex/path_poll_ex`: copied 52/56/60-byte prefixes, creature calm/Guard profiles, move/jump limits, closed-door exclusion, used plan and per-point door IDs. Owner 0 uses as_entity, otherwise the local/first in-game player. Profiles require a server-world callback; other requests/cancellation may come from another thread. Results once at server Post under the mod context; null callbacks accepted; stopped mods/shutdown receive nothing. | partial: both implementations create the game query in a world program and return OTHER if the command buffer is full. Kiln checks realm-0 grid bounds and the anchor at native admission (off-thread requests wait for Post); unlike EMF it does not impose 32 open queries or eight creates per step. Native stamped identity is retained when present; the existence option admits unstamped EMF anchors. No former native distance/clearance/queue/point quota or implicit 150-step deadline. Caller-selected 10 s timeout, EMF 512-point output prefix, length from start and reaches against the full route remain. An old native table explicitly refuses profiles/nonwalking options. | host: `path_walk_test` (Ex and legacy tables, exact prefixes, Guard/profile fields, all traversals, copied door lifetime, cancellation used plan, cross-thread calls, teardown); native `path_profile_test` and `path_lifecycle_test extended/extended-new`; no game/Lua execution |
| `path_cancel` (37) | Any thread: marks a pending request cancelled, true once; false for an unknown/answered/already-cancelled id. Native cancellation and one CANCELLED result at the next server Post; cancellation wins over an unconsumed native terminal result. | full | host: `path_walk_test` (cancellation and teardown) |
| `door_state`, `door_set`, `door_lock` (38) | Appended `kiln.queries` directional-door service: copied state/side/logic/held flags, queued tracked state + lastChange + swing-side writes; E prompt disabled and held state reasserted each door pass. EMF uses one stable `emf` namespace, as its global lock registry does. All calls require a callback on the supplied server world. Locks restore by place after streaming and reload, not by obsolete entity ids. No open/close sound, as EMF. | partial: a first-world background sidecar load must finish before mutations; saved in config `kiln.doors/<world GUID>.txt`, not EMF's slot file (old EMF lock files are not imported). Restoring an unbound place uses the first eligible door within 0.5 m rather than the nearest; live locks use the individual door id; broken-door places remain pending rather than EMF's near-player forgetting heuristic, so a replacement at that place inherits the lock. | production `tests/doors_test.cpp` (23 checks); owning native `queries/tests/doors_test.cpp` (52 checks, ASan/UBSan, real sidecar round trips); no collider/path/save/replication check in game |
| `enemy_order` (39) | Since 0.2.0-dev.31.13. EMF's checks and `why` texts (server world callback, flags, seconds, damage 0..100000, a player, no enemy AI, a boss, a player's ally without `EMF_ORDER_ALLIES`, no or dead target, 256 orders); a new order on the enemy ends its old one (and takes over its live lease, so an order renewed every few seconds keeps its hold without a gap), a move on it ends (cancelled) once the order holds. Kiln: an AI-on PetCombat lease of `kiln.creature_control` on the enemy (the broker's refusal is the `why`: "creature control: Busy: ..."); once the lease is Active, `kiln.creatures` holds the target as its pick (`target_prefer`: SelectedTargets slot 0, the game's next target change at "never", re-asserted every Pre) and sends the game's AddThreatTargetEvent (threat 100, again every 3 s while it is out of its fight with the target). Since 0.2.0-dev.32.23, positive `damage` installs a shared EMF entity-hit rule (attacker = enemy, target = ordered target, scale 1, add = damage, kinds 0, healing 0): a bonus on every matching hit, including non-healing base damage 0 (blocked/parried hits still do not write health damage). Damage 0 installs no rule. Every order-ending/replacement path removes its own rule, including replacement by a move, mod disable/failure and world/plugin teardown. A full shared 64-rule pool or unavailable before-hit seam refuses before replacing the old order. Ends: its time, the target gone or dead, the enemy dead, gone, a player or a player's ally without the flag, cancel, the broker ending the lease, the mod stopping, the world closing; then the hold is let go and the lease and binding released. While a higher lease holds the body (a ride) nothing is held; it is held again on resume. The fight states, Guard and PlayerAlly the rules compare are read by name from the running build's reflection (`kiln.types`: `keen::enemy01::State` Combat, ControlledByAttack, Hit, Circling, BlockProjectile, Stunned, Falling, Landing, Guard; `keen::FactionType` PlayerAlly; since 0.2.0-dev.32.16, before compiled in): a build without one of them refuses orders and moves alone, "enemy orders are off (keen::enemy01::State.Stunned is not on this game build)". | partial: the hold starts with the lease Active (the next step), not at once; the threat stands in for EMF's alarmed aggro entry and Combat state (an enemy at rest goes to Combat on AddThreatTargetEvent, docs/re/creatures.md §11, lab); EMF's Combat to Idle when the order ends without a pick is not written (the game picks again) | host (`tests/orders_test.cpp`, `test_order_damage`: per-hit bonus/zero, matching, every cleanup path, full-pool refusal and package isolation; default and renumbered builds, ASan/UBSan); no live hit/Lua check |
| `enemy_order_cancel` (39) | Since 0.2.0-dev.31.13. At once inside a world callback on the server world, else at the next step; false for no such order. | full | host; probe |
| `enemy_target` (39) | Since 0.2.0-dev.31.13. `kiln.creatures` inspect: SelectedTargets slot 0, 0 for nothing or no creature. | partial: the server world on its thread only; a joined client's world, or another thread, answers 0 | host; probe |
| `enemy_move` (40) | Since 0.2.0-dev.31.13. EMF's checks and `why` texts (flags, 1..16 points copied under a guard, arrive 0.5..50 with 0 = 2, seconds 0..3600, v41 `stuck_seconds` 2..120 with 0 = 15, a player, no enemy AI, a boss, a player's ally without `EMF_MOVE_ALLIES`, dead, 256 moves, no waypoint). Kiln: an AI-on EngineGuard lease of `kiln.creature_control` (another owner's pet lease on the body: Busy, refused with the broker's reason); EMF's hidden waypoint (the TestTransform template) spawned through `kiln.spawn` at each point; once the lease is Active, the game's guard order on it (StartGuardingEvent through `kiln.creatures`), sent again every 3 s while it is not guarding the waypoint. Arrive: within `arrive` across and `arrive` + 2 m up or down, or, once it guards the waypoint, within its guard distance + 1 m (it stops short). Statuses as EMF: ARRIVED, STUCK (no metre closer for `stuck_seconds` while not fighting; a vanished waypoint placed again 3 times; the broker ending the lease, e.g. BodyNotReady), TIMEOUT, GONE (dead, despawned, a player, an ally without the flag, the body gone), CANCELLED (cancel, a new move or enemy order on it, world NULL when the world closes). Afterwards it guards whom it guarded before (a tamed beast: its owner), else its home is the last point (`kiln.creatures` home, no layer). The callback runs once, after the move is gone, and may start another. The states it compares come from `kiln.types` by name, as for `enemy_order` (a build without one: "move orders are off (...)"). | partial: `EMF_MOVE_PEACEFUL`/`_ALL` now use synchronous native calm attributed to the requesting EMF mod while the move owns Active control (player-only checks PlayerState; ALL clears nonplayers too); readiness refusal is explicit and a later calm failure ends STUCK; v49 `EMF_MOVE_CLEAR` uses `kiln.build.find_wall` (building blocks only, feet + 1 m at both ends): a blocked or unreadable line is not arrival, so the normal stuck/timeout rules still apply; without that service the request is refused before reading points; `EMF_MOVE_HOLD` gets EMF's "EMF_MOVE_HOLD is for villager_move"; the guard order goes out with the lease Active (the next step); a roaming or sleeping creature is not put in Idle first (EMF writes it: such a creature may finish its roam step before it walks); the guard distance is the template's `guardSetup.targetDistance` x 1.2 (the upper end of the game's random factor), not the creature's drawn value; the guard given back goes out as an event (a step later; EMF also writes `guardEntityId` at once) | host (`tests/orders_test.cpp`); probe (refusal) |
| `enemy_move_cancel` (40) | Since 0.2.0-dev.31.13. CANCELLED: at once inside a world callback on the server world, else at the next step; false for no such move. | full | host; probe |
| `enemy_moving` (40) | Since 0.2.0-dev.31.13. The move's id, 0 when it is not moving (a move cancelled for the next step already answers 0); any thread. | full | host; probe |

A mod that registers a callback through a function that is not carried and ignores the `false` runs without that
feature and without an error of its own: the one log line and `state/emf.json` `unsupported` are where it shows.

### Hits on Kiln (v31)

`on_hit` observes; it cannot change a hit (`const EmfHit*`, as in EMF). What it costs: the HitEvent relay is
registered only when an EMF mod is loaded, and while no `on_hit` callback is on it does not read the game's event
queue (one call per server step). A game without EMF mods registers nothing. A joined player's game sees no hits, as
on EMF (the relay is a host-only program).

The record is read at EMF's offsets. At start kiln-emf checks them against the game build: the reflected size of
`HitEvent` (248 bytes) and kiln.combat's sigdb captures `combat/hit.flags` and `combat/hit.health_change`. On a build
where one differs, `on_hit` answers `false`, as on EMF where HitEvent is not usable. `kiln.log` says
`on_hit: the HitEvent layout differs: ...`, and a mod that registered earlier gets `on_hit: no hits will arrive (...)`.

Changing an entity hit now uses the appended multicast `kiln.combat.hit_subscribe` / `hit_unsubscribe`, independent
of the existing managed listener and its one-step hold. Native combat owns all worker reads: reflected HitCandidate,
CombatFlags.handleHits, ItemState.itemId and template Destructible.maxHealth, qualified against its existing sigdb hit
captures. Missing facts turn `combat.before_hit` off with a reason. Rules run first (EMF's validation, matching, ordered
scale/add, healing, minimum health, cancellation, 64-rule limit), then up to 16 guarded callbacks. A fault disables only
that EMF callback. Mutable fields are amount, stamina, reaction and cancel; other fields are observations only.
The callback has the package context but is not a world/tick callback: do not call tick-only APIs from the impact worker.
Native subscriptions are drained before host unload, without holding a callback-registration lock while waiting.

Enemy-order integration (0.2.0-dev.32.23, `emf-dmg`) uses the same validation, rule pool and before-hit subscription as `EmfApi.hit_rule_add`, with
`size = sizeof(EmfHitRule)`, attacker = the ordered enemy, target = the order's target, scale = 1,
add = the requested damage **bonus**, kinds = 0 (entity hits), healing = 0. This is additive on each matching hit,
not a replacement damage value (upstream `core.cpp:1438-1447` constructs exactly this rule); damage 0 installs none.
The order reserves its slot before lease admission. A refusal drops the reservation without exposing the bonus to
impact workers. On acceptance the old rule is removed and its successor published under one rule lock, preserving
EMF rule-ID order even when a mod adds its own rule during admission. Order cleanup removes only its own rule ID, including on world stop and
shutdown without game-world reads. Registration/removal are any-thread and removal from a before callback is allowed.
The shared native subscription remains owned by kiln-emf; enemy orders never replace `set_listener`.
Host `orders_test.cpp::test_order_damage` executes both production adapters on that shared subscription, covering
cancel (inline/next-step), order/move replacement, seconds elapsed, target/enemy death/despawn, invalidated enemy,
ended lease, stopped mod, world stop/unload, the shared rule limit, worker hits during refusal/renewal, and preservation of the same or another package's user rules.
The overall slot stays partial for the lease timing and AI-state differences in its C row; counts stay 103/38/3.

Fall, shroud, cold and drowning observations now use native `environment_subscribe`, not synthesized HitEvents.
Kiln wraps the four server programs, copies signed Health before/after each slice and reports actual decreases with
killing-blow and qualified instant-damage facts. EMF queues those copies under the server-session stamp and delivers
ordinary guarded `on_hit` callbacks after the step, in a world callback. Terrain/entity-hit metadata is not invented:
attacker, weapon and reaction are zero. As in EMF, position is the target's position at delivery, or zero if unavailable.
Existing managed event holds are unchanged. A fall held by managed Combat and released later in Pre is outside the observed program, so that later
loss is not reported by this observation seam. Missing/disabled wraps are named by `combat.environment_damage` and
`environment_status` gives the active kind mask. The shroud instant flag is omitted when reflected fog provenance is
unknown. No game has been run for these observations.

Environment **before** callbacks and rules remain unavailable: requests including those rule kinds refuse whole
rather than silently installing an entity-only subset. Observations do not add worker-side health restoration.

### Players on Kiln (v28)

The list is `kiln.players`' last scan of the server world: players in game with the account of their record and the
name `player_name` gives. "Ready to play" is the game's own flag (`PlayerInput.fromClientIsReadyForGameplay`, the field
EMF reads), which `kiln.players` reports as `KILN_PLAYER_IN_GAMEPLAY` (since 0.2.0-dev.32.17); a player whose
PlayerInput it could not read counts as ready (EMF's rule). The host, the local player on a hosted world (`kiln.client`'s
session HOST and its local player), counts as ready as soon as they are on the list, whatever `KILN_PLAYER_IN_GAMEPLAY`
says for them, as EMF treats its host, so a hosted game always announces its host. That is kiln-emf's policy only:
`kiln.players`' flag stays as the game sets it. Until `kiln.client` knows the local player the host waits like anyone
else and joins, as the host, at the first read that knows them; a dedicated server has no host. Whether this game build
can read the field is the capability row `players.gameplay`: while it is pending (no world ran yet) the list is not
read, and where it is off no player event comes at all and `on_player` answers false, logged as
`on_player: ...; EMF mods get no player events` (a "joined" while a player's game still loads would break EMF's
contract).

"Died" comes from kiln-emf's own relays of EntityDiedEvent and HitEvent (the ones `on_event` and `on_hit` use),
registered at start when an EMF mod is loaded; while no `on_player` callback is on they do not read the game's event
queues. Their fields (`deadEntityId`, `targetId`, `rootSourceId`) come from the game's reflection (`kiln.types`). Where
they are missing, joined and left still come and `kiln.log` and each mod's log say
`on_player: no "died" events (...); joined and left come`, as EMF says it.

Two things are Kiln's own and change no timing: a scan with no answer changes nothing (EMF reads "nobody there"), and a
load seen in one server session never arms the next one.

### Markers on Kiln (v33 and v47's bar)

Since 0.2.0-dev.31.13 kiln-emf (`src/api_markers.cpp`) puts EMF's markers on Kiln's own marker service,
[kiln.markers](services/markers.md). Each EMF mod is one publisher, namespace `emf:<id>`: two mods never share an id,
and EMF's Lua host (one mod, `lua`) keeps its scripts apart with its own `<script>:<id>` ids and removes a script's
markers when the script goes.

| EMF | Kiln |
|---|---|
| `EMF_MARKER_WORLD` | the world label (`World`): the shape/picture and text over the point (a diamond on older native hosts), `height` metres above (clamped to Kiln's ±128 m; EMF allows 1000) |
| `EMF_MARKER_EDGE_ARROW` | Kiln's compass strip (`Compass`): the direction and the distance in metres, also behind the player |
| `EMF_MARKER_GAME_MAP` | the game's map (`Map`) with `game_icon` when Kiln's catalog has it for the map; else one of the game's pin types by `shape` (diamond, circle, square: the first, second and third custom-pin type by id). `EMF_MARKER_NONE` (text only) gets no map icon: Kiln's map draws no text |
| `EMF_MARKER_DISTANCE` | native world-label distance line since 0.2.0-dev.32.23 (camera distance, not player distance); compass keeps its distance |
| `EMF_MARKER_MINIMAP` | native metadata retained locally and over schema 3; no canvas renderer yet |
| `EMF_MARKER_BAR`, `bar` | native graphical bar below the world label since 0.2.0-dev.32.23; older native hosts retain the ten-cell text fallback |
| `text` | EMF's cut at 64 bytes, then Kiln's rules: broken UTF-8 bytes are left out, control characters become spaces |
| `rgba` | the colour of the diamond and the text; 0 (EMF: the HUD's accent colour) is Kiln's white |
| `icon` (an `image_load` picture) | local world glyph from the first decoded kiln.ui frame, including a pending portrait once ready; never sent to another game, matching upstream which clears picture handles in marker_send |
| `entity` | a lease of that entity (`capture_anchor`, the server world's for `marker_send`). One the world does not know yet is drawn at x, y, z and followed once it is there (tried once a second); a `marker_set` from another thread than the client world's is placed at once and follows from that world's next step |
| `max_distance` | `max_distance` (Kiln measures from the camera, EMF from the player) |
| `id` | the key; EMF 0.6.22 allows `,`, Kiln's keys do not: an id with a comma gets `.` and the suffix `::` + its 48-bit comma mask in hex (an id that already ends like that gets the suffix too, so no two ids share a key) |

A surface whose capability is off on this game build (`markers.map`, `markers.compass`, `markers.world`) is left
out and the rest is drawn (kiln.markers refuses a spec whole); with every asked surface off the call is refused.
While the icon catalog warms up (a dedicated server: until the first verified Kiln player sends it) a map marker shows
on its other surfaces and gets the map at the next step after the catalog is ready. Following that is off
(`markers.anchors.*`) leaves the marker at x, y, z.

Limits are kiln.markers' ([Limits](services/markers.md#limits)): none on a game's own markers since 0.2.0-dev.32.24
(128 per mod and 512 in all before; EMF 256 and 1024), nor on the server's sent markers in all (1024 before). What Kiln's
marker link carries to one player's game stays: 128 per mod per player, 512 per player in total (limits of the marker
link; per player since 0.2.0-dev.32.24, across every player before; the broadcast counts for every player); also 64 followed per player and 64 mods with markers. kiln-emf keeps no limit of its own on the
calls that wait for the server's step (1024 before 0.2.0-dev.32.24). A call over one answers EMF's failure: `marker_set` false, that marker left out of `marker_send`'s count; the
mod's log says why once per kind (`marker_set refused: Kiln's limit: Full: ...`). Players without Kiln get nothing
and are not counted, as EMF counts no player without EMF.

Ownership: a world's stop ends that world's markers of every mod (the client world's local ones, the server world's
sent ones and the calls still waiting); kiln-emf's unload releases every mod's owner (`release_owner`), which clears
what was left. kiln-emf never unloads one EMF mod alone.

### Part 4: stopped native prerequisites

- **`ground_at`: not yet → partial (0.2.0-dev.32.24, kiln#142 G1); the two reads (kiln#142 G2).** G1 carried the
  search on the existing rays, loading/grid and water (row above), with the shroud answered unknown and the reset box
  not read. G2 adds the two reads as the proposal said, with one change of route for the box:
  - `queries.playable_bounds` (`kiln.queries` `playable_bounds`): an observer hook on the scene's reset-box setter
    (EMF's `ResetBoundsSet` pattern) copies box 0 from the setter's source, the reflected
    `keen::SceneResetPlayersOutOfBounds` (`worldMin`, `worldMax`, the two margins; `keen::WorldPosition` `x`/`y`/`z`
    from kiln.types), once kiln.types agrees with the setter's own reads of it (captures `queries/bounds.world_min`,
    `queries/bounds.world_max`). EMF reads the same box from the manager's list (+0xb0/+0xb8) after the set; the
    reflected source needs none of the manager's fields. Not carried: realm and session (the setter does not say which
    world or realm it served; the copy is dropped when the server world stops), the voxel grid's min/max (kiln.build's
    grid answers it) and a display name (none is read).
  - `queries.shroud` (`kiln.queries` `shroud_sample`): the game's `FogSample` on the server world's `FogQuery`
    singleton, on the tick thread between steps, after the query's fog world and mapping were checked at the offsets
    FogSample itself reads (`queries/fog.world`, `queries/fog.mapping`); the answer's not-loaded byte and 18 weights
    as the game's own "not loaded" answer pins them (`queries/fog.weights`, `queries/fog.out_tail`); the progress
    level is `keen::ecs::ServerProgressSystem.progressLevel` from kiln.types. EMF's FogWorld fields (+0x14,
    +0x108..+0x118) were only its "fog loaded" guard and log line: the not-loaded byte answers that, so they are not
    read.
  - `ground_model.*`: EMF's reset-box checks (read_box's sanity, "outside the playable area", "out of reach" under the
    top less 4 m) and EMF's `fog_check` with its five-second worst-surrounding-sample state machine.
  **Checked:** static only, on the game's 2026-12-02 update (server 27094742, client 27093864):
  `native/services/queries/tests/ground_sigdb_test.py` (every pattern once, the captures, each broken pattern turning
  off only its own feature); host tests of the service over fake game leaves (`native/services/queries/tests/
  ground_test.cpp`) and of the model and adapter (`tests/ground_test.cpp`). **Not checked:** any game run (no lab, no
  hosted game), the older recorded builds (their exes were not at hand; their build records do not list
  `queries-ground` yet), and the Lua DLL.
- **`canvas_set` / `canvas_draw` / minimap: not yet → not yet.** The current `ui/MapCanvasDraw` qualification observes
  the game's UI invocation and view; it does not qualify a producer of an independently owned map image.
  Upstream `minimap_draw.cpp` directly calls the game canvas with a private view/scope/clip and shader-block chain;
  Kiln's view capture does not establish that off-screen render ABI or its resource lifetime. `game_art.cpp` decodes
  reflected UiTextureResource art, not that map draw; `vk_external.h` requires a producer to keep its image alive and
  promises neither production nor ownership of the game's map. **Proposal:** qualify a native off-screen map render
  producer and expose owner-scoped acquire/read/release of `{image handle, world bounds, session, generation}`;
  release only after the last overlay GPU use. Then implement rect/circle clipping and EMF commands, plus a native
  effective-marker snapshot (local and built-in received layers, appearance/position/display name) for MINIMAP.
  No screen capture, private pointer, unqualified native canvas call or blank-success renderer was substituted.

The canvas Lua rows stay unavailable with their existing C failures; `emf.ground_at` is partial as C. These are source/sigdb-trace results, not runtime
observations; no game, Windows or lab check was run. The separate public C# held-gesture declaration remains a
managed follow-up (the native map-action registry and existing C# `Handle`/`Run` paths are carried).

### Buffs on Kiln (v32)

Since 0.2.0-dev.31.13 (`native/plugins/emf/src/api_buffs.cpp`, `buffs_model.cpp`; host test `tests/buffs_test.cpp`).
No engine call or write is in kiln-emf itself, and no hook or signature was added:

- **Types** come from the world's BuffRegistry singleton: the collection at +0x20 (kiln.gamedata's sigdb capture
  `gamedata/buffreg.collection`; on a build where it differs, `buff_types` answers 0 and kiln.log says so once), its
  `buffs` BlobArray at +0x18, 184-byte `keen::BuffType` records read at EMF's offsets. Kiln's catalog of the game's
  reflection lists the record's fields in that order, and Kiln's RE has the id at +0, `isSaved` at +0x4a and
  `onTimeout` at +0x88 where EMF reads them ([emf-compat.md](../re/emf-compat.md#v32-buffs-and-v35-player_view)).
  kiln.gamedata's buff clones are in the list (their copy of the collection, whose old headers are never freed, so any
  thread may read it).
- **An entity's buffs** are `kiln.playerstate` `buffs()`, whose records carry each buff's place in its slot group since
  0.2.0-dev.31.13 (`KilnPlayerBuff.index`). Time left uses the world's ECS time, as EMF.
- **Giving and removing** run the game's `applyBuff` (argc 5) and `removeBuff` (argc 3) natives in two Impact programs
  kiln-emf registers with `kiln.abilities` (the shape of Kiln.Abilities' ApplyBuff and RemoveBuff, under kiln-emf's own
  GUIDs `6b656d66-...`, checked by kiln.abilities' verifier). Each runs on the game's generic impact entity spawned
  through `kiln.spawn` at the target, with the buff (16 bytes whose FNV-1a is the type id: the natives hash the
  reference), the target and the duration as config overrides. The program keeps the native's answer and a done flag
  for 30 steps; kiln-emf reads them after the step, destroys the impact and calls `done`. A world that closes refuses
  what waits; those answers come at the next server Post.
- **Events** compare each in-game player's buffs with the step before, as EMF's own diff does.

What only a live game can show (no in-game check has run): the HUD icon and the effect of a given buff, a removed
debuff's effect ending on a tamed creature, saving of a given buff, and the faction refusal. `buff_apply` with an `item`
now uses native abilities' item-aware request: the existing `applyBuff` native has an ItemId argument (the prior
"takes no item" claim was incorrect; native catalog and static trace in `docs/re/abilities.md`, section 13).
The EMF queue, server-step callback, readback and default result-time semantics remain the same. The service-owned
impact keeps Applied/Done at indices 3/4 so the adapter's existing poll path works; native failures produce REFUSED,
not a fabricated APPLIED. Source-stat-copy differences keep this function partial.
Beastmaster's cleanse pattern is covered by the production-adapter host tests (re-checked for issue #142 in
0.2.0-dev.32.17), including two removals of the same debuff type selecting different instances; its effect on a tamed
beast remains an in-game check.

## v43 to v46 (EMF 0.6.13 to 0.6.14)

EMF 0.6.13 (API v43) and 0.6.14 (v44 to v46) appended seven functions; v45 added none (`EmfBlockInfo.world` and the
flag `EMF_BREAK_WORLD`: without it a break spares the world's own ruins). Since 0.2.0-dev.30.6, the block
family translates onto Kiln's own typed API ([block operations](services/build-blocks.md)); no engine code is
inside kiln-emf. Host tests cover translation, refusals, masks, the queue and callback timing. Gameplay remains
unverified; the probe is non-destructive for these calls.

| EMF function (since) | On Kiln | Status | Tested |
|---|---|---|---|
| `player_permissions` (43) | Since 0.2.0-dev.32.17. `kiln.players.get`: `EMF_PERM_KICK_BAN` ("the game's admin") is the BasicPlayerInfos admin bit EMF and the game's own `IsAdmin` read (`is_admin` with `KILN_PLAYER_HAS_ADMIN`), in both directions; without that bit, the record's `KILN_PLAYER_CAN_KICK_BAN`. The other five are the record's user-group rights (on a dedicated server the same bits EMF reads). A known zero mask succeeds. Only the current server world on its own thread, an in-game player and `KILN_PLAYER_HAS_PERMISSIONS` are accepted. No such player: `false`, `*perms` 0, no log. Unknown rights/service unavailable: the same answer plus a once-per-mod unsupported log. EMF's chat-admin list is never consulted. | partial: the last server Pre snapshot, at most one step old (EMF reads BasicPlayerInfos at the call), so a change made during a step shows from the next one; joining/leaving players answer `false` (EMF's "no player here"; EMF's own read may still answer from a leaving player's entry); a host's mid-session change of the other five rights is unverified | host (`tests/permissions_test.cpp`); no in-game check |
| `break_blocks` (44) | Adapter-owned async queue → `kiln.build.break_box` / `Build.BreakBox`: sphere/column masks, copied material list, damage table, instant/world/player-terrain flags. 64 waiting, FIFO whole columns, at most eight spheres per server step; guarded result callback on server Post, once. Short (<160-byte) requests untouched. Unsupported modes refuse synchronously with EMF's `why`, without mutation or callback. | partial: qualified material drops now work; per-sphere placement, caller-scoped carry and exact-cell differences below | production `tests/terrain_test.cpp`; native build `block_ops_test.cpp`, `drop_fields_test.cpp`, `block_drops_test.cpp` (ASan/UBSan); managed terrain suite; game check pending |
| `block_at`, `find_wall` (44) | `kiln.build.block_at` / `find_wall` (`Build.BlockAt` / `FindWall`), inside a callback on the server world. Raw building id minus 128; fill/paint retained, optional metadata unknown → hardness/health 0, damage -1. DDA in cell order, first building up to 64 m. False leaves output untouched; 40-byte v44 and 44-byte v45+ records retain their size. | full | host; native Windows stand-in; in-game check pending |
| `villager_move` (46) | `api_villagers.cpp` and MIT upstream `villager_model.cpp`, fed only by typed `kiln.creatures.npc_motion` snapshots and owner-scoped replace/drop GoTo commands. Same 128/132/136-byte prefixes, walk-area/leash/stay checks, arrival/teleport/path-failure clocks and callbacks. Sleep, water, distant/talking players and social routines pause movement clocks. HOLD/hold_seconds retains the ID after one ARRIVED callback and ends quietly; no routine hold, forced wake, home mutation or leash widening. | full | host: `villagers_test` (production adapter/model, cancellation/replacement, paused clocks, HOLD expiry/cancel/home/stay/teleport, repeated path failure, world stop/shutdown and disabled mods); native `motion_test`; no game/Lua execution |
| `villager_move_cancel`, `villager_moving` (46) | Cancel true once, false unknown/already ended; arbitrary-thread cancel waits for server Post. Pending destination is withdrawn before any stop-at-current-point command; owner-scoped native drop never removes another owner. Moving returns the walking or holding ID, else 0. World stop reports walking CANCELLED with world NULL; holds end quietly; plugin shutdown withdraws pending commands without callbacks. | full | host: `villagers_test`, native `motion_test` |

The approved native service gap is now filled by typed `npc_motion` and owner-scoped `npc_go_to/npc_go_to_drop`.
The legacy shared `npc_command` FIFO is unchanged. EMF uses its own replaceable queue through the new slots, not
an enemy guard order or `kiln.routines.hold`: the routine is left to sleep/talk normally. Game-dependent native
reads use runtime reflection and existing build-gated component/command services. Missing services/fields refuse
with a reason. No Windows/game/Lua runtime check is claimed by these host tests.

## v47 (EMF 0.6.19)

Two slots are appended: `find_wall_ex` at byte 1144 and `spawn_facing` at 1152; the table is 1160 bytes. The header is
EMF's unchanged MIT header below Kiln's licence preface. No earlier slot or struct size changes: `EmfBlockInfo` stays
44 bytes; `EmfMarker` stays 80 (`bar` at byte 76 replaces `pad2`).

| EMF function / addition | On Kiln | Status | Tested |
|---|---|---|---|
| `spawn_facing` | Same as `spawn_ex`: immediate, inside a callback on the supplied server world, with at most 15 extra components (never `CurrentTransform`). Finite `yaw_deg` is forwarded to `kiln.spawn`'s creation-time transform: degrees about +Y, quaternion `(0, sin(yaw/2), 0, cos(yaw/2))`, no range clamp; 0 keeps the template's own facing. No post-spawn teleport. Bad yaw, world/thread/context, component list or unavailable service: 0, under the calling function's name. | full | host; native Windows stand-in; probe (not run in game) |
| `find_wall_ex` | `kiln.build.find_wall`: flags 0 = buildings; `EMF_FIND_TERRAIN` → `KILN_BUILD_FIND_PLAYER_TERRAIN`, adding only terrain with PlayerPlaced provenance. Natural/unknown terrain passed over; when provenance support is unavailable, the adapter still queries buildings, as EMF does. Unknown flags or any read refusal: false, output untouched. | full | host; native Windows stand-in; in-game check pending |
| `EMF_BREAK_TERRAIN`, terrain `EmfBlockInfo.world`, `hardness`, `health` | Player terrain only, including with `EMF_BREAK_WORLD`; natural/unknown terrain never breaks. `world` maps Natural/PlayerPlaced/Unknown to 1/0/-1; hardness class and raw integer material health match EMF, damage stays -1. Missing qualified metadata/provenance/mode refuses rather than unrestricted editing. | full queries; partial breaking (existing slots) | host; native Windows stand-in; in-game check pending |
| `EMF_MARKER_BAR`, `EmfMarker.bar` | 0.2.0-dev.32.23: native `set_local_ex` / `send_ex` appearance fields, schema 3 and the built-in receiver draw a 56×6 scaled-pixel bar below the world label; finite bar clamped to 0..1. Old native tables retain the ten text cells. | partial (existing slots): graphical on the world surface; compass retains its strip; no canvas/minimap yet | host (`markers_test`, `appearance_test`, `world_label_test`, schema-3 wire/link tests); no client run |

### Block-family details and differences (since 0.2.0-dev.30.6)

- EMF owns the queue and callback contract in the adapter, not Kiln core. Calls from any thread queue copied
  requests; server Pre translates each sphere to an x-fastest byte selection mask on Kiln's actual grid, then calls
  `BreakBox`. Results are delivered at server Post, before mod tick subscribers. World closure cancels waiting and
  already-extracted unexecuted work; interrupted columns retain the counts of completed spheres. Like EMF's
  `Dispatcher.post(server)`, their callbacks wait for the next server Post, not the destroying thread.
  A 3-second watchdog cancels waiting work if the runner has not run. Callback faults do not suppress later results.
  A clean unloaded sphere is skipped (DONE with no contribution to counts), as in EMF's `block_glue.cpp:475-478,519`
  and `block_service.cpp:88,115`; a refusal after possible mutation is never treated as that no-op.
- Damage is per hardness class, default 100/100/95/60/50, with the world's mining factor and native building cracks.
  Terrain policy is explicitly supplied by the adapter: material health ×250, healing 20 seconds after the last hit
  (EMF 0.6.19 `src/core/block_rules.h:110,121`, `block_rules.cpp:185-198,201-214`). Queries return **raw** health,
  not ×250. Unknown facts are hardness/health 0 and damage -1, as EMF does. Material health and exchange rate are
  integer fields in upstream `MaterialFacts` (`block_rules.h:22-23`, `block_glue.cpp:767-768,789-790`).
- **Qualified material drops:** `EMF_BREAK_DROPS` uses native build's reflected loot GUID and integer exchange rate,
  catalog validation and owned rarity-aware pickups. Buildings contribute one cell regardless of paint; terrain
  contributes fill/255. Only exact verified removals yield loot; counts are actually delivered items. Missing prerequisites
  still refuse the whole request synchronously with id 0 and `not available on this game version`, without a callback
  or mutation. No-drops requests report `dropped = 0`. Other missing requested seams likewise refuse the whole request
  (`EMF_BREAK_TERRAIN` alone uses `breaking terrain is not available on this game version`).
  **Differences:** fractional volume is per package owner/server session rather than shared between EMF packages;
  a column's drops appear at each sphere centre rather than EMF's request midpoint. A pickup failure fails only that
  request, retaining verified removals and actual delivered counts, without a voxel-fault latch or retry. Whole-item
  failures are not returned to carry. Save/replication and real pickup behaviour remain unverified in this lane.
- **Exact cells, not terrain cleanup.** EMF may also clear isolated terrain just outside the box; Kiln clears exactly
  the selected cells. EMF's `VoxelBoxFillAir(grow=0)` disables geometric expansion but still runs isolated-terrain
  cleanup over its widened staging buffer; Kiln uses its guarded writer, readback, save and replication path
  ([qualified engine notes](../re/terrain-edit.md)). Building masks likewise do not invoke the native mining kernel's
  grow=1 boundary expansion.
- **Ruin protection retains EMF's sphere shrinking.** The adapter requests Kiln's generic protected-sphere option
  with the original centre/radius, a 0.01 m margin and a 0.25 m minimum radius (`block_rules.cpp:71-92`). The nearest
  eligible natural/unknown building shrinks the whole building sphere; the terrain pass still uses its full radius.
  `EMF_BREAK_WORLD` bypasses that shrink for buildings, never terrain protection. These are caller policy values,
  not EMF constants baked into Kiln core.
- The adapter explicitly permits edits in bases (`IN_BASES`) for EMF's raid semantics and does not opt into Kiln
  zone checks. Loaded-cell, metadata, provenance and Unbreakable checks still apply; no unrestricted fallback.
  Kiln keeps edited chunks through its existing save-region mechanism, including outside bases.
- A failed writer can have partially committed. The callback is `EMF_BREAK_FAILED`, preserving known/lower-bound
  counts, never retried or compensated. The log says when changes may be partial; further breaks latch off until
  restart after a fault or failed verification. `state/emf.json.blocks` records queue/completion/cancellation/failure
  counts and uncertainty; missing-mode calls remain per-mod in `unsupported`, with per-mod log lines.

## v48 (EMF 0.6.20)

The version only: no slot is appended and the table stays 1160 bytes. Two structs of `path_find` grow at their end
(EMF's `src/core/api_sizes.h`): `EmfPathQuery.as_entity` at byte 52 (the query is 56 bytes) and `EmfPathResult`'s
`moves`, `jump_up`, `jump_down`, `width` and `height` at bytes 32 to 43 (a reader checks `size` against 44; the struct
is 48 bytes). Those are the v48 layouts; the current copied header is the pinned v49 header below Kiln's licence preface.

| EMF addition | On Kiln | Status | Tested |
|---|---|---|---|
| `EmfPathQuery.as_entity`: plan the path as that creature walks (PathWalker room/node rules, PathFinder steps, default moves/costs) | Carried by native Ex planning from reflected fields. Enemy, Wildlife, ActiveNpcState then Animal behavior preference; Guard adds enemy extended moves and roaming costs. Explicit room rounds up to half metres; default creature room truncates to half metres, with zero horizontal room for door planning. Missing fields refuse with a reason. | carried (existing partial slot: admission differences above) | host: `path_profile_test`, `path_walk_test`, `path_lifecycle_test`; no game check |
| `EmfPathResult.moves`, `jump_up`, `jump_down`, `width`, `height`: what the search planned with | Used plan copied at native admission and retained even for cancellation; traversal kinds and per-point door IDs copied for callback lifetime. | full fields (existing partial path slot) | host: `path_walk_test`, native `path_lifecycle_test extended/extended-new` |
| Lua 1.41: `emf.path_find` option `as = entity` and `result.used` | C service carries creature profiles and used values; upstream Lua runs on those slots. | partial as C (native admission differs); source-traced, not Lua-executed | C host tests; Lua not executed |
| EMF's console command `path ... as <entity>` | EMF's own console, not part of the API; kiln-emf has no `path` command. | not part of the API | none |

The previous native profile/door gap is implemented by `path_submit_ex/path_poll_ex` (0.2.0-dev.32.23, mod API 0.2.47).
No existing C ABI slot/record changes. Upstream `PathService::request` queues work; `PathService::step` creates
the game record, as Kiln’s native program does. Admission and scheduling differ as described above. Managed profile/path and owned NPC-movement facades are follow-up work.

## v49 (EMF 0.6.22)

Pinned to upstream `a47284006f0eb22240639f8870bbc5ff5fcb8ef2` (MIT). No slot was added or reordered; all 144
function slots and the v48 prefixes remain unchanged. The adapter advertises v49 and admits manifest minimums up
to 49, not unknown later versions. This is ABI admission, not a feature-parity claim or a run of upstream mods.
See the [source/header and loader audit](../re/emf-compat.md#pinned-emf-0622-v49-audit-issue-141).

| Addition | On Kiln | Evidence/limit |
|---|---|---|
| `uint32_t EmfPathQuery.as_state` at 56, sizeof 60, calm 0 / Guard 1 | Calm/default and creature calm/Guard planning carried. Unknown states, Guard without as_entity and Guard without an enemy profile refuse without masking to calm. | `path_walk_test`, native `path_profile_test`: exact prefixes, calm/Guard/default and used fields; no Lua/game execution |
| `EMF_MOVE_CLEAR = 0x10` (existing `uint32_t flags`; move order still 136 bytes) | Since 0.2.0-dev.31.13 `enemy_move` is carried (v40 table above); CLEAR is carried through `kiln.build.find_wall`, flags 0: arrival requires a successful NOT_FOUND with refusal NONE on the line 1 m above both endpoints. A wall, unloaded line or service failure keeps the move running until clear, stuck or timeout. Without a wall-query member: 0 and `why` "EMF_MOVE_CLEAR: EMF cannot look for walls on this game build", before points, lease or waypoint. Unknown flags are refused too and never become a move. | Production adapter host tests (`tests/orders_test.cpp`): 128/136-byte orders, CLEAR arrival blocked/clear/unreadable, CLEAR stuck, HOLD/PEACEFUL/unknown flags, an unreadable point pointer (`v49 clear arrival` cases). |
| Lua 1.42 `sequence = "chest"`, `EMF_SEQUENCE_CHEST = 0x3E49C160` | Existing C offer model preserves this sequence in runtime component bytes. No inventory is created by an offer. | Model test only; upstream Lua DLL and storage screen not run. |
| Lua 1.43 `state = "calm"/"guard"`, `clear = true` | C creature-state planning and wall-clear enemy arrival carried; upstream Lua parsing is source-pinned. | C host tests and source trace, not Lua execution |
| `keys`, key-setting `shared`, EML content-owner detection | Upstream tooling, no new C API slots. No keys-list UI is supplied here; `shared` is ignored. Upstream EMF defers EML to Kiln when `kiln/kiln.json` exists. | Source audit; no loader/UI/content code changed in this task. |

The table's availability helpers still report version/slot presence, not successful path or movement support.
No #142 path/orders hooks are activated by this compatibility change.

## Lua API (`emf.*`, run by EMF's `lua` mod on the C API)

EMF's `lua` mod is an EMF DLL mod built on the public C API only, so every Lua function works on Kiln exactly as far
as the C function under it does. Its source is in Kiln since kiln#142 (`native/plugins/emf/lua`, with EMF's history;
[emf-lua.md](emf-lua.md)) and builds `bin/emf-lua/lua.dll`; the package still stages EMF 0.6.23's pinned build of the
same source, and the rows below are about that build. Lua mods need EMF's `lua` mod in `emf/mods/lua/`. Unmodified Lua 1.19 (EMF 0.6.0,
EMF's own DLL, dev.20) and Lua 1.33 (EMF 0.6.8, built from EMF's unchanged source for a lab) load on the v40 table and
run EMF's Lua mods; their actual player-facing features still need the client checklist. Lua 1.39 (EMF 0.6.14) is
built against the v46 header and needs at least a 1144-byte table; it has not been run on Kiln yet.
Lua 1.40 (EMF 0.6.19) needs v47 / 1160 bytes, likewise not run in game. Lua 1.41 (EMF 0.6.20) checks the same
1160 bytes and looks at the version (48) for `emf.path_find`'s `as`; not run in game either. Lua 1.42 uses
the v48 contract plus the chest sequence; Lua 1.43 uses the v49 header with the same table size, checking
version 49 for `state`. Their manifests both say `"emf": 20`; neither DLL was run for the v49 audit.
Lua 1.33 looks at the table's version and size before it uses a newer function, then at the function's answer: on
Kiln the functions still marked not yet below return what EMF's Lua guide documents for a feature that is off (`nil`,
`false`, or `nil` and a reason).

| Lua | C under it | Status |
|---|---|---|
| `emf.id`, `emf.dir`, `emf.log`, `print` | `log`, mod info | full |
| `emf.notify`, `emf.hud` | `notify`, `hud_set` | partial (as C) |
| `emf.on_tick` | `on_tick` | full |
| `emf.bus.subscribe/publish/unsubscribe` | the Lua host itself (`run_on_world`) | full |
| `emf.on_event`, `emf.emits`, `emf.emit` | `on_event`, `register_program_def`, `emit_event` | partial: the client world is built and not yet run in a real game |
| `emf.command`, `emf.reply`, `emf.sender` | `register_command_ex`, `command_reply`, `command_sender` | full |
| `emf.local_player`, `emf.session`, `emf.session_token`, `emf.time_of_day` | worlds, session, singleton | full |
| `emf.on_world_data`, `emf.save_world_data` | `on_save` / `on_load` | full |
| `emf.setting`, `emf.set_setting`, `emf.on_setting_changed`, `emf.on_key`, `emf.key_down` | settings | full (`on_key`: client) |
| `emf.item`, `emf.item_info`, `emf.give`, `emf.put`, `emf.take`, `emf.move` | items | full |
| `emf.spawn`, `emf.destroy` | `spawn_ex`, `destroy` | full; spawn-time components supported |
| `emf.kill`, `emf.health`, `emf.attribute`, `emf.attribute_add`, `emf.damage` | v18 attributes, `damage` | partial: health, stamina and mana supported; XP/level timing and limits as C |
| `emf.xp_required`, `emf.level_cap`, `emf.set_level` | v22 | full / full / partial (queued level, then XP) |
| `emf.add_component`, `emf.remove_component` | `change_component` | full |
| `emf.tell`, `emf.broadcast` | `chat_tell`, `chat_broadcast` | partial (as C): plain lines now use the recipient's own speaker; the local host gets a notification. Line budgeting and unspawned broadcast recipients still differ. Host C-adapter tests only; upstream Lua DLL not executed for this change. |
| `emf.on_chat`, `emf.request_save` | v19 | full |
| `emf.teleport` | `teleport` | full |
| `emf.world_settings.get/set/reset/list`, `emf.on_world_setting_changed` | v21 | full |
| `emf.wheel`, `emf.wheel_section`, `emf.wheel_group` | `wheel_open` | full; client input/drawing pending |
| `emf.window`, `emf.window_update`, `emf.window_close`, `emf.image` | v24, v26 | partial (as C) |
| `emf.offer`, `emf.spawn_offer`, `emf.offer_remove`, `emf.offered` | v25, `offer_active` | full / partial / full / full |
| `emf.net.channel(name, def)`, `.send(name, data)`, `.send_to(world, player, name, data)`, `.send_all(world, name, data)`, `.peer(world, player, name)` | v27 `net_channel`, `net_to_server`, `net_to_player`, `net_to_players`, `net_peer` | full implementation; host interop and server probe; joined-client checks pending |
| `world:is_server`, `:is_client`, `:tick`, `:entities`, `:position`, `:get`, `:template`, `:name`, `:account` | worlds, components, `player_name` | full |
| `world:character_name` (1.22) | v30 `player_character_name` | full with the 0.2.0-dev.32.23 native service, as C: custom character text or nil, not the platform name. Upstream Lua binding traced, Lua DLL not executed. |
| `emf.tell`, `emf.broadcast` with options (`system`) (1.22) | `chat_tell_ex`, `chat_broadcast_ex` | partial as C: `system = true` is nameless, false/omitted uses the recipient's own speaker; the local host gets a notification in either case. Unknown C flags are refused. Same line-budget differences as v19. Host C-adapter tests only; Lua parsing traced in upstream source, not executed. |
| `emf.world_to_screen` | `world_to_screen` | full (client) |
| `emf.player_data`, `emf.save_player_data` | the Lua host's own files under `emf/config` | full |
| `emf.on_player_joined`, `emf.on_player_left`, `emf.on_player_died` (1.20) | `on_player` | since 0.2.0-dev.32.17: full (as C) |
| `emf.item_name`, `emf.language` (1.21) | `item_name`, `game_language` | since 0.2.0-dev.32.17: partial / full (as C; on the dedicated server `emf.item_name` gives the debug name and `false`, `emf.language` `nil`, as on EMF) |
| `emf.on_hit` (1.23) | v31 `on_hit` | partial: entity hits and native-observed fall/shroud/cold/drowning arrive after the server step; active-wrap, managed-held-fall and unknown-fog differences above remain. Lua binding traced; DLL not executed for this change |
| `emf.hit_rule`, `emf.hit_rule_remove` | v31 `hit_rule_add`, `hit_rule_remove` | partial / full, as C: entity rules work inline; environment kinds refuse whole. Upstream Lua binding traced; Lua DLL not executed. |
| `emf.buff_types`, `emf.buff_type`, `emf.buffs`, `emf.apply_buff`, `emf.remove_buff`, `emf.on_buff` | v32 | since 0.2.0-dev.31.13: full except `emf.apply_buff` (partial as C: `{item = ...}` now uses the owned native request; source-stat-copy differences remain) and a type's `name` / `description`, which are nil on the dedicated server (as EMF) and, off the game's main thread, until it looked them up |
| `emf.marker`, `emf.remove_marker`, `emf.clear_markers`, `emf.marker_types`, `emf.send_marker`, `emf.unsend_marker` | v33 | partial / full / full / full / partial / full (as C); 0.2.0-dev.32.23 `emf.marker_types` gives world-observed ids, including observed fast-travel types, not the whole icon catalog (upstream Lua wrapper source traced; no Lua execution) |
| `emf.map_cursor`, `emf.on_map_click`, `emf.map_action`, `emf.remove_map_action`, `emf.ground_at` | v34 | 0.2.0-dev.32.23: partial / full / partial / full; 0.2.0-dev.32.24: `emf.ground_at` partial (as C; upstream Lua source traced, not executed for this lane); kiln#142 G2: its `fog`, `deadly` and the box checks as C (the Lua DLL not executed) |
| `emf.player_view` | v35 `player_view` | since 0.2.0-dev.31.13: partial (as C; `world_size` 10240) |
| `emf.fog_at`, `emf.map_markers`, `emf.canvas`, `emf.canvas_draw` | v35 | 0.2.0-dev.32.23: full / full / not yet / not yet (as C; upstream Lua source traced, not executed for this lane) |
| `emf.remove_building` | v36 | partial with the 0.2.0-dev.32.23 native pickups, as C: checked removal, refund item/reason, optional content drops with gear level/rarity. The static-prop/offer-timing differences above remain. Upstream binding traced, Lua DLL not executed. |
| `emf.path_find`, `emf.path_cancel` | v37 | partial / full: profiles, jumps, doors, swimming and used plan carried; native admission and scheduling differ (as C; Lua DLL not executed) |
| `emf.door`, `emf.door_open`, `emf.door_close`, `emf.door_lock` | v38 | partial, as C: native state, queued swing and persisted holds. Lua binding traced; upstream Lua DLL not executed. |
| `emf.enemy_order`, `emf.enemy_order_cancel`, `emf.enemy_target`, `emf.enemy_move`, `emf.enemy_move_cancel`, `emf.enemy_moving` | v39, v40 | as C (since 0.2.0-dev.31.13): cancels and `enemy_moving` full; `enemy_order` partial (per-hit `damage` bonus carried, 0 installs no rule; lease activation timing and AI-state/aggro differences remain as in the C row), `enemy_target` partial (server world only), `enemy_move` partial overall (peaceful player/all-target options now use synchronous native calm; `clear` uses building-only wall checks; C host tests, Lua not executed) |
| `world:permissions` (1.36) | v43 `player_permissions` | since 0.2.0-dev.32.17: carried, partial as C (last server Pre snapshot); `admin` is the game's admin bit when known; unknown rights return nil |
| `emf.break_blocks`, `emf.block_at`, `emf.find_wall` (1.37; a block's `world` and the break option `world`, 1.38) | v44, v45 | queries full; breaking partial (as C), including qualified material drops and actual delivery counts; per-sphere position/caller carry/exact-cell differences remain. Lua binding traced, DLL not executed. |
| `emf.villager_move`, `emf.villager_move_cancel`, `emf.villager_moving` (1.39) | v46 | full as C, including HOLD; C production adapter/model host tests, Lua DLL not executed |
| `emf.spawn(..., components, {yaw = degrees})` (1.40) | v47 `spawn_facing` through `kiln.spawn` | full |
| `emf.find_wall(..., {terrain = true})`, `emf.break_blocks` terrain option (1.40) | v47 block additions above | query full; breaking partial (as C) |
| marker `bar` (1.40) | v47 marker addition above | partial (as C): graphical world bar since 0.2.0-dev.32.23; native schema 3 carries it to the receiving client |
| marker `icon`, `distance`, `minimap` | v33/v35 marker options | 0.2.0-dev.32.23: local world PNG/portrait glyph and distance line; images are cleared for sends as upstream does; minimap metadata is retained natively but has no canvas renderer. Host tests only |
| `emf.path_find(world, from, to, {as = entity}, fn)`, `result.used` (1.41) | v48 creature profile and used values | carried as C; native admission differs; C host tests, Lua not executed |

## Lifetime and host checks

World teardown closes windows exactly once with `BY_CORE`, `NO_WORLD` and a null world, drops queued clicks and accepts,
and fails pending component changes with a null world. Image handles are cached for the process as EMF specifies;
failed multi-frame loads release already decoded frames, and plugin shutdown releases the cache. Offers only remove
support components they added. Native EMF DLLs remain loaded until process exit; there is no per-mod unload/reload
entry point in kiln-emf.

`native/plugins/emf/tests/run.sh` checks the frozen x64 ABI slot map, model policy/queues and the production window,
progression, offer, event and API 27 network adapters with fake Kiln services (ASan/UBSan). Network checks include
upstream-wire interoperability, fragments, ownership, sender identity, limits, teardown and production client detours
with stand-in engine calls. The world-program review also ran eight unload/reload cycles with no failed checks or
leaked program owners on its server lab. These checks do not demonstrate client rendering or player interaction.

EMF manifest portraits are prepared by an offline CPU renderer in the separate GPL `kiln-eml` component, started
when EMF DLL mods load (on a worker thread; only the thread loading the mods waits in `image_load` for a picture being drawn). The MIT adapter only plans requests and calls that export. Archive/cache checks rendered textured
wolf PNGs and reused them through the Windows DLL ABI. Automatic preparation in a real client, custom client
portraits and their appearance in Beastmaster remain unchecked. See [eml.md](eml.md#emf-creature-portraits).

## What is not in kiln-emf

- **EML content** (`emf_content.dll`, GPL-3.0 in EMF): EMF's loader runs it before the game starts. It is not part of
  the C API above. Kiln's GPL plugin `kiln-eml` covers EML content; kiln-emf stays MIT and does not load it.
- EMF's own console UI, debug bridge, save backups and profile manager are EMF's tooling, not API.

## Changelog

- **kiln#142 G2 (not released yet):** `ground_at`'s two missing reads, through two new `kiln.queries` answers:
  `playable_bounds` (the scene's reset box, copied from the game's own setter) and `shroud_sample` (the game's
  FogSample). `ground_model.*` now refuses a spot outside the box's sides, treats ground at or over its top less 4 m as
  out of reach, and answers the shroud at the landing with EMF's `fog_check` (six points, twelve on a lake, at most
  5 s). `ground_at` stays partial ([row](#v28-to-v40-emf-063-to-068), [what was added](#part-4-stopped-native-prerequisites)).
  Counts unchanged: **103 full / 39 partial / 2 not yet**. Static and host checks only; no game or Lua run.

- **0.2.0-dev.32.24 (emf-142, kiln#142 G1):** `ground_at` is carried, partial: EMF's ground search on `kiln.queries`
  rays and water and `kiln.build` loading, the shroud answered unknown, the reset box not read
  ([row](#v28-to-v40-emf-063-to-068), [what is still missing](#part-4-stopped-native-prerequisites)). Counts:
  **103 full / 39 partial / 2 not yet**. Host test `tests/ground_test.cpp` (ASan/UBSan); no game or Lua run.
  Markers (owner: no Kiln-side limits): kiln.markers keeps no limit on local markers (128 per mod and 512 in all before)
  nor on the server's sent markers in all (1024 before), and kiln-emf none on waiting marker calls (1024 before). The
  limits of the marker link stay, now 128 per mod per player, 512 per player in total (owner option B: 128 per mod
  across all players before); raising them is a protocol change.

- **0.2.0-dev.32.23 (emf-dmg):** `enemy_order.damage` now adds an entity-hit bonus through kiln-emf's existing
  shared before-hit subscription. Zero needs no rule; every order-ending/replacement path drops its rule, and a
  refused replacement leaves the old order intact. C and Lua remain partial for the exact lease/AI-state differences
  above. Counts are unchanged: **103 full / 38 partial / 3 not yet**. Production order/hit adapters are host-tested
  together (`orders_test`, default/renumbered, ASan/UBSan); no Windows/game/Lua execution in this lane.

- **0.2.0-dev.32.23 (emf-move):** walking `path_find` and `path_cancel` carried on the native
  `kiln.queries` pull queue, including extended creature/traversal planning with the native differences above. v49
  `enemy_move` CLEAR uses `kiln.build`'s building-only wall check. Host ASan/UBSan only; no game/Lua run.
  Merged 0.2.0-dev.32.23 counts: **103 full / 38 partial / 3 not yet**.

- **0.2.0-dev.32.23 (emf-map part 4):** `map_action` now registers/replaces/removes through the new native
  `kiln.map.actions` service. Kiln.Map sends declarations and owns the Shift-left hold (progress ring, early release,
  focus/ownership loss, capture, world/screen changes), with authenticated dispatch through its existing server entry
  point. Partial because peers need Kiln rather than EMF's own wire; no game/client run. `map_cursor` remains partial.

- **0.2.0-dev.32.23 (emf-map continuation):** the appended `kiln.map.cursor` and `fog_extent` slots sample the live pointer and close the
  fog boundary gap (older native hosts retain their fallbacks). Native marker `set_local_ex` / `send_ex` add world
  glyphs, local-only images, distance and graphical bars; schema 3 carries the non-image appearance fields through the
  built-in receiver. Minimap remains metadata
  only; ground lookup and canvases remain unavailable with the exact missing paths above. C and Lua rows
  updated; no game/client test.

- **0.2.0-dev.32.23 (emf-map):** v34 cursor/clicks and v35 fog/game-map snapshots use existing native
  Kiln services, with the exact snapshot/boundary/row differences above. `marker_types` now remembers only the world's
  observed types, with upstream's id-only rows and dedicated-server zero. Host-only ASan/UBSan evidence, no Windows
  build or player check in the lane. Native v3 identity now completes `map_markers` and `marker_types`.
  Merged counts are recorded above; cursor focus/freshness keeps that slot partial.

- **0.2.0-dev.32.23 native-services pass (mod API 0.2.47):** `kiln.players.character_name` and the thin managed
  `Players.CharacterName` wrapper carry v30 character names; `kiln.spawn.spawn_item_ex` and `Spawn.ItemWithRarity`
  expose the reflected pickup rarity under the caller's owner. The v36 adapter now checks removal facts, refunds
  the placing item and can drop forced contents through these native services. Host tests and managed compilation
  only, with existing slots/structs preserved and no API-version constant bumped in this lane.
  Native build also enables qualified material drops with owner/session fractional carry; EMF's `break_blocks` forwards
  the mode and treats pickup failure separately from uncertain writes. Its per-sphere drop position and exact-cell
  differences keep it partial. Native `kiln.abilities.buff_apply_item` and managed `Abilities.ApplyBuffWithItem` now
  connect the native's ItemId without inventory consumption; the EMF adapter carries it and still checks the result.
  Source-stat-copy differences keep `buff_apply` partial. Inline entity-hit callbacks/rules now use the native
  multicast seam; environment kinds still refuse. Directional doors now use a tracked native query program with world-GUID sidecars;
  environment observations are carried by native combat slice wraps. Environment before callbacks/rules remain unavailable.
  Managed worker callbacks and mutable-door counterparts need dispatch/owner-lifecycle support beyond thin wrappers
  and remain follow-up.

- **0.2.0-dev.32.23 (emf-world):** v19/v30 chat speaker and SYSTEM-mode translation now use
  `kiln.chat`'s typed/private and notice sends, under the EMF package's owner; the local host gets the existing
  `kiln.ui` notification. Queued calls cannot send into a later world/session, and synchronous native errors are
  returned. Empty lines are filtered as in EMF, so a trailing newline does not fail the native send.
  `tests/chat_test.cpp` covers the production adapter with ASan/UBSan via `tests/run.sh`; no game, upstream
  Lua DLL or Windows build was run. All four chat slots remain partial for the exact differences in their rows,
  so this chat change does not alter the merged counts. Door, removal, character-name and inline-hit additions
  use the new native services described above (mod API 0.2.47).

- **0.2.0-dev.32.17:** v43 `player_permissions` / Lua `world:permissions` carried on `kiln.players`, with the
  one-Pre-snapshot timing difference documented above; `EMF_PERM_KICK_BAN` follows the game's admin bit, as in EMF.
  `on_player` (v28; [players on Kiln](#players-on-kiln-v28)), `item_name` and `game_language`
  (v29) are carried, on Kiln's new pieces: `kiln.players`' `KILN_PLAYER_IN_GAMEPLAY` (row `players.gameplay`) and
  `kiln.content`'s `text_language` and `item_name` (rows `content.text_language`, `content.item_names`). The mods
  that asked for them (Companion; Mage Skills through the Lua host, whose log said `lua called on_player, not
  supported`) and the Lua host's `emf.on_player_*`, `emf.item_name` and `emf.language` get them. Existing Beastmaster
  buff-cleansing glue is unchanged.
  - Counts, recounted from the rows: 93 full, 30 partial, 21 not yet (was 91 / 28 / 25).

- **0.2.0-dev.31.13:** three parts of EMF's API that Beastmaster uses, on Kiln alone:
  - v32 buffs (all seven functions) and v35 `player_view` on Kiln's services: `kiln.playerstate` reads (with the new
    `KilnPlayerBuff.index`), the BuffRegistry collection, the game's `applyBuff` / `removeBuff` in kiln-emf's
    `kiln.abilities` programs, `kiln.content` texts, `kiln.client` and `kiln.render` for the view. Beastmaster's
    taming takes the debuffs off a tamed beast, and its spawn command uses the camera's direction.
  - v33 markers and v47's bar on `kiln.markers` ([above](#markers-on-kiln-v33-and-v47s-bar)): Beastmaster's beast
    and stable markers.
  - v39 enemy orders and v40 move orders on `kiln.creature_control` leases: Beastmaster's Training Grounds attack,
    its cancel on petting, and its check for another mod's move.
  - Counts, recounted from the rows: 91 full, 28 partial, 25 not yet (was 80 / 19 / 45).

- **Issue #141 (0.2.0-dev.32.23):** pinned EMF 0.6.22/v49 and Lua 1.42/1.43 source audit; v49 ABI/version admission,
  unchanged 1160-byte table, v48 compatibility preserved. Paths/Guard/CLEAR/villager movement use the native services above.

- **0.2.0-dev.30.8:** EmfApi v48 (EMF 0.6.20 by matenm and the EMF contributors, MIT): the table says version 48
  (still 1160 bytes), so a mod or `mod.json` that asks for v48 loads next to those built with EMF 0.6.19's SDK.
  `path_find`'s new `as_entity` and result fields answer "not available", as `path_find` itself.

- **0.2.0-dev.32.23, mod API 0.2.47 (emf-move):** native extended paths, typed NPC motion/replace-drop commands and
  synchronous calm; EMF creature calm/Guard, traversal/door results, villager movement/HOLD and peaceful enemy
  flags wired. Merged C counts are **103 full / 38 partial / 3 not yet** (three villager slots move not-yet → full;
  path_cancel moves not-yet → full, path_find not-yet → partial for native admission and scheduling). `enemy_order` damage
  is integrated by `emf-dmg` above; the slot remains partial for its lease/AI-state differences. Native/EMF host tests only;
  merged Windows/realexe/fptool/game and actual Lua execution remain unverified.
