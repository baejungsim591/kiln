# KAP/1: the Kiln Admin Protocol

Kiln.Admin (`mods/Kiln.Admin`) serves server administration over two transports that share one op table
(`Bridge.Execute`):
- the **file bridge** (for external admin tools): `requests/<id>.json` -> `results/<id>.json`, `state.json`;
- **KAP/1** over TCP on 127.0.0.1, described here. The launcher's `kiln_manage::admin` client speaks it directly, or
  through an SSH tunnel for remote servers, and falls back to the file bridge.

A web page (Kilnwarden's panel; Kiln Web Admin before its rename) gets the same KAP/1 frames as JSON over a WebSocket
from its host, which holds the admin token and speaks TCP KAP/1 to Kiln.Admin (section 12).

Rust types: `kiln_manage::admin::protocol`
(`Frame`, `KapErrorCode`, `Endpoint`, `Limits`). Test vector: `schema/fixtures/kap/handshake.json`.

## 1. Endpoint and token
- The listener binds **127.0.0.1 only**, on `kiln/data/kiln-admin/config.json` `"tcp": {"enabled": true, "port": 0}`
  (the default when the key is missing). Port 0: the server's query port number on TCP, then query port + 1000, + 2000
  ... + 9000 (10 tries), then any free port; a fixed port (useful for SSH tunnels) falls back to a free port with a
  warning when it is taken. `"tcp": {"enabled": false}` turns KAP off. endpoint.json says which port it got.
- When the listener is up, Kiln.Admin writes `kiln/data/kiln-admin/endpoint.json` atomically
  (`schema/admin-endpoint.schema.json`): `{format: 1, protocol: "kap/1", host: "127.0.0.1", port, pid, started, kiln,
  admin, server{id, name}, token: "admin-token", bridge}`. It deletes the file on unload. `pid` is the Windows pid (under
  Wine not a host pid), so a client tells a stale file (a crashed server) by the listener: connect refused = stale.
- `kiln/data/kiln-admin/admin-token`: 64 lower-case hex characters (an optional trailing newline) = 32 random bytes
  from the OS CSPRNG, created on first start with mode 0600 on Linux (Wine: the host file's mode; the folder is the
  server owner's). The HMAC key is the 32 decoded bytes. The op `admin_token_rotate` replaces it (section 6).
- Anyone who can read the token file can administer the server; that is the trust boundary (same as the file bridge
  folder today).

## 2. Framing
- A frame is `u32` little-endian payload length, then the payload: one UTF-8 JSON object with a string field `"t"`
  (the frame type). No BOM, no trailing data.
- Limits: a client frame larger than 1 MiB is a protocol error (`too_large`, then close); a length of 0 is `bad_frame`
  (fatal). Server frames are at most 16 MiB (`ready.limits.maxFrame`; clients read it from there): a result that would
  be larger is answered `res{ok: false, code: "too_large"}` instead.
- Unknown fields are ignored. An unknown `"t"` gets an `error{code: "bad_frame"}` and the connection stays open.
- Ids (`id`) are unsigned integers chosen by the sender of the request (`req`, `sub`, `unsub`, `ping`), unique per
  connection while in flight; the answer carries the same id.

## 3. Handshake
```
server -> hello  {"t":"hello","proto":"kap/1","nonce":"<64 hex>","kiln":"0.2.0-dev","admin":"0.2.0",
                  "server":{"id":"srv-4b8e2c","name":"Ember Isles"},"auth":["hmac-sha256"]}
client -> auth   {"t":"auth","proto":"kap/1","cnonce":"<64 hex>","mac":"<64 hex>","client":"kiln-launcher/0.2.0-dev"}
server -> ready  {"t":"ready","session":"<id>","mac":"<64 hex>","ops":[...],"topics":["state","log","metrics","spawners","raids","tally"],
                  "limits":{"maxFrame":8388608,"maxClientFrame":1048576,"inflight":64,"pingS":15,"idleS":45},
                  "restart":{"supported":"supported","via":"kilnctl","code":75}}
```
- `nonce` (server) and `cnonce` (client) are 32 random bytes each, sent as 64 lower-case hex characters.
- `mac = HMAC-SHA256(token, "kap1-auth\n" + nonce + "\n" + cnonce)`, lower-case hex; the nonces enter the message as
  their hex text (ASCII).
- The server checks `proto` (else `error{code: "version"}`, close) and the mac in constant time (else, after a 250 ms
  delay, `error{code: "auth_failed"}` and close).
- `ready.mac = HMAC-SHA256(token, "kap1-ready\n" + nonce + "\n" + cnonce)` proves the server knows the token too; the
  client closes when it does not match.
- `ready.restart` (since 0.2.0-dev.30.9; absent before): whether a stop asked for with `server_restart` comes back by
  itself. `{supported: "supported", via: "kilnctl", code: 75}` under kilnctl's systemd unit, else
  `{supported: "unknown", via: null, code: null}` (section 11). Not in `hello`: nothing more is said before the
  handshake.
- Before `ready`, any frame other than `auth` gets `error{code: "auth_required"}` and close. The handshake must finish
  within 5 s of the connection.

Test vector (`schema/fixtures/kap/handshake.json`):

| | value |
|---|---|
| token file | `000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f` |
| nonce | `202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f` |
| cnonce | `404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f` |
| auth message | `"kap1-auth\n" + nonce + "\n" + cnonce` |
| mac | `ef7614078851373ad50d58a39bd104753602237a30159343d9423520226e9a1f` |
| ready mac | `091f206355c6b66354a7fe484eef85df7919a5f105220f4877a9d6d21eeaf4cc` |
| hello frame | `c4000000` + the 196-byte payload in the file (`helloFrameHex`) |

## 4. Requests
```
client -> {"t":"req","id":7,"op":"teleport","args":{"entity":5,"x":100,"y":20,"z":-40}}
server -> {"t":"res","id":7,"ok":true,"op":"teleport","ms":38,"data":{...}}
server -> {"t":"res","id":8,"ok":false,"op":"heal","ms":0,"error":"entity must be an entity id","code":"op_failed"}
```
- `args` is the file bridge's request object without `"op"`; the op receives `args + {"op": op}`, so every op answers
  exactly as over the file bridge. `res` is the bridge's result object (`ok`, `op`, `ms`, `data` | `error`) plus `id`
  and, on failure, `code`: `refused` (since 0.2.0-dev.32.18: the op stopped before it changed anything; the bridge's
  result carries this code itself), `op_failed` (the op threw / AdminError: something may have changed), `unknown_op`
  (error `"unknown op <name>"`, as the bridge says), `busy`, `timeout`, `shutting_down`, `too_large`. `refused`,
  `unknown_op` and `busy` mean nothing happened; `op_failed` and `timeout` do not say so. Ops answer `refused` where
  they can prove it (so far `bases_remove_altar`); other ops' failures are still `op_failed`. A client treats a code it
  does not know like `op_failed` (the launcher's client does since 0.2.0-dev.32.18).
- Requests drain on the tick thread in Pre, at most 32 per step for all connections, oldest first. Async ops
  (teleport, give_item, mod_reload, ...) answer when they finish; responses may come out of order.
- At most 64 requests in flight per connection; more get `res{ok: false, code: "busy"}` at once. A second `req` with an
  id still in flight gets `error{code: "bad_frame", id}` (non-fatal).
- A request not answered within its op's budget (default 30 s; `mod_test` and `update_stage` 180 s, `backup_create`
  90 s, `save_now` 60 s, `mod_*` 45 s; since 0.2.0-dev.32.18 `world_ground` 30 s plus the request's own `timeoutMs`, and
  `bases_place_altar` 30 s plus three times its `timeoutMs`, 10 s each when it names none: the ground search, the tiles'
  load and the new base each wait up to it) gets `res{ok: false, code: "timeout"}`; a later result is dropped.

## 5. Subscriptions, pings, bye
```
client -> {"t":"sub","id":9,"topic":"state"}             server -> {"t":"res","id":9,"ok":true,"op":"sub"}
server -> {"t":"push","topic":"state","seq":1,"data":{...state.json...}}     (every 25 world steps)
client -> {"t":"unsub","id":10,"topic":"state"}          server -> {"t":"res","id":10,"ok":true,"op":"unsub"}
either -> {"t":"ping","id":11,"ts":1762257600123}        other  -> {"t":"pong","id":11,"ts":1762257600123}
either -> {"t":"bye","reason":"unload"}                  then close
```
- Topics: `state` (the same object as the bridge's `state.json`: clock, kiln, ready, players, deaths, spawned, combat,
  mods; every 25 world steps: about 1 s on an idle dedicated server, 0.42 s at 60 Hz), `log` (new `kiln.log` lines:
  `{"lines": [...]}`, batched per step, at
  most 256 lines per push), `metrics` (since 0.2.0-dev.30.9, see below), `spawners` and `raids` (since
  0.2.0-dev.31.33, see "Places, spawners, groups and raids" in section 8), and `tally` (see "Tally" below).
  `ready.topics` lists what this server offers;
  others get `res{ok:false, code:"unknown_topic"}`. `seq` counts pushes per topic from 1.
- `metrics`: every 2 s, to its subscribers only. While nobody is subscribed Kiln.Admin measures nothing and has no Post
  tick handler (a Post listener costs the server some parallelism). The first push comes about 2 s after `sub`.
  ```
  {"at": 1763913600000, "windowS": 2.003, "steps": 120, "stepsPerS": 59.91,
   "frameMs": {"avg": 16.7, "p50": 16.5, "p95": 18.1, "max": 20.3}, "tickMs": {"avg": 0.71, "p50": 0.55, "p95": 2.88, "max": 8.1},
   "memory": {"workingSet": 1060000000, "managedHeap": 21000000}, "cpu": {"percent": 41.2, "cores": 16},
   "gcPauseMs": 4.0, "players": 3}
  ```
  `at`: Unix milliseconds at the window's end. `p50` is there since 0.2.0-dev.31.33 (the median step of the window).
  `frameMs`: from one server step's start to the next (25 steps/s idle,
  about 60 with players). `tickMs`: one step itself, Kiln's Pre to Post (the world's sim and jobs); null when no step
  finished in the window. `memory`: the process's working set and the managed heap Kiln and every mod share, in
  bytes. `cpu.percent`: process CPU over the window, 100 = one core (null on the first push). `gcPauseMs`: garbage
  collection pauses in the window (the tick thread waits for them). `players`: players in game (null when Kiln.Players
  is not there).
- A new `state` subscription gets the latest state at once (right after the `res`), then every 25 world steps. `sub` again
  on a subscribed topic is ok (no duplicate pushes). A slow client whose send queue exceeds 4 MiB loses pushes (the
  next push has a gap in `seq`), never responses.
- Either side sends `ping` after 15 s without sending anything; a peer silent for 45 s gets `bye{reason: "idle"}` and is
  closed. Kiln.Admin also pings a peer that has been silent for 15 s, even while it is busy pushing, so answering its
  pings is enough to stay connected. The launcher pings from its own thread (not from the page), and closes and
  reconnects when the server has sent nothing for 45 s. Kiln.Admin sends `bye{reason: "unload"|"shutdown"|"restart"}`
  when it unloads (mod reload, server stop, a stop for `server_restart`) and closes every connection; a client's `bye`
  closes its connection.
- Connections: at most 4 at once; the 5th gets `error{code: "busy"}` and close.
- Reload safety: the listener runs on a background thread and stops in `OnUnload`; `reload-test kiln-admin 20` must
  report 0 leaks.

## 6. Errors
`{"t":"error","code":"…","message":"…","id":7?}`. Fatal ones (closed after): `bad_frame` for an unparsable payload,
`too_large`, `auth_required`, `auth_failed`, `version`, `busy` (connection limit), `shutting_down`, `internal`.
Non-fatal: `bad_frame` for an unknown `t`. Op-level failures are `res{ok:false, code}`, never `error`.

| Code | Meaning |
|---|---|
| `bad_frame` | not JSON, no `t`, unknown `t`, zero length |
| `too_large` | over the frame limit |
| `auth_required` | a frame before `ready` that is not `auth` |
| `auth_failed` | wrong mac |
| `version` | `proto` is not `kap/1` |
| `unknown_op` | no such op on this server (res) |
| `refused` | the op refused before it changed anything; `error` says why (res, since 0.2.0-dev.32.18) |
| `op_failed` | the op failed; `error` is its message; something may have changed (res) |
| `busy` | in-flight or connection limit |
| `unknown_topic` | no such topic (res) |
| `timeout` | the op did not answer in time (res) |
| `shutting_down` | Kiln.Admin is unloading |
| `internal` | a bug |

