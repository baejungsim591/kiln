# Admin pages

The Kiln Launcher's server administration: live tools as launcher pages, on Kiln.Admin's op table over
KAP/1 ([admin-protocol.md](admin-protocol.md)). Code: `launcher/src/admin/**`,
`launcher/src/api/{admin,adminTauri,adminWs,shared}.ts`, `launcher/vite.admin.config.ts`,
`tools/launcher/{mock-admin.py,admin-shots.mjs}`. The same pages are the package `@kiln/admin-ui` for web pages (Kiln
Web Admin): see "The @kiln/admin-ui package" below.

## Mounting
`<AdminRoutes/>` (`src/admin/index.tsx`) reads `:id` from the route (or takes `serverId`), opens the server's shared
admin session (`<AdminProvider>`) and renders the pages. App.tsx mounts it at `servers/:id/admin/*` inside the server
layout, whose grouped list links the pages and whose live sentence shows the connection (reconnect and the transport
are in its `···` menu, or in the banner pages show while disconnected). Configs, Mods and the console are merged into
the server's own pages (`/servers/:id/configs`, `mods`, `overview`; the old admin routes redirect there, in the router
itself: `ADMIN_MERGED` in `shell/serverNav.ts`, so an old link does not wait for the admin pages' bundle). Each page's
default export also works on its own route (`withAdmin` adds a provider from `useParams().id`).