## 7. Versioning
- `proto` is `kap/1`. Within kap/1 only additions: new optional fields, new frame types (old peers answer
  `bad_frame` and go on), new ops and topics (discovered from `ready.ops`/`topics`), new error codes. A breaking change
  is `kap/2`; a server may then offer both (`hello.proto` = the newest, `auth.proto` picks).
- Clients must check `ready.ops` before calling an op (`useHasOp`).

## 8. Ops
The op table is the file bridge's (`mods/Kiln.Admin/Ops*.cs`). Changes ops make (creature layers, content values) belong to Kiln.Admin and revert when it unloads,
like any mod's. Arguments are the request's fields; `entity` is a player's entity id unless noted. Source of
truth for each op's arguments and result: its `Ops.*.cs` file.

**Display names** (since 0.2.0-dev.31.35). Answers that name a game thing carry `displayName` beside their name fields:
what players call it, never null and never the debug name as it stands. It is the game's own text (in the host's game
language; English on a dedicated server that has a Kiln catalog), else Kiln's shipped name, else the mod's own name, else a
readable name made from the debug name (`Material_T2_Ore_Copper` is "Copper Ore (T2)"); see
[display names](../modding/display-names.md). The fields that were there keep their meaning: `name` (a name a source
has, else the mod's name, else the debug name; on a hosting client the game's text in its language), `debug`, and
`creature_catalog`'s `display` (the catalog's name or ""), although Kiln's own `DisplayName` members are never null or
empty since then. The ops: `inventory` (each slot that holds an item), `item_search`, `creature_catalog`,
`creature_near`, `creature_inspect`, `creature_set`, `gamedata_search` and `gamedata_definitions` (buffs, perks, skill
nodes and items by the game's or the mod's name; templates, arsenals and sequences derived), `skill_nodes`, `skill_tree`
(the ability item's name for a node the game's texts do not name here), `knowledge_npcs`, `quests_list`, `quest_state`
and `content_entry`.

| Area (file) | Op | Arguments |
|---|---|---|
| core (AdminMod.cs) | `ping` | - |
| | `status` | - (kiln, features, ops) |
| players (Ops.Players.cs) | `players` | - |
| world (Ops.World.cs) | `enemies` | near?, radius? |
| | `teleport` (async) | entity, x, y, z, safe? |
| | `teleport_to_player` (async) | entity, target |
| items (Ops.Items.cs) | `inventory` | entity |
| | `give_item` (async) | entity, item, count?, level?, rarity? |
| | `item_search` | q, ids? (up to 50 numeric item IDs matched by the client's localized names, best match first). Returns up to 50 distinct items from the server's text search and candidate IDs present in its catalog. Results are `{id, name, debug, gear, category, rarity, maxStack, levelMin, levelMax, blueprint}`; `category` and `rarity` are the game's names, e.g. `Weapons`, `Rare`, or a number as text for a value Kiln has no name for. The fields after `gear` are available since 0.2.0-dev.31.34. Older servers ignore `ids` and search by `q` alone. |
| spawn (Ops.Spawn.cs) | `spawn` (async) | guid, count?, x?, y?, z?, spread?, level? (a whole number from 1), health? (above 0), damage? (above 0) (since the release after 0.2.0-dev.32.27; as `creature_spawn`) -> {spawned, failed, reason, level, health, damage} (the last three what was applied, null the game's own) |
| | `spawn_item` (async) | item, amount?, x, y, z |
| | `despawn_spawned` | - |
| settings (Ops.Settings.cs) | `settings_get` | paths? |
| | `settings_set` | path, value |
| | `settings_save` | - |
| chat, time (Ops.ChatTime.cs) | `broadcast` | text |
| | `tell` | entity, text |
| | `command` | line |
| | `command_run` | line, steamId?, source?, level? (section 11); the result also has `source` |
| | `commands` | - |
| | `time_get` | - |
| | `time_set` | hours? / clock? / mode? |
| | `weather_reset` | - |
| combat (Ops.Combat.cs) | `health` | entity (any entity) |
| | `heal` | entity, amount? |
| | `god` | entity, on? (toggles without it). Since 0.2.0-dev.31.32 god mode is the player's: it ends when they leave, also when the next player gets their entity id; since 0.2.0-dev.31.33 it is the God switch of the player's powers (below) |
| | `kill` (async) | entity (any entity) |
| | `damage` (async) | entity, amount, attacker? |
| rules (Ops.Rules.cs) | `creative` | entity, on? (toggles whole mode without it); or entity, effect (modular Creative effect name), on (explicit boolean required). Effect mutations require active Creative and preserve other owners/preset exclusions/server policy. Returns effects status; no new privilege or operation name. Refused for a player whose game has no Kiln with the rules channel |
| | `rules` | entity? (the hooks, presets, active rule sets, creative players; with entity that player's rules and modular effect status; remains read-only) |
| | `creative_give` | entity, item (name or id), count? (1..one stack, at most 9,999), level? (gear's range), rarity? (Common/Uncommon/Rare/Epic/Legendary string); async, refused unless the player is in creative mode; one pending take per player, 250 ms between admissions |
| | `creative_cycle` | mode: normal, stopped or fast (the day and night cycle for the whole world, this session) |
| saves (Ops.Saves.cs) | `save_now` (async) | - |
| | `save_status` | - |
| | `backup_list` | - |
| | `backup_create` (async) | name? |
| | `backup_restore` | name (staged for the next start) |
| | `backup_cancel_restore` | - |
| | `backup_delete` (0.2.0-dev.31.31) | name (a backup's `folder` from `backup_list`) -> `{deleted, bytes}`. Only a folder `backup_list` lists, by name (A-Z a-z 0-9 - _ ., no separators, no `..`, nothing absolute), directly in Kiln.Saves' backup folder, never one staged for restore and never one that is or holds a link; kiln.log says who deleted what. Kilnwarden's backup schedules use it for their own backups only (keep-K) |
| gameplay (Ops.Gameplay.cs) | `gameplay_status` | - -> Kiln.Gameplay's counters; since 0.2.0-dev.32.1 also `zoneEffects: ["heal", "calm"]` (the zone effects this Kiln.Admin has: a client shows the heal and calm switches only when listed), `calmActive`, `calmReason` (as in zones_list); since 0.2.0-dev.32.3 also `zoneShapes: ["sphere", "box"]` (the shapes zones_add takes: a client offers a box only when listed) |
| | `zones_list` | - |
| | `zones_add` | name, x, y, z, radius, deny?, owners?, allowAdmins?; since 0.2.0-dev.31.33 also kinds?, pvp?, base?; since 0.2.0-dev.32.1 heal?, calm?; since 0.2.0-dev.32.3 shape?, size? (below). On a zone that is there already (by name), every key the request leaves out keeps what the zone had, so an edit may send only what it changes: since 0.2.0-dev.32.1 also `deny`, `owners`, `allowAdmins`, `x`, `y`, `z` and `radius` (before, deny went back to the five defaults, owners to none and allowAdmins to true, and the centre and radius had to be sent). A new zone needs x, y, z and radius (or `shape: "box"` and `size` instead of radius, or `base`) and gets the five default denies (build, break, terraform, interact, loot), no owners and `allowAdmins: true`. `deny: null` gives the defaults, `owners: null` or `[]` none, `allowAdmins: null` true |
| | `zones_remove` | name |
| content (Ops.Content.cs) | `content_status` | - (also definitions, placeholders, missing[]) |
| | `content_get` | kind, entry, field |
| | `content_set` | kind, entry, field, value |
| | `content_reset` | kind, entry, field |
| | `content_fields` | kind |
| | `content_search` | kind, q, limit? (answers `{id, name, modified}` and, since 0.2.0-dev.31.35, what the entry is to a player: `display` (an item's name; a recipe's: its first result's; left out where nobody has one, never the debug name), `item` (that item's number), `icon` (its debug name), `rarity`, `category`, `gear`. Items and loot are found by the item's display name too, recipes by the display name of their first result, and an entry whose display name is `q` comes first as one whose debug name is) |
| | `content_entry` | kind, entry (the same `display`, `item`, `icon`, `rarity`, `category`, `gear` since 0.2.0-dev.31.35; a recipe's `inputs`/`outputs` and a drop table's `stacks` carry each item's `id` and `display`) |
| | `content_recipe` | entry (stacks as `content_entry`'s) |
| | `content_definitions` | - |
| | `content_report` | - |
| | `content_dump` | - |
| | `content_reload` | - |
| | `sync_status` | - |
| config, permissions, commands (Ops.Config.cs) | `config_list` | - |
| | `config_get` | id |
| | `config_set` | id, path, value |
| | `config_reload` | id |
| | `permissions_get` | - |
| | `permissions_check` | node, steamId \| entity |
| | `permissions_player_node` | steamId, node, allow (true/false/null), name? |
| | `permissions_player_group` | steamId, group, add?, name? |
| | `permissions_group` | group, admin?, inherits?, node?, allow? |
| | `permissions_group_remove` | group |
| | `permissions_map_user_group` | userGroup, groups |
| | `permissions_reload` | - |
| | `commands_describe` | source?, level? (the commands that source may run, with each argument's form data; section 11) |
| | `command_complete` | text, steamId?, source?, level? |
| | `events_stats` | - |
| mods (Ops.Mods.cs) | `mods` | - |
| | `mod_load` (async) | folder (a folder name under kiln/mods) |
| | `mod_reload` (async) | id |
| | `mod_unload` (async) | id |
| | `mod_test` (async) | id, filter? |
| | `crash_reports` (async) | name? (one report's text) |
| creatures (Ops.Creatures.cs; when Kiln.Creatures is loaded) | `creature_status` | - |
| | `creature_catalog` | filter?, kind? (enemy, wildlife, animal, villager) |
| | `creature_near` | x, y, z, radius (<= 2000) |
| | `creature_inspect` | entity (any entity) |
| | `creature_stats` (0.2.0-dev.32.17; needs kiln.gamedata, Kiln.Settings and kiln.creatures' `creatures.stats`) | template (name, display name or GUID), level (a whole number from 1), players? (a whole number from 1, default 1) -> {template (GUID), templateName, displayName, boss, level, levelMax, players, scaled, health, damage, damageFactor, worldHealthFactor, worldDamageFactor}: the absolute numbers the game gives a creature of that template, computed with the game's own formulas from the game's data (the world's balancing table, the template's EnemyScaling and DamageMod, the world's enemy or boss health and damage factors). `level` is the one the game uses (at most `levelMax`, as the game keeps it); `players` the count the game scales for (at least the template's minPlayerCount). `health`: its maximum health; `damage`: the damage of an attack whose damage distribution adds up to 1 (each attack does its share), before the target's armour, resistances, block and crits; `damageFactor`: its DamageMod. `scaled` false (a template with no EnemyScaling): health, damage and damageFactor null; no DamageMod: damage and damageFactor null. Kiln.Admin's own health and damage factors (spawners, groups, `creature_spawn`) come on top. The two numbers of the formulas that are in the game's code, not its data (MaxHealth's growth per level, an attack's attribute points per level), kiln.creatures reads from the running exe (sigdb `creatures.stats`); on a build where it could not, the op is off and its error gives the capability's reason. The formulas: [docs/re/creatures.md](../../re/creatures.md) "Level, players and the absolute numbers" |
| | `creature_set` | entity, field (level, faction, scale, xp, speed, damage, home, loot-labels, loot-slots, loot-off, feature-on, feature-off, arsenal, resist:&lt;kind&gt;), value (number, text, true/false, {x,y,z}, [min,max]) |
| | `creature_ai` | entity, path (component.field), value? (sets) |
| | `creature_reset` | entity |
| | `creature_spawn` (async) | what (variant id or template), x, y, z \| place (0.2.0-dev.31.33), count? (a whole number from 1), level? (a whole number from 1), health? (above 0), damage? (above 0; kiln.creatures still caps the damage multiplier at ×1000 until 0.2.0-dev.32.18) (0.2.0-dev.31.33; no upper ends of Kiln.Admin's since 0.2.0-dev.32.17) -> {what, entities, level, health, damage}; tag "admin", kept when Kiln.Admin unloads (level, health and damage then go back to the template's). See "Places, spawners, groups and raids" below |
| | `creature_variants` | - |
| | `creature_command` | entity, action (attack, guard, stopguard, stay, heal, moveto), target? \| x, y, z |
| places (Ops.Places.cs, 0.2.0-dev.31.33; always) | `places_list` | - -> [{name, pos, note}] |
| | `places_set` | name, x, y, z, note? (adds, or replaces the place of that name) -> the list |
| | `places_remove` | name (refused while a spawner or raid uses it) -> the list |
| spawners (Ops.Spawners.cs, 0.2.0-dev.31.33) | `spawners_list` | - -> [{id, name, what, place, x?, y?, z?, count, level, health, damage, respawnSeconds, radius, spread, enabled, pos, status: {id, alive, active, nextRespawnAt, error}}] |
| | `spawners_set` | id?, name, what, place? \| x, y, z, count (a whole number from 1), level?, health?, damage? (as `creature_spawn`), respawnSeconds (nonnegative, 300), radius (nonnegative, 128), spread? (nonnegative, 4), enabled (true) -> the list |
| | `spawners_remove` | id -> the list |
| | `spawners_reset` | id? (none: every spawner) -> the list |
| groups, raids (Ops.Raids.cs, 0.2.0-dev.31.33) | `groups_list` | - -> [{name, lines: [{what, count, level, health, damage, loot}], size}] |
| | `groups_set` | name, lines (1-16): [{what, count (a whole number from 1), level?, health?, damage? (as `creature_spawn`), loot?: "game" \| "none" \| a loot label collection's GUID}] -> the list |
| | `groups_remove` | name (refused while a raid uses it) -> the list |
| | `raids_list` | - -> {raids: [{id, name, group, zone, place, everyMinutes, onlyWhenOccupied, warnSeconds, enabled, nextAt, waiting, running}], active: [run], recent: [run]} |
| | `raids_set` | id?, name, group, zone \| place, everyMinutes? (nonnegative; none: no schedule), onlyWhenOccupied (true), warnSeconds (nonnegative, 30), enabled (true) -> as raids_list; a raid on a calm zone is kept, with `warning` in the answer (its creatures leave the players inside alone) |
| | `raids_remove` | id (a running raid ends) -> as raids_list |
| | `raid_launch` | id, warnSeconds? \| group, zone \| place, name?, warnSeconds? (0) -> the run |
| | `raid_stop` | id? (a run id or a raid id; none: every running raid) -> as raids_list |
| game data (Ops.GameData.cs; when kiln.gamedata is loaded) | `gamedata_status`, `gamedata_configs` | - |
| | `gamedata_definitions` | - (the clone entries of every section) |
| | `gamedata_search` | section, q?, limit? (default 200, max 2000) |
| | `template_get`, `arsenal_get`, `sequence_get` | entry (name, GUID or 0x id; arsenals also `template:<name>`), path? (none: the whole entry) |
| | `template_set`, `arsenal_set`, `sequence_set` | entry, path, value (pack JSON) -> `{applied, value}` |
| | `template_reset`, `arsenal_reset`, `sequence_reset` | entry, path -> `{reset, value}` |
| | `template_fields` | entry, prefix? (at most 2000 fields) |
| | `gamedata_get`, `gamedata_set`, `gamedata_reset` | section (templates, arsenals, sequences, buffs, perks, skills, items), entry, path, value? |
| | `gamedata_dump` | section, entry? |
| world editing (Ops.Build.cs; when kiln.build is loaded) | `build_status` | - -> Build.Status counters + `grid` {cellSize, origin, cellsX, cellsZ, tileCells, level} |
| | `world_ground` (async, 0.2.0-dev.32.17, Ops.Ground.cs; also needs Kiln.Map) | x, z, load? (true), timeoutMs? (10000; any wait above 0), from? (1500: the height the search starts at) -> {x, z, y, loaded, material?, voxel?, reason?}: the ground at a map spot, also where no player is, with the search of a map action's `FindGroundAsync` (voxel rays down the column; where part of it is not streamed in, one `Build.Load` of the column, then the rays again on each step until they answer or `timeoutMs` runs out: no retry count of Kiln's own since 0.2.0-dev.32.18, before which it could stop after about 2 s with `retry-cap`; over KAP/1 the answer waits for the whole `timeoutMs`, section 4). `y`: the first air-to-solid crossing below `from`, or null; `loaded`: the column was read to its end, so a null `y` with `loaded` true means no ground between `from` and -200; `material` (the game's material id) and `voxel` (the raw u16 cell) with a `y`; `reason` with a null `y`: no-crossing, invalid-range, not-loaded (`load` false and the column is not streamed in), load-failed, deadline (`timeoutMs` ran out before the column was read: still not streamed in, or held by the step's ray budget), refused (`timeoutMs` ran out on a lasting refusal such as OutOfGrid), no-mod-context or exception:&lt;type&gt; (retry-cap only before 0.2.0-dev.32.18) |
| | `build_bases` | - -> [{altar, center, half, abandoned}] |
| altars (Ops.Altars.cs; listed on every Kiln.Admin since 0.2.0-dev.31.32) | `altars_list` | - -> `{altars[{entity, id?, base?, name?, pos{x,y,z}, center{x,y,z}, half{x,y,z}, level?, abandoned}], flameLevel?, limit?}`: the placed Flame Altars for the admin map. One row per build zone of `Build.Bases`; `id` (the altar's own id) and `base` (its base's id) from Kiln.Blocks' `Bases.All`, `name` the name a player gave the altar (`Items.ContainerName`), `pos` the altar's own position (`World.Position`, else the zone's centre), `level` the altar level whose full size in the table the game runs with is the zone's (absent when two levels share it, as the game's 4 and 5 do), `flameLevel` and `limit` (the altars it allows) from `Build.BaseLimits`. A read that is off here leaves its fields out. The game keeps no owner or builder of an altar. Without kiln.build: an error that says so. Read-only |
| | `build_regions` | - -> {keptChunks} |
| | `build_release` | box {x, y, z, sx, sy, sz} in cells (or those fields at the top level) -> {released} |
| | `build_read` (async) | x, y, z, sx, sy, sz in cells (a cell = world metres / grid.cellSize), at most 65536 cells -> {box, corner (world), cells, solid, data}: base64 of u16 LE cells (low byte material, high byte fill), index (z*sy + y)*sx + x |
| | `build_shape` (async) | **edit** (dig, add, flatten, smooth, paint, replace; `op` names the request, so the spec's `op` is `edit` here), shape (box, sphere, cylinder; default box), x, y, z, hx (radius), hy?, hz? (0-64 m), material? (add, paint, flatten), from?, to? (replace), level? (flatten), strength?, passes? (smooth), flags? (list of InBases, RespectZones, AllowAltars, DryRun, Transient) -> {cellsChanged, blocksWritten, verified, kept, box, ms, refusal (None, Zone, Base, NotLoaded, DryRun), zone}; inside a player base without InBases: refusal Base |
| | `build_props` | min {x,y,z}, max {x,y,z}, filter? (placed, saved, all, static) -> at most 1000 [{entity, template, templateName, pos, item, kind, flags}] |
| | `build_prop_place` | template (name or GUID), x, y, z, yaw? (degrees), item?, flags? (list of InBases, RespectZones, AllowAltars, DryRun, Transient, Unloaded) -> the prop. `Unloaded` (0.2.0-dev.32.17, props only: the other build ops refuse it) places a prop where the voxel tiles are not streamed in (nobody near): a prop reads no cells |
| | `build_prop_remove` | entity -> {removed} |
| | `build_schematics` | - -> the `.kschem` files in kiln/data/kiln.build/schematics: [{name, bytes, size [x,y,z], props, hash}] |
| | `build_capture` (async) | name (A-Z a-z 0-9 . _ -, at most 64), min {x,y,z}, max {x,y,z} -> saves `<name>.kschem`; {name, size, props, hash, bytes} |
| | `build_paste` (async) | name, x, y, z, rotation? (0, 90, 180, 270), mode? (replace, merge), flags? -> {box, cells (as build_shape), propsPlaced, propsFailed, propsCleared, journalId, ok} |
| | `build_undo` (async) | owner? (`admin` = Kiln.Admin's own edits, the default; `player:<entity>`; a mod id) -> {id, label, cellsRestored, cellsKept, propsRemoved, propsRestored, complete}; fails when there is nothing to undo |
| | `build_history` | owner? (none: every owner) -> [{id, owner, label, kind, at, cells, propsPlaced, propsRemoved}] (this session's journal; Kiln.Admin's owner is `kiln-admin`) |
| | `build_placeonce_list`, `build_placeonce_forget` | mod? (only `kiln-admin`: PlaceOnce records are per mod), key (forget) -> [{key, placedAt, at, rotation, schematic, hash, cells, props}] / {forgotten} |
| replication (Ops.Repl.cs; when Kiln.Replication is loaded, [../services/replication.md](../services/replication.md)) | `repl_stats` | off? (true: Kiln's own counters off) -> the `ReplPeerStats` rows per peer and channel; the first call turns Kiln's counters on and returns no rows yet |
| | `repl_watch` (async) | entity, peer? (a name or peer id; none: every peer), seconds? (1..30, default 3) -> the `ReplSent` events of that time and the `ReplWatchEnded` reason when the watch ended before |
| | `repl_capture` | peer, seconds (1..600) -> the capture file's name under `kiln/logs` (`repl-<peer>-<utc>.jsonl`); one capture at a time |
| | `repl_component` | name -> the `ReplComponentInfo` (index, size, hash, replication bit, versioned, custom codec, channels) with `found: true`; `{found: false}` for an unknown name |

More ops (both transports serve them):

| Op | Arguments | Result |
|---|---|---|
| `admin_info` | - | `{admin, kiln, api, protocol: "kap/1", transports: ["file","tcp"], endpoint: {host, port} \| null, server: {id, name}, uptimeS, connections, ops, topics, restart: {supported, via, code, request}}` (`restart`: as `ready.restart`, plus `request`, the restart under way or the last one, as `server_restart` answers it, or null) |
| `server_restart` | seconds? (0 to 3600, default 60), message? (one line, at most 200 characters: added to the notices of a minute or more), by? (at most 120 characters; default the KAP client's name) | `{state: "counting", by, requested, secondsLeft, message, error: null, via: null, restart: {supported, via, code}}`. A countdown in chat, the world save, then the server's own stop (section 11). Fails while one is under way |
| `server_restart_cancel` | by? | `{canceled: true}`; only while counting down |
| `supervisor_get` (0.2.0-dev.31.31) | - | `{config, configError, state, fresh, restart}`: `kiln/data/kiln-admin/supervisor.json` as the supervisor uses it (the defaults when it is missing or can't be used, with why), the supervisor's `supervisor-state.json` (or null), whether its heartbeat is recent, and restart support now ([servers.md](servers.md) "Supervision") |
| `supervisor_set` (0.2.0-dev.31.31) | crashRestart? `{enabled?, limit? (1-10), windowMinutes? (1-1440), backoffSeconds? (1-8 waits, 0-3600 s)}`, updateOnRestart?, by? | `{config}`: writes supervisor.json (a change of the settings in use). Any other key is refused: it never names a program or a path (the SteamCMD location is the supervisor's own setting). kiln.log says who changed it |
| `login_mint` | consumer (1 to 64 of `a-z 0-9 . _ -`), label? | KAP only. `{secret: <64 hex>, consumer, expiresAt, ttlS: 60}` (section 11) |
| `login_redeem` | consumer, secret | KAP only. `{role: "owner", consumer, label, mintedBy, mintedAt}`; a wrong, used or expired secret fails |
| `network_status` | - | Kiln.Network: `{config: <network.json values>, configFile, configError, serverId, serverName, kiln, modpack, advertise, pending, required: [{id, version, hash, kind, name}], clients: [{entity, name, state, kiln, version, lab, mods: [{id, version, side}], missing: [...], warnings, roundTripMs}], transport: {...}}` (`pending`: the required mods' kdh1 are still being computed) |
| `network_reload` | - | re-reads `kiln/config/network.json`, hashes the required mods again; returns `network_status` |
| `native_status` (async) | - | the content of `state/native.json` (with `present: false` when there is none) plus `chain` (`state/boot.json` `chain[]`) and `boot` (its kiln, pid, written, policy, hooks, safeIdle, native, profile) |
| `log_tail` (async) | lines? (default 200, max 5000), file? (`kiln` = kiln/logs/kiln.log, the default; `game` = the game's enshrouded_server.log; or a file name under kiln/logs, no paths) | `{file, lines: [...], size}` |
| `world_status` | detail? | Kiln.Quests' world progress: `{index, flame, difficulty, spires, bosses, survivors, counts, players}`; `detail` adds `shrines`, `shroudRoots`, `obelisks` (docs/kiln/services/world-progress.md) |
| `world_status_player` | target (entity or name) | one player's progress: counts, every spire, shrine, root, obelisk and tracked boss with that player's value, started quests |
| `world_chests` | x, y, z, radius? (default 8, max 64) | `{chests: [{lootId, template, position, loaded, entity, opened, looted}]}` |
| `admin_token_rotate` | - | writes a new `admin-token`, returns `{rotated: true}`; every other connection gets `bye{reason: "token"}`, the calling one stays open |

### Powers, item edits and progression rules (0.2.0-dev.31.33)
For Kilnwarden's pages (the Kiln Launcher's admin pages do not show them). Every change logs one `kiln-admin:` line.

| Op | Arguments | Result |
|---|---|---|
| `powers_get` (Ops.Powers.cs) | entity | `{entity, name, god, stamina, mana, noFall, aura}` |
| `powers_set` | entity, god?, stamina?, mana?, noFall?, aura? (true/false; a switch not sent keeps its value) | as `powers_get`. God, stamina, mana and no fall damage are one Kiln.Rules rule set per player (`kiln-admin:powers`: `Invulnerable`, `MinStamina` 1, `MinMana` 1, `NoFallDamage`); `god` answers the effective god mode (false when rules.json denies `invulnerable`). The heal aura: players within 12 m of the player regain 4 % of their maximum health every 2 s. Every power ends when the player leaves (a new entity id user starts with none) and when Kiln.Admin unloads; nothing is saved |
| `item_edit_fields` (Ops.ItemEdits.cs) | - | the items registry's single-value fields that can be edited: `[{field, type: int\|float\|bool\|enum\|time, applies: now\|worldLoad\|restart, min, max, unit, joinedClient, values?}]` |
| `item_edits_list` | - | `[{item, field, value, applies}]` |
| `item_edits_set` | item (a Kiln id; a bare name means `game:<name>`), field (an items field: `maxStack`, `damage.cut`, `rarity`, ...), value (as a data pack writes it: a number, true/false, an enum's Kiln name, seconds) | `{item, field, value, applies, live, edits}`. Checked against the registry schema (type, whole numbers, min/max, enum names); at most 512 edits; a second edit of the same item and field replaces the first. `live`: a field that applies now or at world load is applied at once as a live registry change (`{applied, outcome, reason}`), null for a restart field |
| `item_edits_remove` | item, field | `{removed, item, field, applies, live, untilRestart, edits}`; the live change is reverted; a value the start applied stays until the next start (`untilRestart`: a restart field, or an edit this start's registry stage read: a live revert goes back to that value) |
| `progression_rules_get` | - | `{levelCap, skillPointsPerLevel, skillCost, applies: {levelCap: "restart", skillPointsPerLevel: "restart", skillCost: "now"}, running: {levelCap, skillPointsPerLevel} \| null, skillCostNote}` (null: the game's value; `running`: what this start reads, when the registry is up) |
| `progression_rules_set` | levelCap? (1..1000, null: the game's), skillPointsPerLevel? (0..100 and the schema's range, null: the game's), skillCost? (1, 0.5 or 0) | as `progression_rules_get`. The level cap and the skill points apply at the next restart; the skill cost at once, as a Kiln.Rules rule set for everyone (`kiln-admin:progression`, `PlayerRules.SkillCost`; a player's game needs Kiln for its skill screen to allow the cheaper unlocks) |

**Where they are kept.** `kiln/data/kiln-admin/registry-edits.json` (`format: 1`, written atomically): the item edits, the
level cap, the skill points per level and the skill cost. Kiln.Admin writes the item edits, the level cap and the skill
points as a data pack's registry section in its own folder (`kiln/mods/kiln-admin/content/registry-edits.json`, a
comment says not to edit it), which the registry stage reads at every start, restart fields included. The edits are in
the section's `final` stage: they win over every mod's `alter` of the same field whatever the load order; a later mod's
own `final` and `Content.*` code still sit above them (registry.json and the Conflicts view name the winner). With no edits
there is no file, and the registry start stays lazy. Kiln.Admin has no `OnRegistry`. At load, a pack that differs from
the kept edits (a Kiln update replaced the folder) is written again and its now and world-load fields are applied live;
its restart fields wait for the next start (kiln.log says so). The pack is a side-`server` mod's, so its client-held
balance values never take part in the join's registry comparison: players' games keep their own level cap on their
screens, the server decides. What players' games show of an item edit is the field's `joinedClient` (`item_edit_fields`
answers it): `now` and `worldLoad` fields reach Kiln clients with ContentSync on (a world-load field at their next world
load), `serverOnly` fields need no copy, and `restart` fields and games without Kiln keep their own values (a stack size
or a tooltip may show the game's number while the server uses the edit). The skill cost rule is applied again at every
load.

Staged updates (0.2.0-dev.30.9, `Ops.Updates.cs` and `Staging.cs`; [staged-updates.md](../staged-updates.md)). A mod or
Kiln update is staged while the server runs and applied at its next start, before anything loads it. The previous
version is kept for a rollback. Kiln.Admin only stages from files that are already on the server: downloading and
checking signatures is the caller's job (Kilnwarden). `unit` is `"kiln"` or `"mod.<folder>"` (a folder under
`kiln/mods`; since 0.2.0-dev.32.25 also a `.kiln` file there or in `kiln/disabled/kiln`, `"mod.<file>.kiln"`: see
[staged-updates.md, Packages](../staged-updates.md#packages-kiln-since-020-dev3225)). `by` (optional, at most 120 characters, default `"kiln-admin"`) says who asked; it goes into the records
and `kiln.log`. Dedicated servers only: on a game client `update_stage`, `update_remove` and `update_rollback` are refused.

| Op | Arguments | Result |
|---|---|---|
| `update_list` (async since 0.2.0-dev.32.25) | - | `{units: [{unit, kind: "kiln"\|"mod", folder, id, package (mod: a `.kiln`; since 0.2.0-dev.32.25), enabled (mod: on, off, or null when not installed; since 0.2.0-dev.32.25), current: {version} \| null, staged: {version, from, staged, by, label, files, bytes, remove, removal, package, replaces: [path] \| null} \| null, previous: {version, replacedBy, kept, reason} \| null, rollback: {requested, by} \| null, probation: {state, version, error} \| null, open}], results: [the newest 20 result records], incoming}` (`open`: a change waits for the next start to finish it; `incoming`: the folder sources must sit in; `staged.removal`: true for a staged removal (`update_remove`, 0.2.0-dev.31.31), whose `version` is `""` and `from` the version it removes). Since 0.2.0-dev.32.25 every installed package (`kiln/mods/*.kiln`, `kiln/disabled/kiln/*.kiln`) is a unit here, with its manifest's id and version; `staged.package` is true for a package and `staged.replaces` lists the other copies of the mod it replaces |
| `update_stage` (async) | kind (`mod` \| `kiln`), source (a folder under `kiln/staged/incoming`: a name there or a full path; copied, never moved; since 0.2.0-dev.32.25 a mod may be one `.kiln` file there, with `files: [{path: "<its file name>", sha256}]`: it goes to `kiln/mods/<id>.kiln` in place of every other copy of the mod, folder or package, and on or off as the mod is now; the copy is checked with Kiln.Host's package reader and refused with its reason when invalid; `folder` is refused with it), id? (mod: must match its `kiln.mod.json`), folder? (mod: default the `kiln/mods` folder that holds that id now, else the id), files? (`[{path, sha256}]`: the caller's list from the archive it checked; the source must match it exactly, and every file is checked again on the bytes it copies), label?, sha256? (kiln: the bundle zip's, for the receipt), by? | `{unit, staged: {version, from, staged, by, label, files, bytes, remove}, note}`. Refused: a source outside `kiln/staged/incoming`, a link or a bad path in it, an update or a rollback of that unit already waiting (cancel it first), a change still open, a mod folder Kiln's receipt lists (it updates with Kiln), a mod folder named by another folder's Windows short name, a Kiln bundle whose bytes are not its `kiln-runtime.json`'s or that would write outside what a Kiln update may write (never `kiln/data`), a `dinput8.dll` that is not Kiln's, a Kiln version that is installed already, too little free space (the copy must leave 2 GiB plus the world's savegame folder free on the volume of `kiln/staged`; the error says how much is needed and how much is free). A staging that outlasts its 180 s budget still finishes (the reply is a timeout): `update_list` says whether the unit is staged |
| `update_remove` (async, 0.2.0-dev.31.31) | folder (a folder under `kiln/mods`; since 0.2.0-dev.32.25 also a `.kiln` file name, found in `kiln/mods` or `kiln/disabled/kiln`), id? (must match its `kiln.mod.json`), label?, by? | `{unit, staged: {version: "", from, staged, by, label, files: 0, bytes: 0, remove: null, removal: true}, note}`. The folder goes at the next start, before anything loads it, into the kept version, so one `update_rollback` puts it back; nothing is removed while the server runs. `update_cancel` takes it back as it does an update. Refused: a folder that is not there, a file, a link or a junction, a folder named by another one's Windows short name, a folder Kiln's receipt lists (it goes with Kiln), an id that is not its `kiln.mod.json`'s, an update, removal or rollback of that unit already waiting, another unit's staged change that replaces it (since 0.2.0-dev.32.25; cancel that first), a change still open, a file path the kept copy would make longer than Windows allows |
| `update_cancel` | unit (a package's too, since 0.2.0-dev.32.25) | `{unit, canceled: ["update"?, "rollback"?]}` (`"update"` also for a staged removal); fails when nothing waits |
| `update_rollback` | unit (a package's too, since 0.2.0-dev.32.25: the rollback puts back every copy the change replaced and takes the package away) | `{unit, requested: true, to, from, note}` (`to` = the kept version; `""` when it was not installed before, so the rollback removes it); fails without a kept version, while an update of that unit is staged, while another unit's staged change replaces its entry (since 0.2.0-dev.32.25), or (Kiln) once kilnctl or the launcher installed Kiln since the change (a rollback would mix two versions) |

Since 0.2.0-dev.32.25 each entry of the `mods` op also says `package` (true when it was loaded from a `.kiln`) and
`unit` (`"mod.<name>"` when its folder or file sits in this server's `kiln/mods`, so the update ops manage it; null for
a profile's or the Library's copy).

### Places, spawners, groups and raids (0.2.0-dev.31.33)

Kilnwarden only: the Kiln Launcher does not show these; its `@kiln/admin-ui` pages are
`AdminSpawnersPage` and `AdminRaidsPage`, and `launcher/src/admin/api/creatures-admin.ts` has the typed calls.
- **Files.** `kiln/data/kiln-admin/places.json`, `spawners.json`, `groups.json`, `raids.json`: `{"format": 1, "<kind>":
  [...]}`, written atomically at every change. Each change logs one `kiln-admin:` line. Names are 1 to 48 characters;
  at most 128 places; no Kiln-side count limit on spawners, groups, group lines or raids. Every write op answers the new list.
- **Spawners.** Once a second Kiln.Admin looks at the players in game. A spawner is *active* while one is within its
  radius: it spawns its missing creatures, and a dead one comes back `respawnSeconds` after it died (only while active;
  a delay that ends while nobody is near waits for the next player). Two minutes after the last player went further
  than the radius + 25 %, its creatures are taken away (the dead keep their timers). A spawner at a place follows the
  place. Editing what its creatures are (what, where, count, level, health, damage, spread) replaces them; switching it
  off, resetting or removing it takes them away. A refused spawn shows in `status.error` and is tried again after 30 s
  at the earliest.
- **Raids.** A raid sends a group at one of Kiln.Admin's zones (by name; its radius is "inside") or a place (64 m).
  `raid_launch` starts one now; a schedule (`everyMinutes`) starts it every so often, and with `onlyWhenOccupied` a due
  raid waits until a player is inside. `warnSeconds` broadcasts a warning to everyone first. Its creatures spawn within
  8 m of the target's centre and are sent at the nearest player inside or within 48 m of it (the game's threat event,
  again every 10 s). It ends when they are all dead, after 15 minutes (the rest is taken away), on `raid_stop`, or
  when its raid is removed. One run per saved raid at a time; no Kiln-side limit on concurrent runs.
  A run: `{run, raid, name, group, target, pos, phase: warning|spawning|fighting|over, startsAt, endsAt, alive, pending,
  total, killed, failed, error, endReason, endedAt}` (times in Unix milliseconds).
- **Budget.** Spawners and raids spawn at most 16 a second, without refusing the rest or limiting how many stay alive. Their creatures
  are Transient (never written to the save) and go when Kiln.Admin unloads (a reload leaves none behind).
- **Level, health, damage** (spawners, group lines, `creature_spawn`, and `spawn`, the Spawn page's op, since the release after 0.2.0-dev.32.27). Level and damage (and a line's loot) go into a
  private creature variant Kiln.Admin registers for each distinct setting (no Kiln-side session quota). Health, which the
  game derives and does not let anyone write, is a factor on the damage of every hit the creature takes: health ×2 takes
  half of each hit (the fraction carries to the next hit), ×0.5 twice as much. It applies in Kiln.Combat's
  `EntityHurtEvent`, after the game's armour, susceptibilities, block and crit, so weapons, spells, weak spots, AI
  attacks and Kiln.Combat hits all count; `kill` stays a kill. Kiln.Admin's handler names only these creatures, so
  kiln.combat holds only their hits (and their own attacks) for one step (about 41 ms); the creature's health bar
  shows the game's maximum. A server without Kiln.Combat's hits refuses a health factor (level and damage still
  work). Health and damage 1 mean the game's. The factors end when Kiln.Admin unloads (creatures `creature_spawn`
  keeps then take full damage).
  `spawn` without the three is still the plain template spawn (`Spawn.Group`, tagged `admin`); given any of them (1 for
  health or damage is the game's own, as in a group line) it makes each creature as `creature_spawn` does, on the same
  circle of the spread, and `despawn_spawned` takes them away too. It needs Kiln.Creatures and refuses the fields without
  it (`level, health and damage need Kiln.Creatures`) instead of ignoring them; a value that means nothing is refused
  before the first creature. A Kiln.Admin from before these fields ignores them and answers without `level`, `health`
  and `damage`, which is how the Spawn page says that a server's Kiln is too old for what it asked.
  Since 0.2.0-dev.32.17 Kiln.Admin puts no ends of its own on these (before: level 1-100, health 0.25-10, damage
  0.1-10, at most 1024 creatures with a health factor): a level is any whole number from 1 (the game keeps a creature
  at most at its template's Level_Max), health any factor above 0, damage any factor above 0 up to ×1000, for any number
  of creatures. The ×1000 is not Kiln.Admin's: kiln.creatures (the native creature service) still refuses a damage
  multiplier above 1000, so a larger damage factor does not take effect; 0.2.0-dev.32.18 removes that cap.
  `creature_stats` gives the game's own numbers for a template, level and player count.
- **Topics.** `spawners`: `{at, alive, spawners: [{id, alive, active, nextRespawnAt, error}]}`; `raids`: `{at, alive,
  active: [run]}`. Pushed at most once a second, and only when something but `at` changed.
- **Lab switch.** `kiln/data/kiln-admin/config.json` `"creatures": {"labPlayerCharacters": true}` (off by default):
  spawned player characters (lab servers have no players) count as players. For labs only: only the file sets it (no
  op writes `config.json`), it is read when Kiln.Admin loads, and when on it is logged as a warning.
- **Unreadable files.** A file Kiln.Admin cannot read (broken JSON, another `format`) is moved aside to
  `<file>.unreadable-<UTC time>` with a warning, and Kiln.Admin starts without it; the next change writes a new file.
  Places over the 128-place limit are skipped at load with a warning; spawners, groups and raids have no count quota.

### Teams, PvP, bases and protected objects (0.2.0-dev.31.33)

Kilnwarden only: the Kiln Launcher does not show these; its `@kiln/admin-ui` pages are
`AdminTeamsPage` and `AdminBasesPage` (and the Zones page's new fields, shown only where the host calls
`setProtectFeaturesShown(true)`), and `launcher/src/admin/api/protect-admin.ts` has the typed calls. Kiln provides the
mechanism (Kiln.PlayerHostility, Kiln.Gameplay's zones, kinds and object protections, Kiln.Bases); who owns what and
who may hit whom is Kiln.Admin's policy, kept in its own files (the game keeps no owner for a base,
docs/re/admin-protect.md 4).

| Op | Request → answer |
|---|---|
| `teams_list` | `{}` → `[{id, name, color, friendlyFire, members[], leaders[], names{steamId: name}, online[], createdBy}]` |
| `teams_set` | `{id?, name, color?, friendlyFire?, members?[], leaders?[]}` (no id: a new team; with one, that team replaced) → the list |
| `teams_remove` | `{id}` → the list |
| `teams_member` | `{team (id or name), steamId, action: add \| remove \| lead \| unlead}` → the list. The field is `action`, not `op`: `op` is the request's own op name in KAP and the file bridge |
| `pvp_get` | `{}` → `{mode: off\|everywhere\|arenas, playersMayCreateTeams, available, reason, hostilePairs, players: [{entity, steamId, name, team, group, where: open\|safe\|arena}], status?}` |
| `pvp_set` | `{mode?, playersMayCreateTeams?}` → as `pvp_get`; a mode other than off is refused where Kiln.PlayerHostility is not available |
| `zones_add` (extended) | adds `kinds?: [container, door, station, altar, bed, switch, portal, npc, creature, other]` (what the zone's interact, loot and transfer denies cover; none = all), the deny actions `transfer` and `altar` (and `station` since 0.2.0-dev.32.17: a production station's buttons), `pvp?: "safe" \| "arena" \| null`, `base?` (a Flame Altar's id: the zone is that base's box and follows it; x, y, z and radius are then not needed). On a zone that is there already, a `kinds`, `pvp` or `base` the request leaves out keeps what the zone had (`null` clears it), so a client that sends only the older fields (the Kiln Launcher's Zones page, the map's radius edit) never turns a safe zone into a plain one or a base's zone into a sphere (since 0.2.0-dev.32.1 every key is kept that way, above). `zones_list` shows `kinds`, `pvp`, `base`, `baseFound`, `shape` (sphere or box), `min`, `max` |
| `zones_add` (zone effects, 0.2.0-dev.32.1) | adds `heal?: number \| null` (1 to 25: percent of the maximum health every 2 s; the Kilnwarden preset uses 4) and `calm?: bool` (enemies leave the players inside alone). Both keep their value when left out; `null` clears heal, `null` or `false` turns calm off. A zone must do something: deny an action, or be a safe or arena zone, or heal, or be calm (a zone that only heals or calms has no Kiln.Gameplay zone, `id` 0). `zones_list` shows `heal` (null when none), `calm`, `calmActive` (true when the zone is calm and calm works here now; false on a zone that is not calm) and `calmReason` (why not, when a calm zone's `calmActive` is false; null otherwise) |
| `zones_add` (zone shapes, 0.2.0-dev.32.3) | adds `shape?: "sphere" \| "box" \| null` and `size?: {x, y, z}` (a box: the full length of each side in metres, each 1 to 4000; axis-aligned, around `x, y, z`). A new zone is a sphere unless `shape` says `"box"`; on a zone that is there already, `shape` left out or `null` keeps the zone's shape, so a client that knows only radius never turns a box into a sphere. A box needs `size` when it is new or was a sphere (a base zone sent `base: null` and `shape: "box"` keeps its base's box if every side is 1 to 4000 m, otherwise send an explicit valid `size`; a box changed without `size` keeps its own); `size` alone on a box resizes it. `radius` is a sphere's: on a new box it is refused, and on a box it passes only as the radius zones_list shows for it (what an older client sends back when it saves the box without touching the radius); any other radius is refused (`zone '…' is a box (40 x 20 x 10 m): its size is set per side …, not with radius`), and nothing changes. `size` on a sphere and `shape: "sphere"` or `size` on a base zone are refused. `zones_list` shows `size` for every box (a base zone's: its box's) and `null` for a sphere; a box of its own has `shape: "box"`, `base: null`, `pos` its centre, `min`/`max` its corners and `radius` half the diagonal of its floor, at least 1 m (the reach a raid aimed at it uses, and the circle an older client draws) |
| `bases_list` | `{}` → `[{id, present, key, altars: [{entity, id, pos?, level?, name?}], min, max, name, team, players[], founder, protect: {on, build, kinds[], transfer, altar, allowAdmins}, zone: {id, active}, storage, stations}]` (`key`: the altar id the record is kept by; records whose base is not there now are listed with `present: false`). Since 0.2.0-dev.32.1 an altar line also has altars_list's `pos`, `level` (null when not known) and `name` (when a player named it), matched by entity; without kiln.build (no altars_list) the lines are entity and id only |
| `bases_set` | `{altar, team? (null clears), players?[], founder? ("" clears), protect?: {on?, build?, kinds?[], transfer?, altar?, allowAdmins?}}` → as `bases_list`; a missing key keeps what the base had |
| `bases_place_altar` (async, 0.2.0-dev.32.17) | `{x, z, y?, yaw? (degrees, 0), owner?: {players: [SteamID64...], founder?} \| {team, founder?}, pastLimit? (false), dryRun? (false), item?, from?, timeoutMs? (10000)}` → `{ok, refusal, reason, dryRun, entity, altar, base, pos{x,y,z}, yaw, half{x,y,z}, count, limit, hard, world, pastLimit, item, displayName, zones[], touches[{base, altars[], owned}], owner, unchecked[]}`. Places a Flame Altar where the game's own placement checks allow it and founds its base with its owner in the server step the base first shows (below, "Placing an altar"). `ok: false` with a `refusal` code and a plain `reason` places nothing; `dryRun` answers the same without placing. `timeoutMs` is each wait's (the ground, the tiles, the new base); over KAP/1 the answer waits for all three (section 4, since 0.2.0-dev.32.18) |
| `bases_remove_altar` (0.2.0-dev.32.17) | `{altar}` (the altar's id, a GUID, or its entity) → `{removed, altar, entity, record, movedTo}`: removes the altar and its owner record and founder together (below). Needs the bases read (`stations.read`) and, for an altar still standing, kiln.build; not the placement checks (`build.placement`) or the item data (since 0.2.0-dev.32.18). Codes (since 0.2.0-dev.32.18): `refused` for every error before anything is removed (a request without an altar, the bases not readable, kiln.build off for a standing altar, no such altar, a mod refused the removal); `op_failed` for any other failure (the game or a Kiln service threw, most of all while removing, or the record could not be written), when the altar may be gone |
| `objects_list` | `{}` → `[{id, template, templateName, pos, entity, protection, deny[], team, players[], slots, label, allowAdmins, missingSince}]` |
| `objects_protect` | `{id?, entity \| template + x, y, z, deny?: [interact, loot, transfer, break, altar, craft, station], team? \| players?[], slots?[], label?, allowAdmins?}` → the list (`station` since 0.2.0-dev.32.17: a production station's buttons) |
| `objects_remove` | `{id}` → the list |
| `chest_label` (async) | `{entity, label}` → `{entity, label}`: the game's own rename (`Items.SetContainerName`: replicated, saved, shown in the game's Rename screen); `""` clears |

- **Files.** `kiln/data/kiln-admin/teams.json`, `bases.json`, `objects.json`: `{"format": 1, "<kind>": [...]}`;
  `pvp.json`: `{"format": 1, "pvp": {mode, playersMayCreateTeams}}`; `zones.json` keeps its older array form (new fields
  are added only when set, so an older Kiln.Admin still reads it; a box keeps `Size: [x, y, z]` with its centre in
  `X/Y/Z` and its corners in `Min/Max`, and no other zone has `Size`, so a file without boxes is written as before, byte
  for byte). An older `zones.json` loads whole: the deny spellings
  Kiln.Admin took before (any case, `All`, a number, `"Build, Loot"`) are read as the names they meant (`All` and numbers:
  the seven actions of then, never `transfer` or `altar`), and `zones_add` takes only the names. A zone that cannot be
  read is skipped after the file as it was is copied aside (`zones.json.unreadable-<UTC time>`; a file that is not JSON is
  moved aside), so the next change loses nothing. Written atomically at every change; each change logs
  one `kiln-admin:` line; an unreadable file is moved aside as for the creature files. Names are 1 to 48 characters; at
  most 64 members per team. Trusted admin team counts, protected-object counts and remembered founders have no Kiln-side quota; the player-facing `/team create` guard still allows at most 32 teams. Bases with an owner or protection have no Kiln cap (since
  0.2.0-dev.32.17; before: 256).
- **Teams.** A player (SteamID64) is in one team at most: `teams_set` refuses a member of another team, `teams_member
  add` moves them. When a team's last leader leaves, its longest member leads; a team that had no leader (run from the
  page) gets none. A team a player made with `/team create` goes when its last member leaves; a team made on the page stays. A removed team's bases and locks lose their
  owner (admins only).
- **PvP.** Off by default: nothing reaches Kiln.PlayerHostility. Every 10 steps (and at once after a change) Kiln.Admin
  gives each player in game a hostility group: their team's (1 to 64), or one of their own (1000 + entity) without a
  team, or none inside a safe zone, without a position, or (mode `arenas`) outside every arena zone. Every pair of groups
  in use is hostile; a team with friendly fire is hostile to itself. Only differences are sent, and mode off withdraws
  everything. What it covers is Kiln.PlayerHostility's v1: weapon, projectile and direct spell hits (not area spells or
  summons).
- **`/team` chat commands** (Kiln level Everyone, nodes `kiln-admin.command.team.*`; answers are private lines):
  `/team`, `/team create <name>` (when `playersMayCreateTeams`), `/team invite <player>`, `/team join <team>`, `/team
  decline <team>`, `/team leave`, `/team remove <player>`, `/team lead <player>`, `/team list`. Invites, remove and lead
  are for leaders; an invite lasts 5 minutes and is told to the invited player. Player names are not unique: a name two
  online players share (any case) is refused for an invite, and a name two members share for remove and lead, with "ask
  for their SteamID64" (nobody's SteamID64 is shown to another player). `/team` only: lines starting with
  `!team` are not taken (`TeamRules.AcceptBangTeam` is the one switch).
- **Protected bases.** Off until an admin turns protection on for a base. A base's record is kept by
  one of its Flame Altars' own ids (`BaseAltar.Id`, saved with the altar; a base's id changes when an overlapping altar
  comes or goes). Protection is a Kiln.Gameplay box zone on the base's box, refusing strangers (not the team's members
  now, not the listed players, not admins unless `allowAdmins` is off): building, dismantling and digging when `build`;
  opening and looting the private `kinds` (default doors, stations, Flame Altars, chests, beds); moving items into or out
  of private chests when `transfer`; the Flame Altar's actions when `altar`; crafting when stations or chests are private
  (a craft takes from the base's storage without any move); since 0.2.0-dev.32.17 a production station's buttons
  (select or resume, use-all, stop, fill from chests, water: `GameplayActions.Station`) when stations are private. The zone follows the base (`BasesChangedEvent`, and a check
  every 125 steps, since the first rebuild after a start posts nothing), changes with the team, and goes with the base
  or when protection is turned off; the record stays. A locked chest in a base whose stations are open still feeds
  their crafts.
- **Founders.** When a new Flame Altar appears, the prop placement (`BuildEvent`) nearest it, within 4 m and the last
  minute, names its founder: the altar's own placement (earliest on a tie), not a prop someone sets beside it before the
  bases are read again. A founder is shown and kept, and grants nothing: owners and protection are what `bases_set` says. Altars there before the server started have none unless an admin sets
  one (`bases_set founder`).
- **Placing an altar** (`bases_place_altar`, since 0.2.0-dev.32.17, Kilnwarden's KILN-ASK item 2). The item is the one
  `item` names, else the first item whose game data says `equipment.requiresAltarSlot` (the Flame Altar; Kiln names no
  item). Without `y`, the ground is the map's own search at (x, z) (`MapActionRequest.FindGroundAsync`, from `from` or its
  own start). The checks, each a `refusal` code, in this order:
  - `no_ground`: no `y` and the search found no ground within `timeoutMs` (none in the column, or its tiles did not load).
  - `outside`, `no_build`: the game's own zone checks, the ones its build cursor runs (`Build.CheckPlacement`,
    [build.md](../services/build.md#placement-checks-since-020-dev3217)): a corner of the item's placement box outside the
    playable area; the no-build zones its `checkInhibitBuild` names (the world's, and the ones the game keeps around
    NPCs). `zones` lists what the checks found (`no_build`, `no_build_strict`, `outside`), refused or not.
  - `water`: water in the placement box, for an item that does not allow it (the Flame Altar allows it).
  - `limit`: the game's own count (`count`) at its limit at the world's Flame level (`limit`). `pastLimit: true` is the
    admin's choice to place past it; Kiln adds no cap. A limit that cannot be read is an error without `pastLimit`.
  - `game_limit`: the altars in the world that are not abandoned (`world`) at the game's base structures (`hard`, 16 on
    every build so far): its base grouping keeps that many areas (docs/re/build.md sections 12 and 14). `pastLimit` does
    not pass it; a running limit above `hard` (a mod raised it) does, as the game then lets players past it too.
  - `unloaded`: the voxel tiles under the altar did not load within `timeoutMs`.

  Not refused: `overlap`. The game merges overlapping altar zones into one base (docs/re/build.md section 12), so a spot
  whose level-1 zone (`half`, from the table the game runs with) reaches another base is placed; `touches` lists those
  bases (`owned`: Kiln.Admin has a record for it). Not checked (`unchecked`): `slope` (the build cursor's on a client),
  `shroud`, and `player` (what a player's cursor checks for the player: reach, permission, materials, enemies near, what
  occupies the spot). A placed altar is a Kiln prop (`AllowAltars`, `InBases`); the owner is checked before it is placed
  (as `bases_set` checks it). Each step after, the bases are read; the read that first lists the altar writes its record
  (owner, protection off) and founder at once, gives the owners to Kiln's base members in that step, and the answer has
  `altar` (its id), `base`, `owner` and the counts then. A base that does not show within `timeoutMs` is answered with
  `altar: null`, `base: null` and `owner: null`, with its placed `entity` still listed. The requested owner and founder
  stay pending while Kiln.Admin remains loaded and the altar stands: the bases check that first lists the altar applies
  them, even after the answer. Removing the altar ends that expectation, including when a player or another mod removes
  it. Without `gameplay.entity_events`, removal is noticed at the next readable prop check; an entity id reused before
  that check cannot be distinguished from the original altar. If writing `bases.json` fails, the live owner and founder
  remain unchanged and the requested owner stays pending for
  the next check; a placement still waiting answers the write failure instead of success without its owner. Read
  `bases_list` once the base appears; do not place the altar again. A placed altar's founder is the request's `founder`
  only, never a placement guess. `timeoutMs` may be any wait above 0 that a TimeSpan holds, also one
  that ends past the year 9999 (before 0.2.0-dev.32.18 such a wait was an `ArgumentOutOfRangeException` error after the altar was
  placed). An error after placement returns its entity (since 0.2.0-dev.32.18) is recovered as follows: before
  its base is founded the altar is removed again (the error says "removed again, so nothing is left"); when it cannot be
  removed (a mod refused), its base still gets the request's owner when it shows, and the error says so; after its base
  is founded, the error names the altar and its base, whose owner record is written. In those last two cases the altar
  stands: read `altars_list` before placing again. Known gaps, not guarantees: if placement throws after native creation
  but before returning its entity, recovery cannot identify that altar; unloading Kiln.Admin during the base wait drops
  the pending request and owner. Those paths still need separate recovery design.
- **Removing an altar** (`bases_remove_altar`, since 0.2.0-dev.32.17). Removes the altar (`Build.RemoveProp`) and its
  record and founder together. When its base keeps other altars and the record was the base's, the record moves to the
  next of them (`movedTo`; the base keeps its owner). An altar already gone has its record removed (`removed: false`,
  `record: true`). A removal a mod refuses changes nothing (an error). It needs only what it uses (since
  0.2.0-dev.32.18; 0.2.0-dev.32.17 refused it whenever placing could not run, such as with `build.placement` off): a read
  of the bases now, to know which base holds the altar and whose record is the base's (`stations.read`; without it the
  error says the bases cannot be read and nothing is removed), and kiln.build for an altar still standing (without it the
  error says kiln.build is unavailable and the altar keeps its record; an altar already gone still has its record
  removed). The game's placement checks and the item data are placing's only. Each of these errors, and a removal a mod
  refuses, changes nothing and answers KAP code `refused`; `op_failed` means something else failed (the game or a Kiln
  service threw, most of all while removing, or the record could not be written), and the altar may be gone (read
  `altars_list` or `bases_list`).
- **Bases founded apart** (KILN-ASK item 6). The game has no base of several altars placed apart: a base is the union of
  overlapping altar zones (docs/re/build.md section 12), so two altars make one base only when their zones overlap, and
  `bases_list` shows such a base with every altar (`altars`). Its record is kept by one of them (`key`); it moves to
  another when that altar is removed with `bases_remove_altar`.
- **Base members for other mods** (since 0.2.0-dev.32.16). Kiln.Admin gives each base's owners to Kiln's base members
  (`BaseMembers`, [stations.md](../services/stations.md#base-members-and-who-may-build-since-020-dev3216)), so other mods
  see them (`Bases.MayBuild`): by the record's altar, no owner, the team's members or the listed players as members (the
  players the protection zone lets in), not kept by Kiln (`bases.json` stays the record, unchanged). Given again after each
  start and whenever they change; a base with no owners has its membership taken away. Other mods' records win: Kiln.Admin
  writes only where there is no membership or the one there is its own, and never replaces or takes away one another mod
  wrote (logged once per altar: `the mod <id> wrote that base's members`). A founder grants nothing there either. While `bases.members` is off Kiln.Admin waits; a refusal is
  logged once (`its owners were not given to Kiln's base members`) and tried again at the next check.
- **Zone effects** (Ops.ZoneEffects.cs, 0.2.0-dev.32.1, AlphaNovaLight). Inside a zone is the PvP zones'
  test (the sphere, or a base zone's box). **Heal**: Kiln.Admin's own loop, as the heal aura: every 49 steps (2 s) each
  player inside a heal zone who is alive (not dead or dying) and below their maximum regains the zone's percent of their
  maximum (rounded up, at least 1) through `Combat.Heal`, up to the maximum (so a mod's `EntityHealEvent` handler may
  change or cancel it). Where heal zones overlap the highest rate
  counts, not the sum. It never revives. **Calm**: in the PvP pass (every 10 steps, and at once after a zone change, PvP
  on or off) each player inside a calm zone is sheltered with `Combat.Shelter` (capability `combat.shelter`): no hit from
  a creature that is not on the players' side lands on them (melee, projectiles, area), enemies neither pick them as
  a target nor keep them, and such a creature's buffs and debuffs (poison, burning, acid, frost, its Shroud) are not
  applied to them; traps and hazards still hurt, and docs/kiln/services/combat.md "Shelter" says what else is left (a
  debuff from before, the fog zones' drain of the Shroud timer). Players stepping out, leaving the game, a zone's calm turned off or removed, and a Kiln.Admin
  reload or unload let go of them (Kiln also ends a mod's shelters when it unloads). A player Kiln stopped sheltering on
  its own while they stayed inside (their entity gone for a moment, the server world closing) is sheltered again at the
  next pass (`Combat.IsSheltered`). Bosses are covered; spawners are not
  (deny `spawn` covers them); pets, mounts and Living Legends villagers, player hits on creatures, PvP, falls, drowning
  and the Shroud are unchanged. Without `combat.shelter` (a Kiln without `Combat.Shelter`, or a game build where it is
  off) calm does nothing: `calmActive: false` and `calmReason` says why. Where the row is on but its text says
  `aggro: false (why)` or `buffs: false (why)`, calm works in part (hits still drop) and `calmActive` stays true; the
  row's text (`kiln/state/capabilities.json`, and the `shelter:` lines in kiln.log) says which part is off. `zones.json` keeps `Heal` and `Calm`; an older file loads (no heal, not
  calm), and an older Kiln.Admin reads a newer file, skipping the two fields. It also drops them when it next writes
  zones.json (any zone change, or a base zone following its base): back on this Kiln.Admin those zones keep their
  denies, PvP and base, but no longer heal or calm until they are set again.
- **Base zones.** A `zones_add` zone with `base` covers that base's box and moves with it; its `pos` and `radius` (and so
  a raid aimed at it) are the box's centre and half the diagonal of its floor, kept current. A base that is not there
  keeps the box it had (`baseFound: false`).
- **Box zones** (0.2.0-dev.32.3). A box of its own is `x, y, z` (its centre) and `size` (the full length of each side),
  axis-aligned like a base's box: Kiln.Gameplay gets it as its Min..Max box (centre ± size / 2), which the game's own
  building, terraforming and spawning code asks natively. The safe, arena, heal and calm tests use those same closed
  `Min/Max` bounds (the faces count as inside), for boxes of their own and base zones alike. When loading a box with
  `Size`, `X/Y/Z` and `Size` are authoritative: `Min/Max` and `Radius` are recomputed from them, even if the saved corners
  or radius disagree; the next save writes the derived values. A box's `Size` that is not three sides of 1 to 4000 m
  makes zones.json's usual "skipped, file kept aside". An older Kiln.Admin skips `Size` and keeps
  the zone on its `Min/Max` box; when it writes zones.json again for another change the zone keeps `Min/Max` without
  `Size`, which this Kiln.Admin reads as the same box (an edit of that zone on the older Kiln.Admin makes it a sphere). An older client (the Kiln Launcher, a Kilnwarden before 0.2.4) shows a box as the
  circle `pos` + `radius` and keeps it a box when it saves it; it cannot change the size. Older forms still limit
  radius to 2000 m and cannot save a box whose listed radius is larger; use a box-aware client for those boxes.
  The box-aware admin pages (`launcher/src/admin`, shown in Kilnwarden 0.2.4 and later; admin-pages.md, "Zone shapes")
  never send a radius for a box: a box sends `shape: "box"` and `size`, a box saved by the Kiln Launcher's page sends
  neither radius nor shape (Kiln.Admin keeps both), and a zone leaving its base for a box always sends its size. The
  browser mock (`launcher/src/admin/mock/world.ts`) and `tools/launcher/mock-admin.py` keep these rules.
- **Protected objects and rebinding.** A lock is a Kiln.Gameplay object protection on one entity, refused natively
  before any zone. It is kept by template and position: after a restart (a prop comes back with a new entity id) the
  entity of that template within 0.5 m of where it stood is protected again, at load and every 125 steps while unbound
  (the world may load after Kiln.Admin). When its entity leaves the level (destroyed, picked up, the world ending) the
  protection is dropped at once, as the entity id may soon be another's (`missingSince`), and it comes back if that
  template stands at that spot again. The save does not tell two props of one template apart, so whatever prop of that
  template stands there then is locked: by design after a restart. For that reason a pick-up (`BuildEvent` PickUpProp,
  done, by whoever the lock lets) ends the lock: the record goes, logged, so a chest someone else puts on the spot later
  is not locked for the old owners. A prop destroyed another way leaves the lock waiting at its spot until an admin
  removes it. `objects_protect` by template and position takes the nearest such entity within
  2 m. A team's lock allows its members as they are now.
- **Kilnwarden's policy** (lane B6, KapPolicy): views (`teams_list`, `pvp_get`, `bases_list`, `objects_list`) Moderator,
  writes Admin; `pvp_set`, `bases_set`, `objects_protect` and `objects_remove` sensitive (`objects_remove` lowers a
  protection). `PROTECT_SENSITIVE_OPS` in `protect-admin.ts` lists them.
- **Kinds** are Kiln.Gameplay's (`Gameplay.KindOf`, docs/kiln/services/gameplay.md): a zone's `kinds` limit only its
  interact, loot and transfer denies.

- **Lab switch.** `kiln/data/kiln-admin/config.json` `"teams": {"labAccounts": true}` (off by default): a player with no
  SteamID64 (a lab bot) is keyed by their account id for teams, PvP and `/team`. Only the file sets it, read at load,
  logged as a warning. Zones and locks still allow by SteamID64, so such a player is never an allowed owner there.
- **Lab results** (mods/tests/teams-test, lab 26430253, two lab bots, run 3: 32 of 33 in the first session). `/team`,
  `create` (refused, then allowed by the switch), `invite`, `join`, `list`, `lead`, `leave` answered as above; leaders'
  rights refused for non-leaders. PvP everywhere: one team was one group with no pair, its sword hits on the teammate 0;
  with friendly fire 8 hits; after `/team leave` a group of its own and 6 hits; in a safe zone group 0 and 0 hits; arena
  mode: inside the arena 6 hits, outside it group 0; off withdrew every group and pair. A spawned
  `Home_Base_FlameAltar` made a base: `bases_set` put a box zone on it; `zones_add` with `base` made a box zone. A lock
  (admins refused) refused a bot's move out of a chest; with admins allowed the move went through. Not shown: the
  invite's private line (the lab's told inbox keeps one line per step; Kiln.Admin now logs "told"); a lock found again
  after a restart (a mod's spawned props are not in the game's save, so the lock stayed unbound, as it should); a zone
  following a base that grows (one altar only); a founder (no building input).

## 9. Remote servers: the SSH tunnel recipe
The launcher never stores SSH keys or passwords: it uses the user's ssh config and agent, non-interactively.
```sh
ssh -o BatchMode=yes myhost cat /srv/enshrouded/ember/kiln/state/boot.json                  # profile.dataDir (below)
ssh -o BatchMode=yes myhost cat /srv/enshrouded/ember/kiln/data/kiln-admin/endpoint.json    # port, pid
ssh -o BatchMode=yes myhost cat /srv/enshrouded/ember/kiln/data/kiln-admin/admin-token      # the key
ssh -o BatchMode=yes -W 127.0.0.1:<port> myhost     # one per connection: stdin/stdout are the KAP/1 stream
```
(0.2.0-dev.31.12) `kiln_manage::admin::tunnel::SshTunnel` binds 127.0.0.1:<local> itself and holds it for the tunnel's
life; each connection accepted there runs its own `ssh -W` child (`ServerAliveInterval=15`) and the bytes are copied
between the two. No port is looked up, released and handed to ssh any more (another program could take it in between),
and ssh opens no listener. Closing or dropping the tunnel stops accepting and kills every child; a connection that ssh
could not forward reports what ssh said (`ssh tunnel to <host>: ...`). The held port serves only the launcher's own
user's programs on Linux (`kiln_manage::admin::peer`, the socket table; a connection whose owner is not found is
refused) and at most 8 connections at once (`tunnel::MAX_CHILDREN`; one more is closed: every connection costs an ssh
sign-in). Since ssh connects and signs in before the first byte, the KAP hello through a tunnel may take
`tunnel::SSH_SETUP` (20 s) longer than the handshake. Kiln.Admin's folder follows the data folder the server booted
with: when `kiln/state/boot.json` names a `profile.dataDir` (a profile with `dataDir: profile`) that the launcher can
map (locally: `Z:` mapped to `/`, other drives through the server's Wine prefix, relative paths under `<server>/kiln/`;
remotely: `Z:` and absolute paths), the server's data root is that folder and Kiln.Admin's files are read from
`<dataDir>/kiln-admin/` only; otherwise from `kiln/data/kiln-admin/` (`kiln_manage::admin::datadir`). The root is read
once per connection, and endpoint.json and admin-token always come from the same folder. `AdminHub` reconnects a dropped session
by running the whole recipe again (endpoint, token, a new tunnel), so a restarted server with a new port is found. The
token is held in memory only. `$KILN_SSH` overrides the ssh binary. Remote machines are Linux (POSIX shell, `cat`).
A remote server without KAP (an old Kiln.Admin) is not reachable from the launcher (no remote file bridge).

## 10. Fallback: the file bridge
`mods/Kiln.Admin/Bridge.cs`: the folder `<server>/shroudforge/exports/emberwatch` (or
`kiln/data/kiln-admin/config.json` `"bridge"`), `requests/<id>.json` (`{"op": ..., ...args}`, id `[A-Za-z0-9-]{1,64}`)
handled once on the tick thread and deleted, `results/<id>.json` = `{ok, op, ms, data | error}` (and `code: "refused"`
with an error that changed nothing, since 0.2.0-dev.32.18), `state.json` every 25 world steps, all written through a
temp file + rename. No push: the client polls `state.json`. External
tools keep using it while the launcher uses TCP.

Since 0.2.0-dev.30.9 the folder is read and written by the bridge's own thread, never by the tick thread: a request
file is read and deleted there, runs on the tick thread at the next poll, and its result file is written there again.
When the disk is slow (a world save forcing its files to disk), `state.json` gets the newest state once the disk
answers and the states in between are skipped; `kiln.log` says `file bridge: writing state.json took N ms (the disk is
busy)` at most once a minute. The ops that only read files (`log_tail`, `native_status`, `crash_reports`) run on the
thread pool for the same reason. (Before, one Pre handler of Kiln.Admin once took 810 ms while Kiln.Saves waited 3.66 s
for the disk.)

One responder per folder. The Emberwatch Lua mod (a ShroudForge mod, `mods/emberwatch-admin`) answers the same folder
in the same way, and Kiln's ShroudForge support runs it next to Kiln.Admin when both are installed: each request is
then answered by whichever reads it first, and `state.json` alternates between the two forms (the Lua mod's has no
`kiln`, and its empty lists are `{}`). Kiln.Admin logs a warning at load when it finds such a state.json. Remove one of
the two, or give Kiln.Admin its own folder with `"bridge"`. The launcher's `auto` transport leaves the bridge for TCP
as soon as Kiln.Admin's listener answers, so it is not affected.

## 11. Restart, one-time login, commands as forms (0.2.0-dev.30.9)
Additions for Kilnwarden (then still Kiln Web Admin), all within kap/1 (new ops, a new topic, new optional fields).

### Restart
`server_restart` counts down in chat, saves the world and stops the server the way a Ctrl-C does. Whether the server
comes back depends on what runs it:
- **kilnctl's systemd unit** (`kiln@.service`): `kilnctl run` gives the server `KILN_RUN_ID` (an id for this run) and,
  when it is the unit's main process, `KILN_RESTART=kilnctl`. Kiln.Admin then reports `restart.supported:
  "supported"`, `via: "kilnctl"`, `code: 75`. After the server has exited, `kilnctl run` reads
  `kiln/data/kiln-admin/restart.json`, deletes it, and exits **75** (EX_TEMPFAIL) when the marker is this run's (same
  `runId`, written after the run started) and the server exited 0. The unit counts 75 as a clean exit
  (`SuccessExitStatus=75`: no failed state) and starts the server again after `RestartSec` (15 s) anyway
  (`RestartForceExitStatus=75`). Restarts count toward the unit's start limit (5 in 10 minutes).
- **The Kiln Launcher and `kilnctl supervise`** (0.2.0-dev.31.31): they give the servers they start `KILN_RUN_ID` and
  `KILN_RESTART=launcher` (or `supervise`) and, while they run, a heartbeat in `kiln/data/kiln-admin/supervisor-state.json`
  (`{via, runId, heartbeat, ...}`, rewritten at least every 20 s). Kiln.Admin reports `supported`, `via: "launcher"` (or
  `"supervise"`), `code: null` only while that file names this run and its heartbeat is younger than 60 s: a closed
  launcher brings nothing back, and then it says `unknown`. It asks at every handshake (`ready.restart`), for
  `admin_info` and when a restart is scheduled (the countdown keeps what it told the players). The supervisor starts
  the server again after its run's marker, with the backoff and limit of `supervisor.json` ([servers.md](servers.md)
  "Supervision").
- **A host that restarts any exit** (0.2.0-dev.31.31; a container with `restart: unless-stopped`): the operator sets
  `KILN_RESTART=host` in the server's environment; Kiln.Admin then reports `supported`, `via: "host"`.
- **Everything else** (`kilnctl start` without systemd, hosting panels, a plain Windows server without kilnctl
  supervise): `supported: "unknown"`. The op then stops the server and nothing known brings it back; a panel
  should offer "Stop" with a hint instead of "Restart". The game process itself exits 0, as after any Ctrl-C.
- **`update`** (0.2.0-dev.31.31): `server_restart {update: true}` puts `"update": true` into the marker; the supervisor
  (the launcher, `kilnctl run` under its unit, `kilnctl supervise`) then updates the game with SteamCMD (`app_update`,
  no validate) before it starts the server again. `supervisor.json`'s `updateOnRestart` does the same for every restart.

The sequence, on the tick thread unless noted:
1. Notices in chat: at the request (`The server restarts in 5 minutes.` plus `message`), then at 10, 5 and 2 minutes, 1
   minute, 30 and 10 seconds and every second from 5 (only the marks below the delay). "stops" instead of "restarts"
   when it is not supported. `server_restart_cancel` ends it until the countdown is over.
2. At zero: `The server restarts now: saving the world.`, then Kiln.Saves' world save (`save_now`'s). A failed save
   stops nothing: `request.state` becomes `failed` with the reason, and the server keeps running.
3. The marker `kiln/data/kiln-admin/restart.json` (written off the tick thread, the only file the restart writes):
   `{format: 1, runId: <KILN_RUN_ID> | null, pid, at, by, message, update?: true}`. Kiln.Admin deletes a leftover one
   when it loads.
4. The stop: `kernelbase!CtrlRoutine(CTRL_C_EVENT)` on a thread of its own (what Wine runs on SIGINT and Windows on a
   console's Ctrl-C), so Kiln.Host's handler unloads the mods and the game logs `Trigger gameflow shutdown, exit:
   Ctrl_C`, saves and exits 0. KAP clients get `bye{reason: "restart"}`. When the stop has not begun 10 s later:
   `GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0)`; 10 s after that the restart fails (`request.state: "failed"`, the
   marker is deleted, chat is told). The process is never killed.

`request` (in `server_restart`'s answer and `admin_info.restart.request`): `{state: "counting" | "saving" |
"stopping" | "failed" | "canceled", by, requested, secondsLeft, message, error, via, restart}`; `via` is how the stop
was raised.

### One-time login
For "Open web panel" in the launcher: the launcher holds the admin token, so it is the owner. It asks for a secret for
a named consumer, and that consumer (the web panel mod, also connected with the admin token) exchanges it once for
"owner". (0.2.0-dev.31.14) The consumer is the id of the web panel mod whose `launcher-endpoint.json` the launcher read:
`kilnwarden` for Kilnwarden, `kiln-webadmin` for a Kiln Web Admin 0.1.0 test build (its old name). Launchers
0.2.0-dev.31.2 to 31.13 always mint for `kiln-webadmin`; Kilnwarden redeems those too (a refused redeem for `kilnwarden`
is tried once for `kiln-webadmin`). Kiln.Admin takes any consumer name, so nothing changed on its side.
- `login_mint {consumer, label?}` -> `{secret, consumer, expiresAt, ttlS: 60}`: 32 random bytes (64 hex characters),
  valid 60 s and for one `login_redeem`. At most 8 live secrets per consumer (minting a 9th drops the oldest).
- `login_redeem {consumer, secret}` -> `{role: "owner", consumer, label, mintedBy, mintedAt}`; `mintedBy` is the
  minting connection's `auth.client`. Every live secret of the consumer is compared in constant time; a wrong, used,
  expired or other consumer's secret fails with the same message.
- KAP only: over the file bridge both fail (a result file would keep the secret on disk). Only a SHA-256 of each secret
  is kept, in memory; secrets are never logged (kiln.log says who minted for whom, and who redeemed).
- (0.2.0-dev.31.12) The launcher never puts the secret on a command line: it opens a one-use bootstrap address of the
  server's web panel gateway (contracts.md, `admin_open_web_panel`) whose page holds the secret and sends the browser on
  to `https://<the server's own loopback origin>/launcher#secret=` with `location.replace`. On Linux the page is only
  served to a program of the launcher's own user. The secret is minted by the Kiln.Admin of the same data root the
  panel's `launcher-endpoint.json` was read from (one boot.json read per open), so it only ever goes to the panel
  beside that Kiln.Admin. The panel's page removes the fragment from the address bar at once;
  a browser's history may still list the used URL, and the secret in it is dead (one use, 60 s).
- (0.2.0-dev.31.19) When the panel's `launcher-endpoint.json` names its address on the internet (`public`, Kilnwarden
  0.1.4) and the launcher's check of it passes (the certificate the file names, the owner exists, the launcher's login
  is on; contracts.md, `admin_open_web_panel`), the bootstrap page sends the browser to `<public>launcher#secret=`
  instead, and the panel redeems it the same way through the relay. Kilnwarden refuses such a login through the relay
  while no owner exists (a setup grant works on the server's own computer only), and its threat model for the public
  address is in its docs/protocol-relay-broker.md §7.1. A server whose "Always open the web panel on this computer" is
  on (contracts.md, `admin_web_panel_settings`) never gets that check: the login always goes to the gateway on this
  computer, as before 0.2.0-dev.31.19.

### Commands as forms
`commands_describe` gives a panel what it needs to turn every command into a form. Per command (unchanged): `name`,
`aliases`, `usage`, `description`, `permission` (its level: everyone, admin, console), `node`, `owner` (the mod's id),
`typed`, `usageLines`, `tree`. Per tree node, new: `level` next to `permission` (a subcommand's own node), and for an
argument `optional` (true when the line may end before it) and `default` (a `[Command]` method's parameter default: a
number, true/false, text, an enum value in lower case, a duration in seconds). Per argument type, added to `type` and
`describe`:

| type | fields |
|---|---|
| `int`, `double` | `min`, `max` (when set) |
| `word`, `string`, `greedy` | `greedy`, `quotable` |
| `enum`, `choice` | `options` |
| `player`, `players` | `many`, `selectors` (`@s @p @r @a`; `@e[type=player]` too) |
| `entity`, `entities` | `many`, `selectors` (`@s @p @r @a @e`) |
| `position` | `relative` (`~` offsets) |
| `duration` | `unit: "s"`, `min`, `max` (seconds) |
| `time` | `unit: "h"`, `min: 0`, `max: 24` |

`command_run`, `command_complete` and `commands_describe` take an optional named source and a level cap:
- `source`: who runs it, e.g. `web:<user>` (one line, at most 80 characters). It is the command source's name in
  kiln.log (`command /kick by remote web:alice (up to admin): ok`) and in `CommandExecutingEvent` /
  `CommandExecutedEvent`. It needs `level`.
- `level`: `everyone`, `admin` or `console`, the highest command level the line may use. Commands, subcommands and
  permission nodes above it are refused (also a node granted to a player by name, and a handler's own `Has` check),
  and below `admin` the source is no admin. `commands_describe` with a level lists only what it may run.
- With `steamId` the line runs as that player, with the player's permissions, capped at `level` when given.
- Without both: as before, the remote "dashboard" with admin rights (the launcher's console).

## 12. KAP/1 over a WebSocket (web pages, 0.2.0-dev.30.9)
The admin pages also run in a browser, outside the launcher (the `@kiln/admin-ui` package, [admin-pages.md](admin-pages.md)).
There the page talks to its host over a WebSocket, and the host (Kilnwarden, inside the server) speaks TCP KAP/1 to
Kiln.Admin with the admin token. The browser never sees the token and never authenticates in KAP: signing in is the host
page's job (a session cookie, or a one-time ticket in the socket's URL), and the socket it hands to the page is already
signed in. The page side is `launcher/src/api/adminWs.ts` (`createWebSocketTransport({url})`); the host decides which
ops and topics a user may have.

- **Messages:** one frame per WebSocket message: the frame's JSON object (section 2's payload) as a text message, with no
  length prefix. A binary message holds the same UTF-8 JSON. Section 2's limits apply: the page never sends a request
  larger than `ready.limits.maxClientFrame` (it refuses it itself, `invalid_argument`). A limit that is missing or not a
  number of at least 0 keeps section 2's default.
- **Opening:** after the upgrade the host sends `hello` (optional; `proto`, `kiln`, `admin`, `server {id, name}`; no
  `nonce` or `auth` needed) and then `ready` (`ops`, `topics`, `limits`, `restart`; `session` is the host's id, `mac`
  is left out). Nothing comes from the page before `ready`, and the page never sends `auth`. A `hello` with another
  `proto` than `kap/1` is refused. An `error` frame before `ready` refuses the connection (`auth_failed`/`auth_required`
  as `auth_failed`, other codes as in section 6); the page waits at most 10 s for `ready`.
- **Then:** sections 4 to 6 unchanged: `req`/`res` by id, `sub`/`unsub`/`push`, `ping`/`pong` (the page pings after
  `limits.pingS` without sending, answers the host's pings, and drops a host silent for `limits.idleS`), `error`,
  `bye`. Ids are per socket. Unknown frame types are ignored.
- **Closing:** close codes 4401 (not signed in, or the sign-in expired) and 4403 (not allowed) are final: the page shows
  "not connected" and does not retry. Any other close, a `bye` or a silent host is retried with backoff (1, 2, 4 ... 30
  s); after a reconnect the page subscribes its topics again. A browser cannot read an HTTP status from a refused
  upgrade, so a host that refuses one should accept it and close with 4401 or 4403 instead.
- **Sessions:** as the launcher's hub: one per server, its id stable across reconnects; events `closed {retry}` and
  `ready` as in the launcher's `kiln://admin`.
- **Restart:** the op `server_restart` (section 11, Kiln.Admin stops the server it runs in) is a `req` like any other.
  The launcher's own restart of a server it manages is a launcher command, never a KAP op, and a web page cannot reach
  it.

## 13. Server stats, the combat tally and the players' session fields (0.2.0-dev.31.33)
Additions for Kilnwarden's admin deck-out, all within kap/1 (new ops, a new topic, new optional fields). They are
Kilnwarden's: the Kiln Launcher's own admin pages do not list or show them (`launcher/src/admin/catalog.ts` has the
gate). Typed calls: `launcher/src/admin/api/stats-admin.ts`; the code is in
`mods/Kiln.Admin/Ops.Stats.cs`, `Ops.Tally.cs` and `Ops.Players.cs`.

| Op | Arguments | Result |
|---|---|---|
| `server_stats` | - | `{startedAt, uptimeSeconds, kilnVersion, apiVersion, gameBuild, slots, players, entities, saveBytes, worldFile, lastSaved, autosaveSeconds, saveState}`: `startedAt` and `lastSaved` are ISO 8601 UTC; `uptimeSeconds` since the process started; `apiVersion` the mod API this Kiln serves; `gameBuild` Steam's build id of the game (from the server's `appmanifest_2278520.acf`, beside `common/` or inside the install folder; null when there is none, as in a container); `slots` from `enshrouded_server.json` `slotCount` (else the game's slot count); `players` in game; `entities` `World.EntityCount`; `saveBytes` and `worldFile` (the file's name, no folder) of the world file; `autosaveSeconds` and `saveState` from Kiln.Saves. Every part but the versions and `players` is null when the server cannot read it. The frame and tick times, CPU, memory and GC are the `metrics` topic's |
| `combat_tally` | reset? (true) | `[{steamId, name, dealtCreatures, dealtPlayers, taken, kills, playerKills, deaths, since}]`, most damage dealt first. With `reset: true` the table is emptied, counting begins at that moment (`since`, unix seconds) and the empty table is the answer; `kiln.log` says who asked (`by`, else the KAP client's name) |
| `players` (extended) | - | each player also has `userGroupId` (the server user group's id) and `rights` (what that group gives: `kickBan`, `accessInventories`, `editBase`, `editWorld`, `extendBase`; `ReceiveExp` is in every group and not listed), both left out when only the game log is read (it has neither), and `rights` alone left out when the group's rights are unknown, `team` ({id, name, color, leader}) when Kiln.Admin's teams have the player in one, and `powers` ({god, stamina, mana, noFall, aura}, only the switches that are on) when they have any |

- **The tally** counts what kiln.combat sees, observe only (nothing is held, cancelled or changed): `EntityDamagedEvent`
  gives damage dealt to creatures (a player attacker, a target that is not a player) and to players, and damage taken
  (a player target, whoever hit); healing, hits that took nothing, and a player's damage to themselves are not counted,
  and a blow past the health left counts what was left. `EntityDeathEvent` gives deaths (a player victim), kills (the
  killing blow's root attacker was a player and the victim not) and player kills (the victim a player; never a suicide).
  A player is a row from their first hit or death; at most 1000 rows. `kills` is the killing blows.
- **Keeping it:** in memory, written every 5 minutes (when it changed) and at unload to `kiln/data/kiln-admin/tally.json`
  (`{format: 1, since, rows}`; atomic, never on the tick thread), read at the next start; a file that is not a tally is
  left alone and a new one starts, with a warning in `kiln.log`.
- **Topic `tally`** (listed in `ready.topics`; one of the data topics op modules push, see `TcpAdmin.DataTopics`): `{at (unix ms), since (unix s), rows: [...]}` with the op's rows, at most every 2 s and only
  when the table changed since the last push, to its subscribers only. Nothing is built while nobody is subscribed.