| Route | Page | Ops (Kiln.Admin) |
|---|---|---|
| `players` | who is in the world (live) as a table and the selected player's form: SteamIDs, rights, health; teleport (player, waypoint, grave, coords), give item (the item picker on `item_search`: icon, category, rarity; gear with level/rarity), heal, god, kill (typed confirmation), inventory, tell; everyone seen | players (state), teleport, teleport_to_player, give_item, item_search, heal, god, kill, inventory, tell, permissions_get |
| `map` | Leaflet map: tiles + WebGL relief, markers, place names, find & filter, search, players gliding with the pushes, follow, waypoints, graves, zones drawn and editable, enemies near players, routes, context menus (teleport, waypoint, protect an area) | zones_list, zones_add, zones_remove, teleport, teleport_to_player, enemies |
| `zones` | protection zones: list, add/edit (centre from a player, picked on the map or as numbers; a radius slider, on Kilnwarden a sphere or a box with a size per side; refused actions; owners from the player picker; admins), remove, the build's hooks | zones_list, zones_add, zones_remove, gameplay_status |
| `items` | the server's item list with icon, category and rarity; the selected item's form: give to a player (quantity and level steppers, rarity choice), drop into the world | item_search, give_item, spawn_item |
| `spawn` | the creature picker (the server's catalog + a local catalog + types the server saw; a GUID as the raw id), any positive Int32 count next to a player or at coords, spread, Level, Health and Damage (as Raids' lines: empty is the game's own; a host's creature browser fills them with the creature; a Kiln.Admin from before them is told so in a toast), labels, remove spawned | spawn, enemies, despawn_spawned, creature_catalog |
| `world` | time of day (presets, slider, HH:MM, game-clock reset), weather reset, broadcast, live world settings (the game's ranges), make permanent | time_get, time_set, weather_reset, broadcast, settings_get, settings_set, settings_save |
| `combat` | players' health, heal/god/kill; any entity by id (health, damage, kill); creatures near a player or coords; deaths with the killer | health, heal, god, kill, damage, enemies, state.combatDeaths |
| `creatures` | Kiln.Creatures: catalog search with spawn (at a player or coords, any positive Int32 count), creatures nearby, inspect (state, level, values, home, loot) with set/reset through a typed control per field and commands (stay, heal, moveto, attack, guard, stopguard; the target from a player picker); changes are Kiln.Admin's layers  | creature_status, creature_catalog, creature_near, creature_inspect, creature_set, creature_reset, creature_spawn, creature_command |
| `gamedata` | kiln.gamedata: the entry picker over every section (templates, arsenals, sequences, buffs, perks, skills, items) or one section's list, an entry's values as typed rows (the game's value, reset per field, reset the entry); advanced: set a path to a pack value by hand, the raw JSON; changes are Kiln.Admin's layers  | gamedata_status, gamedata_search, gamedata_get, gamedata_set, gamedata_reset, template_fields |
| `permissions` | groups (admin, inherits, rules from the node picker), server user groups → Kiln groups, players' groups and rules (the player picker; a SteamID64 as the raw id), check (explained), nodes | permissions_* |
| `content` | status, look up (the entry picker over items, recipes, loot and drop tables; fields edited in place with typed controls, the game's value and a reset per field; a recipe's ingredients as rows), single-field fallback, data packs + conflicts + re-apply, mods' new definitions (the raw JSON as an advanced view), sync status | content_* , sync_status |
| `configs` (merged: `/servers/:id/configs`) | config list, SchemaForm on the live schema (Kiln validates every change), pending-restart values, re-read | config_list, config_get, config_set, config_reload |
| `mods` (merged: `/servers/:id/mods`) | one table with the files: state, tick cost, faults, errors, deps; run tests, reload, unload (confirm), load; on/off for the next start (`server_mods` / `server_mod_enable`) | mods, mod_test, mod_reload, mod_unload, mod_load |
| `console` (merged: the server's Overview) | command line with completion (Tab), history (Up, Down), run as a player, the command list with usage | command_run, command_complete, commands_describe |
| `saves` | save status, save now, Kiln backups (name rules), restore staged for the next start (typed `restore`), cancel, restart | save_status, save_now, backup_list, backup_create, backup_restore, backup_cancel_restore |
| `crashes` | Kiln's crash reports, newest first, the text with a filter; from the folder (`logs_crash_reports`) while the server is stopped | crash_reports |

The Spawn page's **Seen near players** scan rounds its centre to the nearest 16 m grid point, so small live player
movements do not create a new query. Its radius is padded by the maximum 3D snap error (8√3 m), to about 94 m, so
all enemies within 80 m of the player stay covered anywhere in the cell. Its previous rows stay visible while a new scan
loads, including when the player crosses a grid boundary, but are not carried over when switching players, servers
or sessions. This applies to both the launcher and Kilnwarden through `@kiln/admin-ui`; spawning itself still uses
the exact selected position.

**Kilnwarden-only pages (0.2.0-dev.31.33).** These are in `@kiln/admin-ui` for Kilnwarden's panel and are listed
nowhere in the Kiln Launcher (the host decides which pages it lists):

| Page (route) | What | Ops |
|---|---|---|
| `spawners` (`AdminSpawnersPage`) | persistent spawners (what, where: a place or a position, count, level/health/damage, respawn delay, activation radius, spread, on/off) with live status (alive, player near, next respawn, refusals); places (save at a player or coordinates, note, teleport a player there, remove); Summon now with level, health and damage; `PlacesCard` and `SummonCard` are exported for other pages | spawners_list, spawners_set, spawners_remove, spawners_reset, places_list, places_set, places_remove, creature_spawn, creature_catalog, teleport; topic `spawners` |
| `raids` (`AdminRaidsPage`) | running raids (phase, alive/total, time left, stop), raids (group, target zone or place, schedule, only while a player is there, warning, launch now), group templates (lines: what, count, level/health/damage, loot) with launch now at a target | groups_list, groups_set, groups_remove, raids_list, raids_set, raids_remove, raid_launch, raid_stop, zones_list, places_list; topic `raids` |
| `teams` (`AdminTeamsPage`) | teams (name, colour, members, leaders, friendly fire, who made it), PvP (off / everywhere / PvP zones only, players may make teams, the players now: in a safe zone, in a PvP zone or open, can be hit), the `/team` chat commands | teams_list, teams_set, teams_remove, teams_member, pvp_get, pvp_set |
| `bases` (`AdminBasesPage`) | bases (name, altars, owner team or players, founder, protection: build, private kinds, item moves, altar actions, admins), locked objects (by entity or template and position, what they refuse, owner, slots, label, found or missing), chest labels; `LockObjectCard` and `ChestLabelCard` are exported for the world chests view and the map. Since 0.2.0-dev.32.1 a base's row opens to each of its Flame Altars (below) | bases_list, bases_set, teams_list, altars_list, objects_list, objects_protect, objects_remove, chest_label |

On Kilnwarden the Zones page also shows (only after the host calls `setProtectFeaturesShown(true)` from
`src/admin/api/protect-admin.ts`): safe and PvP zones (`pvp: "arena"`), zones that follow a base, the kinds a zone's
open/loot/move denies cover, and the `transfer` and `altar` actions. The Kiln Launcher's Zones page is unchanged.

**Zone presets and a base's Flame Altars (0.2.0-dev.32.1, AlphaNovaLight; Kilnwarden only).** Behind the same
switch (`useProtectFeatures()`):

- **The kinds of zone** (`src/admin/pages/zones/ZoneKinds.tsx`, rules in `src/admin/zones.ts`). The map's "New zone
  here…" asks for a name and a radius (the map's handle), then two tiles and a small "Advanced…" (the form as it was:
  the checkboxes and "Owners…"). **PvP zone** sends `deny: []`, no owners, `allowAdmins: true`, `kinds` and `base` null
  and `pvp: "arena"`: players may fight there and nothing else changes. **Safe zone** sends the same with `pvp: "safe"`
  and, each by a switch on the tile, `heal: 4` (percent of a player's health every 2 s) and `calm: true`. The switches
  exist only for the effects `gameplay_status.zoneEffects` lists; an effect it does not list is never sent. The circle
  being drawn takes the tile's colour. The Zones page's "Add a zone" starts with the same tiles and a third, "Custom"
  (the full form, which also has the heal rate, 1 to 25, and calm); a preset asks for a name, a radius and a centre
  only. A changed zone opens on its tile when it is exactly a preset, else as the full form without the tiles (so
  picking a preset never drops a zone's refusals or owners). A changed zone is sent whole, as `zones_list` gave it
  with the form's changes (an older Kiln.Admin needs the centre, radius and deny list); the radius box shows whole
  metres, and a save that leaves it so sends the zone's own radius back. No "A zone without owners?" question for a zone that
  refuses nothing.
- **The PvP tile's note** reads `pvp_get`: with PvP off, "Allow PvP in PvP zones" asks the Teams page's question
  ("Turn PvP on (PvP zones only)?": PvP goes on for the whole server) and then sends `pvp_set {mode: "arenas"}`. It is a
  sensitive op in Kilnwarden: without a recent proof the gate answers `reauth_required`, the panel's own KAP socket
  opens its identity prompt, and the button is pressed again (as on the Teams page; no host seam of its own). Where the
  session has no `pvp_set` the note says an admin can; with PvP everywhere it says the zone matters only in "PvP zones
  only".
- **A zone's kind is shown**: in the Zones table (PvP zone / Safe zone, "Heals 4 %", "Calm", and "Calm (not working)"
  with the server's `calmReason` where `calmActive` is false), in the map's popup and Live tab ("PvP zone · 40 m",
  "Safe zone · heals · calm · 60 m") and by colour on the map (PvP ember, safe green, any other protection zone blue).
  A zone that follows a base has no "Change the radius…".
- **A base's Flame Altars** (`src/admin/map/altars.ts` `baseAltarLines`). On the Bases page the "2 altars" button opens
  the row to one line per altar: its name or "Flame Altar 2/2", a level pill, its position, "Abandoned", and "Show on
  the map" (opens the map there, turns its Flame Altars on if they were off, and flashes the pin). The lines are `bases_list`'s altars joined to `altars_list` by
  entity; without `altars_list` (a role the host does not open it to, a Kiln older than 0.2.0-dev.31.32) they are what
  `bases_list` itself says of each altar (pos, level and name since this patch), else the names with a hint. On the
  map the pins name their base where it has more than one altar ("Brannoc's hall · altar 2 of 2"), the Live tab lists
  the altars by base, and "Show base" fits the base's box.
- **Test ids**: `zone-kind-pvp`, `zone-kind-safe`, `zone-kind-advanced` (the map's "Advanced…" and the page's "Custom"),
  `zone-safe-heal`, `zone-safe-calm` (each wraps its switch), `zone-pvp-mode-note` (`data-mode`: off, everywhere,
  unavailable), `zone-calm-note`; `base-expand-<key>`, `base-altars-<key>`, `base-altar-<entity>-show`,
  `base-altars-hint`; `map-base-<key>` (the Live tab's group). `<key>` is `bases_list`'s `key`.
- The web harness switches the feature on with `window.__kilnHarnessProtect = true` (as Kilnwarden's web entry calls
  `setProtectFeaturesShown(true)`). Tests: `unit/admin-zone-presets.test.ts`, `unit/admin-base-altars.test.ts`,
  `unit/admin-mock-zones.test.ts` (the mock keeps Kiln.Admin's contract), `tests/admin-zone-presets.spec.ts`,
  `tests/admin-base-altars.spec.ts`, and the goldens of `tests/admin-zone-goldens.spec.ts` (1440 and 390 px, no game
  art).

**Zone shapes: spheres and boxes (0.2.0-dev.32.3, AlphaNovaLight; Kilnwarden only).** Behind the same switch, where
`gameplay_status.zoneShapes` lists `"box"` (Kiln.Admin 0.2.0-dev.32.3; the protocol is in admin-protocol.md, "zone
shapes"):

- **Sphere / Box tiles** (`src/admin/pages/zones/ZoneShape.tsx`) in the Zones form (any kind, not on a zone that follows
  a base) and in the map's "New zone here…". On an older server the Box tile is off and says "Box zones need Kiln
  0.2.0-dev.32.3 on the server." Switching keeps the other shape's values (the radius while it is a box, the sides
  while it is a sphere); a sphere first turned into a box becomes the box around it (2r each way).
- **The box editor**: the size in words ("120 × 20 m, 30 m high", and the ground it covers), a chip per floor side
  (east-west, north-south) and one for the height that scroll or drag sideways (Shift: 10 m steps, Alt: tenths; the
  arrows, Page Up/Down, Home and End; never a text box), the height on a vertical slider (log scale, 1 to 4000 m) with
  presets (Low 10 m, House 30 m, Tower 100 m, Ground to sky 4000 m; a box stands around its centre). The Zones page adds
  the box seen from above, with a handle on each side and corner and the box itself to move it (a drag moves a side by
  as much as the pointer moved; a thin box, a wall, keeps its side handles 14 px from its centre and hides its corners).
- **On the map** a box draft has a handle on each side (that side moves, the opposite one stays, the centre follows), on
  each corner (Shift keeps it square) and in the middle (moves it), sides in whole metres (Alt: tenths), 1 to 4000 m. A
  drag moves an edge by as much as the pointer moved; a box only a few pixels wide on screen hides its corners and keeps
  its side handles 18 px from its centre. A change from the chips glides the box there. A box zone's menu has "Change
  the size…" (the same handles and chips; Save sends `name`, `x`, `y`, `z`, `shape: "box"` and `size` only) and never
  "Change the radius…". The Zones page's "Shape it on the map" opens a saved box's size there. Both only for a box whose
  sides zones_list gives (`size`), so `shape` and `size` never go to a Kiln.Admin that lists none.
- **What is sent** (`zoneArgs` in `src/admin/zones.ts`): a box sends `shape: "box"` and `size {x, y, z}` and never a
  radius (Kiln.Admin refuses any radius on a box other than exactly the listed one); a box opened as a box and saved as a
  sphere sends `shape: "sphere"` with its radius; a new sphere sends what it always sent. A zone that leaves its base for
  a box of its own starts from its base's box with each side brought into 1 to 4000 m, and always sends that size. A box
  is kept without a radius only when its sides are known: a base's zone listed by a Kiln.Admin older than
  0.2.0-dev.32.3 (shape box, no `size`) opens as a sphere, as it always did, and leaving its base sends the radius (Kiln
  0.2.0-dev.31.35 needs it). The box editor shows only where the server lists "box"; elsewhere a saved box says it keeps
  its shape and size. Switching a box to a sphere brings its radius into 1 to 2000 m.
- **Shown everywhere**: every box zone (its own, or a base's) is drawn as its box on the map, in the Kiln Launcher too (a
  box of its own around `pos` by `size`, a base's from `min`/`max`). The Zones table's Size column has a shape icon and
  the sides ("120 × 20 × 30 m"). The Kiln Launcher's page shows a box's sides, keeps a box a box when it saves it (no
  radius sent; "A box, … Saving keeps its shape and size.") and its map has no radius change on a box.
- **Test ids**: `zone-shape-sphere`, `zone-shape-box`, `zone-box-editor`, `zone-size-readout`, `zone-size-x`,
  `zone-size-y`, `zone-size-z`, `zone-height`, `zone-height-<low|house|tower|sky>`, `zone-plan` (grips:
  `[data-grip=e|w|n|s|ne|nw|se|sw]`), `zone-shape-on-map`, `zone-kept-box`; on the map `.ka-box-grip.ka-grip-<grip>`.
  Tests: `unit/admin-zone-shapes.test.ts` (payloads, handle math, the mock's shape rules), `tests/admin-zone-shapes.spec.ts`.

Their typed calls, limits and the topic hook (`useAdminTopic`) are in `src/admin/api/creatures-admin.ts`
(`CREATURES_ADMIN_PAGES`, `CREATURES_ADMIN_OPS`, `CREATURES_ADMIN_TOPICS`, for `catalog.ts`'s host gate) and in
`src/admin/api/protect-admin.ts` (`PROTECT_ADMIN_PAGES`, `PROTECT_ADMIN_OPS`, `setProtectFeaturesShown`).

Input is validated before anything reaches the game (SteamID64s, nodes, group names,
backup names, field paths, amounts 1..10000, whole spawn counts 1..2147483647, radius 1..2000 m, coordinates ±1e6, waypoint names
1..40, config paths and list sizes); Kiln.Admin validates again and its message is shown as is.

## Hooks (`src/api/admin.ts`)
Both forms work: without a server id the hooks use the nearest `<AdminProvider>`. The hub reaches Kiln.Admin through
an `AdminTransport` (`configureAdmin({transport, host})`): in the launcher `src/api/adminTauri.ts` (the Tauri commands
`admin_*` and the `kiln://admin` event, installed by `src/main.tsx`), in a web page `src/api/adminWs.ts`.

| Hook | Returns |
|---|---|
| `<AdminProvider serverId>` | shares the server's session with everything below; the last user closes it 30 s later |
| `useAdminState([serverId])` | `AdminHubState`: `status` (idle, connecting, ready, reconnecting, error), `session` (AdminSession: transport, ops, topics, kiln, server), `state` (the latest `state` push), `stateSeq`, `stateAt`, `error`, `retryAt`, `gaps`, `ops` (Set), plus the contract's `transport`, `connecting` |
| `useHasOp(op)` / `useHasOp(serverId, op)` | true when `ready.ops` has the op; pages gate with `<NeedsOp ops>` ("needs a newer Kiln.Admin") |
| `useAdminCaller([serverId])` | `(op, args) => Promise<data>`; rejects with KilnError (`op_failed` with the op's message; `unsupported` for an op the server lacks) |
| `useAdminCall(op, {invalidates?, ...mutation options})` | a TanStack mutation: `mutate(args)` |
| `useAdminQuery(op, args?, options?)` | a TanStack query keyed by server, op, args and session (a reconnect refetches); disabled until the op is available |
| `useKap([serverId])`, `kapOps(call)` | typed calls of the newer ops: `adminInfo`, `serverRestart`, `serverRestartCancel`, `loginMint`, `loginRedeem`, `updateList`, `updateStage`, `updateCancel`, `updateRollback` (each a KAP request; check with `useHasOp`) |
| `callAdmin`, `invalidateAdmin`, `reconnectAdmin(serverId, kind?)`, `onAdminState`, `onAdminTopic` | the same outside React |
| `configureAdmin({transport, host})`, `adminTransport()`, `adminHost()` | the transport seam and the app around the pages (below) |

The hub follows the Rust AdminHub, and every transport behaves like it: `connect` (`admin_connect`) returns the
server's one session (stable across its internal reconnects); the event `{kind:'closed', retry:true}` shows
"Reconnecting…" until `{kind:'ready', transport, ops, topics}`; `retry:false` is final (the Reconnect button); without
`retry` (an older backend) the hub reconnects itself after 10 s. A failed connect (server stopped, no endpoint) is
retried with backoff 1..30 s while a page is open. A call's `not_found` (session forgotten) reconnects;
`admin_unavailable` shows reconnecting. Switching the transport kind (auto, tcp, file, ssh: the kinds the transport
offers; a web page has none to pick) closes the session first. The kind is kept per server in localStorage.

## What the launcher remembers per server
`src/admin/history.ts` (localStorage `kiln.admin.history.v1.<serverId>`), fed by every state push of every connected
server: SteamIDs and names of players seen, deaths with killers from
`state.combatDeaths` (last 300), graves from `state.deaths` (older Kiln.Admin), waypoints (1..40
characters) and enemy labels. The map's look and filters:
`kiln.admin.map.v1`; the console's lines and history: `kiln.admin.console.v1.<serverId>`.

## Map assets (never committed, never bundled)
They are Keen Games' game data: the launcher makes most of them from the user's installed game
([gameart.md](gameart.md)). Layout: `map/{tiles,gpu,data,i,fonts}`, `data/{creature-templates,items}.json` (31 MB). Every page
reads them through one helper, `assetsRoot()` (`src/admin/catalog.ts`):

| Where | Base URL | Filled by |
|---|---|---|
| dev (vite, `tauri dev`, a browser) | `/assets-local/` (vite serves `launcher/assets-local/`, gitignored) | a link to `<data>/admin-assets` |
| release launcher | `kiln-asset://localhost/admin/` (Windows `http://kiln-asset.localhost/admin/`): `src-tauri/src/assets.rs` serves `$KILN_ADMIN_ASSETS`, then `<data>/admin-assets/` (debug builds also `launcher/assets-local/`) | in the app: Settings → Game art (`app_assets_import("admin", from)`, `app_assets_status`) |
| override | `VITE_KILN_ASSETS` | - |

Dev uses the vite path because WebKitGTK refuses custom-scheme images and CSS from the `http://localhost:1420` page
under `tauri dev`. Without the assets the map shows a banner (with the import button in the launcher) and draws the
live overlays on the plain world plane; Spawn falls back to the enemy types the server has seen. A host words that banner
and the Markers tab's line itself through `useMapNoArt` (the host seam, below).

The map's Live tab has a Flame Altars section (since 0.2.0-dev.31.32, Kiln.Admin's `altars_list`, read every 15 s while
its switch is on): each altar as a flame with its name and its build zone as a box (abandoned ones grey), a legend, the
count with the Flame level's limit, and a Show button per altar; hover an altar for its level and zone, click it for its
menu (teleports to it, New zone here…, a route, a waypoint). Where the server's Kiln.Admin has no `altars_list` the
section says so in one line, "needs Kiln 0.2.0-dev.31.32 or later", when the server's Kiln is older (the session's
`kiln`) or doesn't say which it is. When that Kiln is new enough but the session doesn't list the op, a host that lists
only the ops a role may use left it out (Kilnwarden 0.1.8: a moderator read, as `build_bases` is, since where players'
bases stand matters on PvP servers), and the section is left out too: no line, no switch, no request (`altarsHidden`).
"New zone here…" on a spot, a marker or an altar opens the zone form with that centre and draws the zone with a handle
on its west edge (clear of the menu): dragging it sets the radius, typing moves it (`tests/admin-map-altars.spec.ts`).

The Map page fills the height its parent gives it when that parent is a flex column (the launcher's server page,
Kilnwarden's frame), and the map fills the page whatever the side panel holds: Markers, Find & filter and Live scroll
inside the map's height, and the search results end 12 px above the map's bottom edge and scroll there. In a parent of
no set height the map is the window's height under the page, less 18 px. `tests/admin-map-layout.spec.ts` checks the
launcher's flex column at 1920×1080, 1360×860, 1280×800 (the Deck) and 1024×640, and the parent of no set height (the
web harness) at 1280×800.

### Map readability (0.2.0-dev.32.16)

In **Markers → Map look**, **Label text size** and **Icon size** each offer Small, Medium, Large and Extra large,
with lettering and actual marker-icon samples instead of number boxes. Medium is the original size; the other steps
are 80%, 130% and 160%. **Label font** offers Original (the existing place-name and live-label fonts), Sans (the
bundled UI sans) and System (the browser's system UI sans, for clearer lettering). No extra font download is needed.
The choices also work for live overlays when there is no map art. They do not change the in-game map.

These preferences belong to the browser, not the server: they are stored only in that browser's `localStorage` under
`kiln.admin.map.readability.v1`, so they apply to every server in the launcher and, in Kilnwarden, to that Kilnwarden
address (browser storage is per site). Each setting is read on its own: a missing or unknown one uses its default
(Medium, Medium, Original) and the others are kept; a record that is not readable at all gives the original map. With
nothing saved the map draws, hit-tests and stacks labels exactly as before. Changing icon size changes the canvas hit
bounds (an item's ring counts at a chosen size) and live-marker boxes as well as their drawing; player-name stacking
measures the selected font and size. All three controls are in the shared map exported by
`@kiln/admin-ui`: Kilnwarden needs an admin-ui rebuild to pick them up.

`launcher/unit/admin-map-readability.test.ts` covers storage and radius scaling;
`launcher/tests/admin-map-readability.spec.ts` covers browser persistence, hover/click bounds, live-marker sizing,
and synthetic-art goldens at 1440 and 390 px. The goldens contain no extracted game art or fonts.

## Development and testing
- Browser mock (no backend): `bun x vite` (1420) or `KILN_ADMIN_MOCK=1 bun x vite --config vite.admin.config.ts`
  (1421). `src/admin/mock/` answers the `admin_*` commands from `fixtures/synthetic.json` (the shapes of a real
  Kiln.Admin's results; Kiln's own results kept, game content invented: "Test Sword T2", "Creature A", synthetic
  content fields; made by `mock-admin.py synthesize`) plus a small simulated world (two players walking, time, zones,
  permissions, configs, content edits, backups); the server id `offline` refuses to connect. A real capture
  (`mock-admin.py capture --server <dir>`) holds game names and stays local in
  `launcher/assets-local/fixtures/kiln-admin.capture.json` (gitignored); both mocks prefer it when present.
- Dev KAP bridge (dev server only, not in builds): `KILN_ADMIN_SERVER=<server dir>` or
  `KILN_ADMIN_SERVERS="lab=<dir>,mock=<dir>|host:port@tokenfile" bun x vite --config vite.admin.config.ts`: the browser's
  `admin_*` commands go to `/__kap/*`, which speaks KAP/1 (HMAC handshake, `maxFrame` from `ready.limits`, pings,
  reconnect with `closed{retry}`/`ready` like the Rust hub) to a real Kiln.Admin or the mock server.
- `tools/launcher/mock-admin.py`: KAP/1 mock server (`serve [--port] [--dir DIR] [--fixture-hello] [--fixture F]`; DIR
  gets `kiln/data/kiln-admin/{endpoint.json,admin-token}`; the default token is the handshake test vector), a client
  (`call`, `watch`), `capture --server <dir>` (a local capture, paths made anonymous), `synthesize [--from capture]`
  (the committed synthetic fixture) and `selftest`. `synthesize` keeps Kiln's own results (`KILN_OWNED`) and makes
  everything game-derived (items, content, creatures, the log, `altars_list`'s altars): a new op's result goes there,
  not into `synthetic.json` by hand, or the next regeneration drops it. `synthesize --check` writes nothing and exits 1
  when the committed file is not what `synthesize` writes (its timestamp aside).
- Screenshots: `node tools/launcher/admin-shots.mjs [--server lab] [--prefix mock-]` → `.out/launcher/admin-shots/`.

## Pickers instead of text boxes (0.2.0-dev.31.34)
A box that takes a value from a known set, or a value with a shape, is a visual control (Kilnwarden's Raids > New group once asked for a
"Variant id or template name" in a text box). One shared set,
`launcher/src/admin/pick/`, used by every page:

| Piece | What it is | Data |
|---|---|---|
| `EntityPicker` (`EntityPicker.tsx`, rules in `logic.ts`) | the base: a text box that owns a list, as the ARIA combobox pattern has it (combobox, listbox, groups, options, `aria-activedescendant`). It shows the stored id's name with the id in small text under it; typing narrows the list (every word in the name, the id or the small text; keywords such as a GUID from three letters on), the arrows move, Enter picks, Esc closes the list | options from the caller: everything (narrowed here), or a server search's answer (`ranked`) |
| `CreaturePicker` | display name, template name, the kind as groups, level, boss, "added by a mod"; stored by template name or variant id (`creature_spawn`, spawners, groups) or by GUID (`spawn`) | `creature_catalog` (one query per page), plus rows a page brings |
| `ItemPicker`, `ItemNamePicker`, `RarityChoice` | icon, name, category, level range, rarity (its colour and the word), debug name and number; the rarity to give at is one line of gems with the chosen one's word; stored by number (`give_item`, `spawn_item`) or by debug name (`item_edits_set`) | `item_search` (`category`, `rarity`, `maxStack`, `levelMin`, `levelMax`, `blueprint` since 0.2.0-dev.31.34; an older Kiln.Admin's hits list as before) |
| `ContentEntryPicker`, `GameDataEntryPicker` (`EntryPicker.tsx`) | an entry found by name, in groups by kind or section; every kind at once, or one. A row leads with the name players see, a category and rarity, on a tile (a recipe: the icon and name of what it makes; a creature template: the creature catalog's name) | `content_search` (`display`, `item`, `icon`, `rarity`, `category`, `gear` since 0.2.0-dev.31.35; an older Kiln.Admin's hits show a guessed name), `gamedata_search` |
| `TeamPicker`, `NamedPicker`, `PlayerHere` (`OptionPicker.tsx`) | a team with its colour, one of a few named things, the players in the world: closed sets (no raw id), where native selects stood | what the page has (`teams_list`, `bases_list`, the state push) |
| `SteamIdPicker` (`PlayerPicker.tsx`) | a player by SteamID64: in the world first, then seen before or named in the permissions file | the state push, the admin pages' history, `permissions_get` |
| `NodePicker` | the registered permission nodes with what they do and their default level, each mod's `mod.*`, `*` | `permissions_get`'s `nodes` |
| `Stepper`, `Choice`, `FlagChips`, `Swatches` (`controls.tsx`) | a number between minus and plus with its unit and range (empty = "the game's value" where that exists); one of a few as a segmented control (the select above five options); several of a few as chips; a colour as swatches | - |
| `LiveInput` (`fields.tsx`, `Settle` in `logic.ts`) | a `TypedInput` applied to the server as it is changed (Content, Game data: no Set button): the control shows a change at once and sends it 450 ms after the last one, or when the focus leaves it or the entry closes; one call per field at a time, only the newest change after it; the page's success toast has Undo (the game's value where the field had it, else its value before). A session without the set op (`content_set`, `gamedata_set`) shows the values as text | the page's set op |
| `TypedInput`, `ListRows`, `contentSpec`, `gameDataSpec`, `entryLeaves` (`fields.tsx`) | the control a field's schema gives: a switch, a choice, chips, a slider for a byte-sized range, a stepper with the type's range (seconds for `keen::Time`), rows for a list of plain values, raw JSON for what has no shape | `content_entry`'s fields, `template_fields`, `gamedata_get` (for the whole entry the node `{path, type, value, address}`: its `value`'s leaves are the rows), `item_edit_fields` |
| `CoordInputs` (`../common.tsx`), `MapPickHost` (`MapPick.tsx`, `spot.ts`) | a position: "Pick on the map" opens the admin map in a dialog whose menus start with "Use this spot"; the three number boxes stay. A clicked spot takes the ground's height from the map's height data; without it (no map art) x and z are filled in and the form asks for y, never a made-up height | the Map page's own view |

Rules every picker keeps:
- **Free text only for free text** (names, messages, filters of a list on the page). Everything else has a list or a
  control.
- **A raw id is always possible** ("advanced"): the `#` button turns a picker into a plain id box and back; a row "Use
  ... as typed" and leaving the box with a pasted id in it (a GUID, a number, a debug name, a Kiln id) keep the text as
  the id; an id the list does not have is shown as it is, with "not in this server's list".
- **No list, no picker.** Where the session does not list the op (an older Kiln.Admin, a role whose session has no
  `creature_catalog` or `item_search`) the picker is the plain text box it replaced, with a hint that says why.
- **Looks:** the design system's input, segmented control and buttons, and `.ka-picker` (the root; `.ka-pick` is the
  master lists'), `.ka-pick-*`, `.ka-tile`, `.ka-stepper`, `.ka-flagchip`, `.ka-swatch` in `admin.css`, on the `--k-*`
  tokens only, so a host's theme layer styles them.

### How a picker looks (0.2.0-dev.31.35)
A picker is modern, sleek, animated and clean, and never shows a raw id such as `Material_T2_Ore_Copper`.
What follows from that, and where it is:

- **The name always wins.** A row is two lines: the name on the first, whole (it wraps before it is cut), and under
  it, muted, the row's facts (kind, level, rarity) and its id. In 31.34 the facts and the id did not shrink, so in a
  narrow column (Give an item's 300 px aside, Raids, Spawners, Permissions > Players) the name was squeezed to a letter
  or to nothing.
- **Display names lead everywhere** (`pick/names.tsx`): a row, a chosen entry, a table cell, a recipe's ingredient, an
  entry's card and a toast show what players call the thing. A debug name is only the small second line, a search
  key, and the `#` raw view. Where a name comes from, best first:
  1. the host's game names in the UI language (`AdminHost.gameNames(language)`, read once per language, asked again
     while it has none: the Kiln Launcher reads its own game art's `names/names.json`, every item in the game's 15
     languages, by item number; Kilnwarden is to give its asset API's);
  2. what the server says (`item_search`'s `name`, `content_search`'s and `content_entry`'s `display` since
     0.2.0-dev.31.35, `creature_catalog`'s `display`): the catalog Kiln ships, English;
  3. what a mod named its own item (`content_definitions`);
  4. a readable guess made from the debug name (`prettyDebugName`: "Material_T2_Ore_Copper" → "Copper Ore (T2)"),
     drawn as a guess (`<Name>`, `.ka-name-guess`: slanted, a little quieter, a tooltip that says what it is).
  An entry is still found and picked by its debug name or id typed whole (`PickOption.aliases`), and the registries'
  items, their loot data and the recipes that make them are found by the item's display name too.
- **The open list** is drawn on the page's body (a portal, `position: fixed`; `logic.ts` `placeList`): at least 360 px
  wide whatever its box, moved left to stay in the window, above the box where there is no room below, never clipped
  by a scroll box, and it follows its box while it is open (not drawn while the box is scrolled out of sight:
  `inView`). In a modal dialog it is drawn inside the dialog (`listHost`), where screen readers keep to while the
  dialog is open. On a window 640 px wide or narrower it is a **sheet**: the
  window's width, from under the box to the window's foot, with a grip, what it lists and a close button.
- **Tiles** (`pick/icons.tsx`): every entry stands on a 38 px tile, a little lighter than the page, its edge in the
  item's rarity (a boss: ember; a mod's: blue). Inside is the game's icon where the host has it, else a glyph for the
  kind of thing (an item category, a registry or game data section, a creature kind, a permission node). The glyphs
  are the launcher's own icon set (lucide), not game art. Creatures show their portrait where the host has one
  (`AdminHost.creatureIconsRoot`), else their kind's glyph. Players show their initials and the online dot.
- **Motion and states:** the list fades in (150 ms) and out (120 ms), the chosen entry's tile and id line come in,
  rows have hover and keyboard-highlight states; while a search is on its way the list shows skeleton rows; with
  nothing to show it says what is the matter and what to do (too few letters, no match, nothing to choose from). All
  of it is off with `prefers-reduced-motion`.
- **Closed sets are pickers too** (`pick/OptionPicker.tsx`, `EntityPicker`'s `closed`: no raw id): a team with its
  colour (`TeamPicker`: a base's and a lock's owner team), a base (`NamedPicker`: a zone that follows a base), and the
  players in the world as one-click buttons (`PlayerHere`: a zone's centre "where Brannoc stands"; a picker once
  there are more than six). They replaced native `<select>`s.
- **Lock an object** takes an entity id. The one op that lists objects by place is `world_chests` (the world's loot
  chests within 64 m of a spot), so where the session has it the form lists the chests near a player or a spot picked
  on the map, and one click takes the entity; for anything else (a chest a player built, a door, a prop) no op lists
  it, so the id box stays and says so.
- **Phones** (a web host's page at 390 px; the launcher's window is never that narrow): the rules hang on `.ka-page`
  (`ui/index.tsx` `Page`: a class on every admin page's own root, so a host's `.wa-admin > ...` rules still fit) and
  the `.ka-*` classes: two columns stack, a form goes under its table, a table scrolls sideways in its own box, a
  field table reads as cards, and the map dialog puts the map above its side panel.

**Icons.** Items have icons; creatures have portraits where a host gives them and a glyph everywhere else. The game
ships one UI texture per item (`<debug name>_icon`), and the launcher's own game art already has them, made from the
user's installed game (`<data>/editor-assets/icons`, [gameart.md](gameart.md)); the host says where they are
(`AdminHost.itemIconsRoot()`: the launcher gives its `kiln-asset` folder `editor/`, a mod's item comes through the art's
`modded/items.json`; Kilnwarden gives Kiln's asset API, `https://assets.kiln.nexus/v1/items/<build>/`, which answers the
same `icons/<debug>_icon.webp` layout, `services/asset-api`). `pick/icons.tsx` is the one source: `ItemIcon` by debug
name on its tile, the tile with the category's glyph where there is none (a host without game art, an item without art,
art not made yet; after three misses with no hit the folder is left alone until the page is loaded again). A root on
another web origin (the asset API) carries the game's art only, so no `modded/items.json` is asked of it; a root on a
`*.localhost` name is the app's own (the launcher on Windows: `http://kiln-asset.localhost/`) and keeps its overlay.
Nothing is bundled, committed or fetched from anywhere the host did not name.

No picture per creature is known in the game's UI textures: the `*_icon` textures are items (a boss's trophy is an item
too), and the map's are marker icons. `AdminHost.creatureIconsRoot()` (since 0.2.0-dev.31.35) names where portraits
are, laid out as the asset API's `creatures` kind (`<template name>@64.webp`); `CreatureIcon` shows the portrait on the
creature's tile, and without one (no root, no portrait, a mod's variant id) its kind's glyph (enemy, wildlife, animal,
villager), or where the kind has none a drawing of the creature's type, ours: `boss` (the catalog's boss flag),
`undead` (factions Skeleton, Fogger), `beast` (Vukah, WildBeast, Wildlife, FarmAnimal; kinds wildlife and animal),
`humanoid` (Scavenger, Cyclops, Drak, the players' side; kind villager), else the plain creature glyph (Ancients'
constructs, HitAll and factions the game adds later). The tile carries the type as `data-glyph`. The portraits themselves are kiln-eml's rendered stills
([../emf-portraits.md](../emf-portraits.md)) from the client's render models, which a dedicated server's archives do not
have. A shared portrait pack must be rendered from a client archive for that game build and served at the configured
root. Where a portrait is absent, the tile keeps its glyph fallback.

Checks: `unit/admin-pick-logic.test.ts` (search, groups, keys, raw ids, steppers), `admin-entity-picker.test.tsx` (the
combobox as drawn, the raw-id box, the fallback), `admin-creature-picker.test.tsx`, `admin-item-picker.test.tsx`,
`admin-entry-picker.test.tsx`, `admin-player-picker.test.tsx`, `admin-pick-controls.test.tsx`,
`admin-pick-fields.test.tsx`, `admin-spot-pick.test.tsx`, `admin-pick-names.test.tsx` (where a name comes from, the
guess, the host's game names); `tests/admin-pickers.spec.ts` runs them in a real page (the harness as Kilnwarden for
Raids, Teams, Bases and the 390 px checks, the launcher's mock for the rest: a row's name whole in a narrow column, the
list's place, the sheet, the states). `tests/admin-picker-goldens.spec.ts` compares golden screenshots of the key
states at 1440 and 390 px (Linux renders; the mocks' invented content on fallback tiles, never game art; redraw with
`--update-snapshots` after a change that is meant to be seen). `tests/admin-picker-shots.spec.ts` draws the review
set, only with `SHOTS=<dir>`; with `KILN_SHOT_ART=<the launcher's game art folder>` the shots show the game's
own icons and names, handed to the page by request interception (read where they are, never copied).

## The @kiln/admin-ui package
The admin pages are also a workspace package for web pages: Kilnwarden (the web panel mod, mod id `kilnwarden`,
formerly Kiln Web Admin; its DESIGN.md section 4) serves them from inside the server, so both panels get every page.
Nothing is published.

| | |
|---|---|
| Sources | `launcher/src/admin/**` and what its entry reaches: `src/api/{admin,adminWs,shared}.ts`, the design system's Tauri-free modules (`src/ui/*` without TaskProgress, DropZone, dialogFolder), `src/i18n`, `src/theme` |
| Entry | `src/admin/web.ts`: the pages (`AdminRoutes`, `ADMIN_PAGES`, each page), the hub and hooks, `configureAdmin`, `createWebSocketTransport`, `kapOps`/`useKap`, the KAP and op types, `ConfirmHost`, `MapPickHost` (the map dialog behind "Pick on the map": `AdminRoutes` mounts it; a host that mounts pages one by one mounts it beside them), `Toaster`, the languages |
| Package | `launcher/packages/admin-ui/package.json` (`@kiln/admin-ui`, a Bun workspace of `launcher/`; `launcher/bunfig.toml` keeps the install hoisted): `exports` `.` = `dist/admin-ui.js` + `dist/types/admin/web.d.ts`, `./style.css` = `dist/admin-ui.css` |
| Build | `bun run build:admin-ui` in `launcher/` (`vite.admin-ui.config.ts`, `tsconfig.admin-ui.json`, `scripts/admin-ui-dist.ts`): an ES module with React, React Router, TanStack Query (peer dependencies), zustand, leaflet, lucide-react and react-virtual as imports; the stylesheet with the theme, fonts and leaflet's CSS. The last step fails when the bundle (every chunk, and every module its source maps name) or its declarations reach Tauri, the command layer, the launcher's own pages, components or shell, the mock, or a package the package.json does not declare |
| Not in it | the launcher's own server pages that use the admin hooks (Overview, the console `pages/servers/ServerConsole.tsx`, Mods `pages/servers/ServerModsPage.tsx`; Configs is in it as `AdminConfigsPage`), the browser mock (`src/admin/mock`, launcher dev only) |

A web page sets the transport and renders the pages in its own providers:
```tsx
import { AdminRoutes, ConfirmHost, Toaster, configureAdmin, createWebSocketTransport } from "@kiln/admin-ui";
import "@kiln/admin-ui/style.css";
configureAdmin({ transport: createWebSocketTransport({ url: (serverId) => `wss://${location.host}/kap/${serverId}` }) });
// <QueryClientProvider><HashRouter><Route path="servers/:id/admin/*" element={<AdminRoutes />} /> ... <ConfirmHost /><Toaster />
```
`createWebSocketTransport({url, WebSocket?, backoffMs?, handshakeMs?, callTimeoutMs?})`: `url` may be a function, called
at every (re)connect so the host can hand out a fresh ticket; one that throws `{code: "auth_failed"}` ends the session.
The protocol on the socket: [admin-protocol.md](admin-protocol.md) section 12.

The host seam (`configureAdmin`'s `host`, all optional): `assetsRoot()` (where the map art is: the launcher's
`kiln-asset` protocol in a release build; default `/assets-local/`), `useArtStatus()` (a hook: the launcher's Game
art state, so the map probes again), `useMapNoArt(art)` (a hook, called on every render of the map with
`useArtStatus()`'s state: what the Map page says while it has no map art, `{title, body?, action?: {label, onClick,
busy?}, markers?}` (`AdminMapNoArt`): `title` (null: no banner over the map, the host has its own notice), `body` (text
or the host's elements; taller than the map, the banner scrolls inside it) and `action` replace the banner's "Preparing
map art…" / "Map art needs the Enshrouded client" (the banner's box has the class `ka-map-noart`), `markers` (default:
the title; with neither, the launcher's line) the Markers tab's "No map data yet: the launcher prepares it…";
undefined: the launcher's words; `tests/admin-map-noart.spec.ts`), `crashReportsFromDisk(serverId)` (the launcher reads a stopped server's crash
reports), `restartManagedServer(serverId)` (the launcher restarts a server it manages: its Tauri command
`server_restart`), `itemIconsRoot()` (since 0.2.0-dev.31.34: where the game's item icons are, laid out as the launcher's
game art has them; without it the pickers draw a neutral tile, see "Pickers instead of text boxes"), `creatureIconsRoot()` (since 0.2.0-dev.31.35: where creature portraits are, `<template name>@64.webp`; without it a glyph), `gameNames(language)` (since 0.2.0-dev.31.35: a promise of the game's own display names in a UI language, `{items: {"<item number>": name}}`, or null; the launcher reads its game art's `names/names.json`; the pages show these before the server's English names; without it they show the server's), `useSelfSteamId()` (a hook, since 0.2.0-dev.31.32: the SteamID64 of the signed-in user's own player,
so the map's menus offer "Teleport me here" first; Kilnwarden 0.1.8 gives the account's linked Steam sign-in; the
launcher gives none, and every player is listed alike), `creatureBrowse(ctx)` and `mapSpotItems(spot)` (since
0.2.0-dev.32.17, below). Without them the pages leave those parts out: no folder crash list, no "Restart now" for a staged
restore, no "Browse" beside the creature pickers, no host entries in the map's menu. Kiln.Admin's op `server_restart` is something else, a KAP request (`kapOps(call).serverRestart`), and the
names never meet: the WebSocket transport has no way to reach a launcher command
(`unit-tests/admin-{tauri,ws}-transport.test.ts`).

Checks: `unit-tests/admin-ui-package.test.ts` (what the entry reaches, by value and by type),
`scripts/admin-ui-dist.test.ts` (the build's last step on fake builds), `admin-hub.test.ts` (the
hub over a fake transport), `admin-tauri-transport.test.ts` (the launcher's transport at Tauri's invoke),
`admin-ws-transport.test.ts` (a fake KAP-over-WebSocket server); `tests/admin-ui-web.spec.ts` runs the pages in a plain
page (`src/admin/harness/index.html?kap=<ws url>`, served by the launcher's dev server, not part of a build) against
the browser mock's world behind a fake socket, with a Tauri stand-in that must never be called.

Dialogs over the map: Leaflet's panes, its canvas and controls and the map's own overlays use z-indexes of 400 to 1200.
`.ka-map-root` is a stacking context of its own (`isolation: isolate` in `map/map.css`), so they stay below what a host
puts on the body: the design system's dialogs (`.k-modal-backdrop`, z-index 50: `ConfirmHost`'s confirmations, a host's
own dialogs) and toasts (60). In the launcher the sheet (`.k-sheet`, z-index 3) already held them; a host with nothing
around the pages had dialogs over the map that took no clicks (Kilnwarden 0.1.3, where Leaflet's canvas took them).
Check: `tests/admin-map-dialogs.spec.ts` opens the map's Delete waypoint confirmation over the map, in the launcher and
in the harness, and clicks across it.

### A host's creature browser and map entries (0.2.0-dev.32.17)
Two seams so a host adds its own features to the pages without finding their controls by label (Kilnwarden 0.2.6 did,
with a DOM bridge: KILN-ASK 5). Both are optional; the launcher gives neither, and its pages look as before.

- **`creatureBrowse(ctx: AdminCreatureBrowseContext) => Promise<AdminCreatureBrowseResult | null>`.** Given, every
  creature picker (a spawner's form, Summon now, a raid group's lines, the Spawn page; `pick/CreaturePicker.tsx`) has a
  "Browse" button in its row, after the picker's own "#" (also beside the plain text box where the server has no
  catalog; disabled with the picker). A click calls it with `{current?, byGuid, hasStrength}`: `current` the picker's
  value now (absent when empty), `byGuid` true on the Spawn page (it stores a template GUID; elsewhere a template name or
  variant id), `hasStrength` true where the form has Level, Health and Damage (a spawner, Summon now, a group line, and, since the
  release after 0.2.0-dev.32.27, the Spawn page). The
  answer `{template, guid, level?, health?, damage?}` goes in through the picker's own `onChange` (the template name, or
  the GUID on the Spawn page; where the answer has only the other one, it is looked up in the server's creature
  catalog). On the Spawn page, a `guid` that is a GUID is stored as it is; otherwise `template` (or, where no creature
  has that name, the `guid` text) is looked up as a template name, written exactly so first, then in any case, and is
  used only where that name is one creature's (two creatures of one name: no guess). Only a template GUID is stored. If
  none can be found, the picker keeps its creature and says that the answer has no template id. Where `hasStrength`,
  the answer sets the form's level, health and damage: a number sets it, `null` empties it (the game's own value), an
  absent key leaves it. Kiln puts no ceiling on them (a value that is not a finite number is no value); the form checks
  them when it is saved, as it checks typed ones. `null` (the browser closed) changes nothing; a rejection is an error
  toast. Pure part: `browseAnswer` (`unit/admin-host-seams.test.tsx`).
- **`mapSpotItems(spot: AdminMapSpot) => AdminMapSpotItem[]`.** The host's entries for the Map page's menu of a spot
  (headed "This spot"), after the map's own entries for it and before its first line across; not in a marker's, a
  player's or another menu, and not in the "Pick on the map" dialog. `spot` is `{x, z, ground?}` (world coordinates to a
  tenth of a metre; `ground`, the height there, only where the map's height data has it). It is called when the menu
  opens and again when the exact height comes in, so an entry's `onSelect` that keeps the spot it was made with gets the
  ground too. An entry is `{id, label, icon?, onSelect(spot)}`: `label` the host's own words, `icon` (a React node,
  18 px) before them, `id` its key and its button's `data-host-item`. Choosing it closes the menu, then calls
  `onSelect` with the spot as the menu knows it then. A function that throws, an answer that is not a list, an entry
  without a label or an `onSelect`, an `onSelect` that throws or a promise of it that rejects: logged to the console,
  never thrown into the map (`map/hostSpot.ts`). Return `[]` for a user who may not use them.

Checks: `unit/admin-host-seams.test.tsx`; `tests/admin-host-seams.spec.ts` (the web harness with a host that has both:
Summon now, a raid group's line and the Spawn page take the answer through their own state and send it in their ops; a
failing browser's toast; the map entry's place, its spot and the dialog without it; the launcher without either).

### A strict Content-Security-Policy (0.2.0-dev.31.13)
The pages run under Kilnwarden's header (`default-src 'self'; script-src 'self'; style-src 'self'; font-src 'self';
connect-src 'self'; img-src 'self' data: blob:; ...`, no `'unsafe-inline'`, no `'unsafe-eval'`). What that refuses, and
so what the package never does: a `style="..."` in HTML a module writes (an `innerHTML`, a Leaflet `divIcon`'s or
tooltip's `html`) or sets with `setAttribute("style")`, a `<style>` element, inline script, `eval`. What it allows and the
pages use: React's `style={{...}}` and `element.style` / `style.setProperty` (React writes through the CSSOM, which CSP
does not govern), classes, SVG presentation attributes. The map's player labels set their health bar's `--hp` through
the CSSOM once Leaflet has built the icon (`PlayerIcon` in `map/engine.ts`), as the label rows set `--row`.
Every page has one `h1`: Items and Map, which show no header, have a visually hidden one (`k-sr-only`) with the page's
name, so the launcher looks the same.

The package's CSS carries its fonts as `data:` URLs (a Vite library build inlines assets): a host under `font-src 'self'`
turns them into files when it builds (Kilnwarden's `inlineFonts` plugin does).

Checks: `tests/admin-ui-csp.spec.ts` builds the harness for production (the dev server injects inline scripts and
styles itself), serves it from a fake origin with that exact header, and opens every page the mod vendors (the 13 admin
pages and Configs) over the fake socket: it fails on any CSP violation (the `securitypolicyviolation` events, the
console's CSP messages, page errors) and on a page without exactly one `h1`, and checks the map's health bars have their
width; a second test proves the probe sees an inline style attribute. `unit-tests/admin-ui-package.test.ts` also scans
every module the entry reaches for a style attribute in an HTML string, `setAttribute("style")`, `<style>`, raw HTML
and `eval`.

## Kilnwarden-only features (0.2.0-dev.31.33)
The admin deck-out is for Kilnwarden's panel alone: the ops may live in Kiln.Admin and the pages and
panels in this package, which Kilnwarden vendors, but the Kiln Launcher's own host does not list or show any of them.
The gate is `src/admin/catalog.ts`; nothing else decides it.

- **Which host is it.** `AdminHost.kind` is `"kilnwarden"` for Kilnwarden's panel (its `main.tsx` says so) and absent
  (or `"launcher"`) for the launcher. A host that says nothing is the launcher: the gate is closed by default.
- **What the gate has.** `KILNWARDEN_ONLY_OPS` (op to feature), `KILNWARDEN_ONLY_TOPICS`, `KILNWARDEN_ONLY_PAGES`
  (route segments the launcher neither lists nor routes: `AdminRoutes` mounts a page only where `pageListed(segment)`);
  `hostIsKilnwarden()`, `hostHasFeature(feature)`, `hostAllowsOp(op)`, `hostAllowsTopic(topic)`, and the hook
  `useHostOp(op)`, which is `useHasOp(op)` for an op the host may use (false in the launcher for a Kilnwarden-only op,
  whatever the server serves). A page asks one of these before it shows or calls anything of the deck-out;
  `unit-tests/admin-kilnwarden-only.test.ts` scans the sources so that no file names such an op past the gate, and
  `tests/admin-kilnwarden-only.spec.ts` opens the same server in both hosts.
- **What a role may do.** Kilnwarden's session lists only the ops the user's role may call (its KapPolicy: the lists are a
  moderator's, the changes an admin's). A deck-out page or panel shows itself on its list ops (`NeedsOp` never names a
  change) and shows a change's controls (add, edit, remove, a switch, a launch) only where `useHostOp(<that op>)`, so a
  moderator gets the page read-only, with one line saying so, instead of "needs a newer Kiln.Admin". The Items page's
  Edits and Progression tabs and the Players page's Powers panel are there where the session lists their view op. The
  test above checks both rules on every deck-out page. The tally's Reset is the exception: it is the read op with
  `reset`, so the button is there and Kilnwarden refuses it, naming its permission, for a role without it.
- **Not in this list.** The kw-altars work of 0.2.0-dev.31.32 (the map's Flame Altars, zones placed by a click on the map)
  is a separate request and stays in the launcher too.

What the first part of the deck-out adds (lane B6):

| Where | What | Needs |
|---|---|---|
| Combat page, "Tally" tab (`CombatTally`) | per player since the last reset: damage dealt to creatures and to players, damage taken, kills, player kills, deaths, kills per death; every column sorts; the totals above it; Reset (asks first) starts counting again. Reads `combat_tally` once and follows the `tally` topic | `combat_tally`, topic `tally` |
| Players page, the selected player's "Session" (`players/SessionPanel`) | the server user group (its name where `permissions_get` gives the ids, else the only group with the same rights) and the rights it gives, the Kiln permission groups, the team (colour, leader), the admin powers that are on, and from the host's log how long they have been on, their last seen, time played (Kilnwarden: the last 30 days), joins and first seen | the players op's `userGroupId`, `rights`, `team`, `powers`; `host.usePlayerActivity` |
| Players page, the table | a "Team" column (the team's colour and name) where a player is in a team | the players op's `team` |
| Players page, "Everyone seen" | the players the host's log knows but who are not on now join the list, with joins and time played (`sessions.ts seenRows`) | `host.usePlayerActivity` |
| Players page, the selected player's Powers (lane B5's `PowersPanel`) | God, Stamina, Mana, No fall damage and the Heal aura, each a switch, and Heal now; they end when the player leaves | `powers_get`, `powers_set` |
| Items page, "Edits" and "Progression" (lane B5's `ItemEditsPanel`, `ProgressionRulesPanel`) | the kept item stat edits (pick an item first to fill its name) and the level cap, skill points per level and skill unlock cost | `item_edit_fields`, `item_edits_*`, `progression_rules_*` |
| Map, Live tab and altars (`map/altars.ts` `baseOverlay`, `MapView.tsx`) | a team's colour on its players' dots (and the Live tab's rows), each altar's base with its owner team and protection (box in the team's colour, heavier when protected), named places listed in the Live tab and saved from a spot's menu | `teams_list`, `bases_list`, `places_list`, `places_set`; `players[].team` |
| Spawners, Raids, Teams & PvP, Bases pages (lanes B3 and B4) | routed only where the host lists them (`KILNWARDEN_ONLY_PAGES`) | their own ops |
| (Kilnwarden's overview, not this package) | the "Server stats" card: uptime, Kiln and mod API, game build, players and slots, frame and tick time (p50, p95, max), CPU, memory, GC, entities, the world save and its last save | `server_stats`, topic `metrics` |

`AdminHost.usePlayerActivity()` (a hook; Kilnwarden only) answers `AdminPlayerActivity[]`: per player `steamId`, `name`,
`online`, `joins`, `playedSeconds` and `playedDays` (the window they cover), `sessionSeconds` (while online),
`firstSeen` and `lastSeen` (ISO 8601); `undefined` while loading, `null` where the host has no log or the user may not read
it (the page then shows no log columns). Kilnwarden's comes from its activity log.
