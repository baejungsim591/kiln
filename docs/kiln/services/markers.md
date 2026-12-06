# Kiln.Markers: markers on the map, a compass strip and labels in the world

A mod puts markers by key on three surfaces of a player's screen: the **game's own map** (one of the game's marker icons),
**Kiln's compass strip** at the top of the screen and a **label in the world** (a diamond and a line of text above a
point). A marker can **follow an entity** (a nameplate over a creature, a pin on a moving cart). A **server** mod sends
markers to every player or to one player; a player sees them when their game runs Kiln, also without the server mod.
Markers are **session only**: nothing is saved, a player's own markers end with their world, a server's with its world.

| Layer | File |
|---|---|
| C table | `native/core/abi/services/kiln_markers.h` (`kiln.markers` v1; the internal `kiln.markers.bridge` v1) |
| Native | `native/services/markers/` → `kiln/services/kiln-markers.dll` |
| Managed | `managed/services/Kiln.Markers/` → `kiln/host/Kiln.Markers.dll` (`Markers`, `Markers.Icons`, the built-in receiver) |
| Sample | `mods/samples/MarkersSample` |
| Tests | `native/services/markers/tests/run.sh` (host), `managed/tests/Kiln.Markers.Tests`, lab mods `mods/tests/markers-test` (anchors) and `mods/tests/markers-send-test` (server markers, with `tools/nettest/markerstest.py` as a receiving Kiln peer; its demo mode for real clients is switched on by the control file `kiln/control/markers-send-test.demo`) |
| Evidence | dossier chapter 04 (map lists, the icon catalog, anchors, wire v1); `docs/re/map.md` |

## Using it (a player's own markers)

```csharp
// once the icon catalog is ready (Markers.Icons.IsReady, or Markers.CatalogChanged)
var well = Markers.Icons.Resolve("well_plant");            // an alias, or the canonical key "type:ffe5e444"
var r = Markers.Set(new MarkerSpec("boss_gate", new WorldPosition(3670, 820, 1500), "Raid entrance",
    well.Icon!.Icon, MarkerSurface.Map | MarkerSurface.Compass | MarkerSurface.World, Height: 2));
if (!r.Ok) Log.Warn($"marker: {r.Reason}");

Markers.Remove("boss_gate");   // or Markers.Clear() for all of this mod's markers
```

`Set`, `Remove` and `Clear` are client-side and work on any thread. The key is the marker's id within the mod
(1 to 64 characters of `A-Z a-z 0-9 _ . : -`); setting the same key again updates it, setting an identical value does
nothing (`Affected` 0, no event). A mod's markers are bound to its mod id, so two mods never overwrite each other's keys,
and they go when the mod unloads.

The same marker as JSON (`MarkerSpec.FromJson`, `ToJson`), with the same defaults and units:

```json
{"id":"boss_gate","position":{"x":3670,"y":820,"z":1500},"text":"Raid entrance","icon":"well_plant",
 "surfaces":["map","compass","world"],"follow":null,"height":2,"maxDistance":0,"priority":0,"rgba":4294967295,"mapLabel":"none"}
```

## The surfaces
| Surface | What the player sees | Capability |
|---|---|---|
| `Map` | the icon of a game marker type on the game's world map, among the game's own markers. It follows that icon type's fog, zoom and filter rules. With `MarkerMapLabel.NativeTooltip` the game's own map tooltip shows `Text` when the map's cursor is on the icon ([below](#the-map-tooltip-nativetooltip)); by default (`MarkerMapLabel.None`) the tooltip is the game's own for that icon type and `Text` is drawn on the other surfaces only | `markers.map` |
| `Compass` | a coloured diamond on Kiln's own compass strip at the top of the screen (the full 360 degrees, north straight up when you face north), with the text and the distance in metres. It is Kiln's strip, not the game's compass | `markers.compass` |
| `World` | a coloured diamond and the text over the point (`Height` metres above it), at any distance, through walls (no occlusion) | `markers.world` |

- `Icon` is for the map only; without `Map` it must be `MarkerIcon.None`. `Rgba` (0xRRGGBBAA) colours the compass and
  world glyphs and text, and a custom-pin map icon in the nearest of the game's 8 pin colours
  ([Map colours](#map-colours)); other map icons keep the game's colours.
- Drawn surfaces show only on the play screen (in game, or typing in chat), not in menus or the Kiln menu, and need a
  camera. `MaxDistance` (metres from the camera, 0 = no limit) applies to every surface.
- Each surface has a budget: on the map, as many mod markers as the game's map list has room for after its own markers
  (since 0.2.0-dev.32.12; it was at most 128 per step), 128 world labels and 64 compass entries per frame. When there are
  more, the order is exact: `Priority` (higher first), distance from the camera, the player's own markers before
  received ones, then the mod id, then the key. Markers that do not fit come back by themselves when there is room.
  - **The map's room is the game's.** The game's list holds 1024 rows on the measured builds (sigdb
    `markers/list.capacity`), and the game fills it with its own markers first at every step: a seen mid-game session had
    833 of its own, which left room for 191 mod markers; a new world leaves far more. A marker past the room is not
    shown, with the reason `MapCapacity`. Kiln writes only into that room, after the game's own rows, so the game's own
    markers are never pushed out.
  - **Bounded.** Nothing more is sent over the network: the map shows what the client already holds (its local and
    received markers, Limits below). Kiln writes its rows once per client step into memory the game already has, and
    a step whose map did not change copies no hit list (`kiln.markers.map` keeps the rows and moves only the step).
  - A mod's local markers have no Kiln limit (since 0.2.0-dev.32.24; 128 before), so one mod can fill the whole room
    the game leaves.
- The map icons are the game's 43 marker types that have an icon; 37 of them can be used on the map. The six fast-travel
  types are listed (`Markers.Icons.All`) but refused on the map, so a mod cannot make a fake travel point. Map icons are
  offered only on the game build whose icon catalog Kiln has verified; after a game update `markers.map` stays off until
  Kiln is updated (`CatalogChanged.Reason` says so). Compass and world markers do not need the catalog. The verified
  pairs are build record data (since 0.2.0-dev.32.15; before, a table in `catalog.cpp`): a record's `qualified` entry
  `markers.map_pair` lists `"<client exe sha256>/<catalog sha256>"` values, a client's itself, a server's every client
  build it pairs with ([sigport.md "Qualified on this build"](../sigport.md#qualified-on-this-build)). A game update is
  record entries (`native/services/markers/tests/catalog_offline.cpp` reads the new client's catalog and prints the
  `build_record.py qualify` lines), no code change. Verified pairs:
  server 26430253 with client 26430625, and server 27054986 with client 27054636 or its hotfix 27063612 (game update
  2026-12-01; the same 43 marker types, the same catalog), and server hotfix 27094742 (2026-12-03, game data
  byte-identical to 27054986's) with the same two clients; client hotfix 27093864 (2026-12-03, its icon registry and
  textures byte-identical to 27063612's) with either server.
- The game rebuilds its map list at every client step, once per frame; Kiln writes its map icons back after each one,
  so they stay on the map at any frame rate (sigdb feature `markers.client_map_steps`, GitHub #159). What it writes back
  is the last client Post's icons: a marker that moves or is removed changes on the map at the next Post (60 Hz), as on
  the compass and in the world. On a game build where that feature does not resolve they are written at the client's
  60 Hz steps only and can flicker above 60 fps; kiln.log says so once at start. docs/re/map.md, "The list in a frame".
- A dedicated server has no marker icons of its own: it takes the catalog from the first player whose Kiln sends the
  verified catalog of this game build. Until then `Markers.Icons.IsReady` is false and a server `Send` with the map
  surface is refused with `CatalogNotReady`; wait for `Markers.CatalogChanged`. Compass and world markers can be sent at once.

## World label styles and the diamond

Since 0.2.0-dev.32.2, `MarkerSpec.TextStyle` selects a game's named text appearance for the **World** surface, and
`MarkerSpec.ShowIcon` controls its diamond. Both are optional: `MarkerTextStyle.None` and `ShowIcon = true` keep the default
coloured, outlined 14-pixel label and diamond (scaled by Kiln's UI scale). Map icons and the compass strip are unchanged.

```csharp
var name = new MarkerSpec("player_name", new WorldPosition(3670, 820, 1500), "Traveller", MarkerIcon.None,
    MarkerSurface.World, Height: 2)
{
    TextStyle = MarkerTextStyle.PlayerName, // the game's hud.playerName look
    ShowIcon = false,
};
Markers.Set(name); // or Markers.Send(EntityId.None, name) from a server mod
```

`MarkerTextStyle` has the same nine values as the render styles: `None` (0), `PlayerName` (1), `MapPlayerName` (2),
`MapLabel` (3), `PlaceName` (4), `BossName` (5), `Title` (6), `Notice` (7), and `Hint` (8). It is part of Kiln.Markers;
no Kiln.Ui reference is needed. A non-None style supplies its own game font, default size, colour and effects (rather
than the label's `Rgba`). Text remains centred, 24 Kiln-scaled pixels above the projected point. The style's own size
scales with the viewport, not Kiln's UI scale; see [game text styles](../render.md#game-text-styles).

JSON uses camelCase names, for example:

```json
{"id":"player_name","position":{"x":3670,"y":820,"z":1500},"text":"Traveller","surfaces":["world"],
 "textStyle":"playerName","showIcon":false}
```

Absent `textStyle` and `showIcon` use the same defaults as C#. `markers.text_styles` is available on a client when world
labels can be drawn and the native render table has its styled-text tail. Without that tail, the label uses the old
plain drawing call (the icon option still applies). An unreadable game style uses the render service's own plain fallback.

A server selects the record schema **per peer**: clients before 0.2.0-dev.32.23 announce handshake property `markersSchema: "2"` and receive
schema 2 records (the schema 1 record plus `u32 text_style` and `u8 show_icon`). A client without this Kiln receives
byte-compatible schema 1 messages and shows the **old look**, including the diamond. New clients read all three schemas;
hosted/local clients use schema 3 for their marker link. Flags stay zero. Native `KilnMarkerSpec` and bridge peer structs
have independently size-checked tails: an old producer defaults to style None and a visible icon, and an old consumer
ignores the extra fields.

## The map tooltip (NativeTooltip)

```csharp
var chest = Markers.Icons.Resolve("icon_chest");
var r = Markers.Set(new MarkerSpec("chest3", new WorldPosition(7460.2, 975.6, 4736.3), "Golden chest 3", chest.Icon!.Icon,
    MarkerSurface.Map, MapLabel: MarkerMapLabel.NativeTooltip));
// KilnUnavailableException naming markers.map_text where it is off: set the marker with MarkerMapLabel.None instead
```

- **What the player sees.** When the map's cursor is on the marker's icon, the game's own tooltip shows `Text` as its
  title, in the game's font and style, the way it shows a place's name. With `MarkerMapLabel.None` (the default) the
  tooltip is the game's own for that icon type: "Custom marker" for the custom-pin types (`icon_chest` and the other
  `icon_*` pins), the type's name or no tooltip for the others.
- **When it works.** `markers.map_text` is on: on a game client whose `markers.map` is on, on a game build whose map tooltip
  Kiln has checked (sigdb feature `markers.map_tooltip_text`; Steam build 26430625 has it). Where it is off, `Set` throws
  `KilnUnavailableException` naming `markers.map_text` (nothing is drawn partly) and kiln.log says once why. A mod that
  wants to work everywhere checks the row or catches the exception and sets the marker with `MarkerMapLabel.None`.
- **How the game shows the text.** As a name another player typed: the game's own text filter applies when the game has
  one, and markup shows as typed (the game escapes `<` and `\`). The text rule is Kiln's: at most 128 bytes of UTF-8 on
  one line. Chinese, Japanese and Korean text is drawn with the game's own fonts (its default font group carries Noto
  Serif SC and KR), not with Kiln's overlay fonts.
- **Two icon types name themselves.** On `tower_locked` (Ancient Spire) the tooltip's title stays "Ancient Spire" and the
  text is the line under it; on `playerwatersource` (Water Source) the tooltip always says "Water Source" and the text is
  not shown. Pick another icon for a named marker.
- **Changes.** A new `Text`, a move and a removal show at the next client step (60 Hz), together with the icon. The game's
  own markers and the player's own pins keep their names: Kiln writes the text only into its own rows of the map list.
- **Known issue: a changed icon.** The game's map keeps each of its marker slots' icons until the number of markers
  changes or the map's filter is used. A marker set again with another `Icon` (or one marker replaced by another in the
  same step) while the number of map markers stays the same can keep the old icon on an open map until then; its text and
  position follow at once. Kiln keeps its markers in the same slots while the camera or a followed marker moves.
- **Server markers.** `Markers.Send` takes `MarkerMapLabel.NativeTooltip`. A player whose Kiln shows the tooltip (their
  client's `markers.map_text` on, with this version or later) gets the marker; any other player is refused for it
  (`RequiresClient`, counted in `Refused`) and sees nothing of it. Send that player the same key with
  `MarkerMapLabel.None` (`Markers.Send(player, ...)`) for the marker without the tooltip. A dedicated server's own
  `markers.map_text` row is `WrongSide`, as `markers.map`: the server has no map, its players do.
- How it works: kiln.markers fills the text field of its own entries in the game's map list, the field the game fills
  for a named object; the game's name for a map entry takes that field first ([docs/re/map.md](../../re/map.md), "The
  tooltip's name"). Kiln calls and hooks nothing of the game's UI for it.

## Map colours

```csharp
var chest = Markers.Icons.Resolve("icon_chest");
Markers.Set(new MarkerSpec("chest4", new WorldPosition(7460.2, 975.6, 4736.3), "Golden chest 4", chest.Icon!.Icon,
    MarkerSurface.Map | MarkerSurface.Compass, Rgba: 0x9A732BFF));  // a gold pin on the map, a gold diamond on the compass
```

- **What the player sees.** The game's custom-pin icons (`icon_chest`, `icon_combat` and the other `icon_*` pins: the
  types whose `MarkerIconInfo.Flags` has 16) are drawn on a coloured marker, the way the player's own pins are. A Map
  marker with such an icon takes the game's colour nearest to its `Rgba`; the default `Rgba` (white) gives the white pin
  of before. Every other icon type is drawn in its own colours whatever `Rgba` says: the game reads the colour for its
  custom-pin types only.
- **The 8 colours**, as the game draws them, in the order of its colour picker. The marker is drawn in the base colour,
  the icon on it in the icon colour (the game chooses that one). Set `Rgba` to a value of the last column to get that
  colour exactly:

  | Looks | Game's name | Base | Icon | `Rgba` |
  |---|---|---|---|---|
  | white | White | `#E7E7E7` | `#444444` | `0xE7E7E7FF` |
  | green | Green | `#8EAF7F` | `#2F4B24` | `0x8EAF7FFF` |
  | pink | Red | `#F2C4C4` | `#532828` | `0xF2C4C4FF` |
  | lavender | Blue | `#C6CAF5` | `#222543` | `0xC6CAF5FF` |
  | gold | Yellow | `#9A732B` | `#F7E1C8` | `0x9A732BFF` |
  | purple | Purple | `#6E4B86` | `#DCC7E2` | `0x6E4B86FF` |
  | teal | Turquoise | `#4B8683` | `#BDF2EF` | `0x4B8683FF` |
  | grey | Black | `#57575B` | `#C3C3CA` | `0x57575BFF` |

- **Any other colour** becomes the nearest of the 8 by how it looks: the smallest distance in CIELAB (CIE76, sRGB with
  the D65 white); alpha is ignored, a tie takes the earlier row. The nearest by look is not the nearest by name: the game's
  "Red" is a pale pink and its "Blue" a pale lavender, so **a red gives gold**: pure red (`0xFF0000FF`), dark red,
  crimson, orange and brown all give gold, and pure blue (`0x0000FFFF`), navy, royal blue and hot pink give purple. Only
  pale pinks and blues give pink and lavender (pink `0xFFC0CBFF`, sky blue `0x87CEEBFF`), and the palest colours give
  white (light blue `0xADD8E6FF`). Teal and grey give the colour of that name. When the colour matters, set a value from
  the table. The compass and the world label keep the exact `Rgba`.
- **One `Rgba` for every surface.** A marker that already set `Rgba` for its compass glyph or world label and has a
  custom-pin map icon shows that pin in the nearest colour too (since 0.2.0-dev.31.32). For a coloured compass glyph over a
  white map pin, use two markers: one with `MarkerSurface.Map` and the default `Rgba`, one with the other surfaces.
- **When it works.** `markers.map_color` is on: on a game client whose `markers.map` is on, on a game build whose pin
  colours Kiln has checked (sigdb feature `markers.map_pin_color`; Steam build 26430625 has it). It never refuses: where it
  is off, map pins stay white, `Rgba` still colours the compass and the world, and kiln.log says once why.
- **Changes.** A new `Rgba` shows on the map at the next client step (60 Hz). The game's icon-type caveat applies (the
  known issue under [The map tooltip](#the-map-tooltip-nativetooltip)): a slot keeps the icon type it had when the
  map last counted its markers, so a marker set again from another icon type to a custom-pin type can show without its
  colour until then; a new colour on the same icon type shows at once.
- **Server markers.** `Markers.Send` already carries `Rgba`; nothing changes on the wire. Each player's own Kiln picks
  the colour (their client's `markers.map_color`); a player whose Kiln is older sees the white pin of before. A dedicated
  server's own `markers.map_color` row is `WrongSide`, as `markers.map`.
- How it works: kiln.markers writes the colour byte of its own entries in the game's map list, the byte the game fills
  for the player's own pins; the game's draw of a custom-pin type looks it up in its colour table
  ([docs/re/map.md](../../re/map.md), "The pin colour"). The game's own markers and the player's pins keep their colours.
  Kiln calls and hooks nothing of the game's UI for it.

## The player's map Remove (PlayerDeleted)
Since 0.2.0-dev.32.16 (GitHub issue 163).

```csharp
Markers.Changed += e =>
{
    if (e.Cause != "PlayerDeleted" || e.Owner != Context.Info.Id) return;
    // e.Kind is Removed, e.Id the marker, e.Recipient the player who removed it. Nothing re-adds it: the mod decides.
    Log.Info($"{e.Id} removed on the map by player {e.Recipient}");
};
if (!Markers.MapDeleteAvailable) Log.Info(Markers.MapDeleteUnavailableReason);  // the map's Remove is not seen here
```

- **What the player sees.** The game's map offers **Remove** in its menu for a marker whose icon is a custom-pin type
  (`icon_chest`, `icon_combat` and the other `icon_*` pins: the game's own rule, the same icons as
  [Map colours](#map-colours)). On a Kiln marker it removes that marker from the map at once, and nothing else: the
  player's own pins are not touched. Through 0.2.0-dev.32.15 the marker came back at the next step, and the game removed
  the player's own pin in its first slot instead (when there was one): Kiln's rows carry no pin handle, so the game took 0.
- **What the mod gets.** `Markers.Changed` raises a `Removed` change with `Cause` `"PlayerDeleted"` and `Recipient` the
  player who removed it (on a client: the local player), at the next step. The marker is gone from the store: `Set` with
  that id again is an `Added` change and shows it again. Kiln never re-adds it by itself; whether the mod sets it again,
  remembers the delete or does nothing is the mod's choice.
- **Server markers.** A player's Remove of a marker a server mod sent removes it for that player alone. The server mod
  gets the `Removed` change (`Cause` `"PlayerDeleted"`, `Audience` the server's per-player layer, `Recipient` that
  player), and the player's client mods get a `Removed` change of the received marker with the same cause. The server
  keeps it hidden for that player, as `SuppressSent(player, key)` would: a broadcast
  `Send` of that key does not bring it back for them; `Send(player, ...)`, `Unsend(player, key)` (back to the broadcast
  value) or `ClearSent(player)` does, as does the player leaving and joining again. The player is the one the server's
  marker link belongs to, never a name in the message; a delete of a marker the player no longer has is ignored. A
  delete only makes that player's view smaller, so no count limit refuses it (since 0.2.0-dev.32.24; before, 128 sent
  markers per mod across all players and 1024 in all did); when the mod's change queue for the step is full the server
  refuses it: the marker is shown again and kiln.log says why.
- **When it works.** `markers.map_delete` is on: on a game client whose `markers.map` is on, on a game build whose map
  Remove Kiln has checked (sigdb feature `markers.map_delete`; client builds 26430625, 27054636, 27063612 and 27093864).
  On a dedicated server it says whether the server takes its players' deletes (`markers.send`); a hosting client's row
  is its own map's, and its server takes its players' deletes while `markers.send` is on.
  Where it is off on a client the game's Remove runs as before (the marker comes back at the next step, and the game
  removes the player's own pin in its first slot when there is one) and kiln.log says once why: a custom-pin icon is the
  mod's choice there (another icon type gets no Remove). A received marker whose server's Kiln is older than 0.2.0-dev.32.16 stays on the map: the Remove does nothing
  to it (kiln.log says so once), since that server would send it again.
- **Not covered.** Other icon types get no Remove in the game's menu, so they cannot be removed this way. Removing a
  marker by other means (a mod's own menu entry, `Kiln.Map`'s popup) is the mod's: `Remove` or `SuppressSent`.
- How it works: kiln.markers reads the game's Remove where it takes the pin handle of the map entry it removes
  ([docs/re/map.md](../../re/map.md), "The game's delete of a custom pin"). For an entry that is one of Kiln's rows it
  queues nothing for the game (it continues on the game's own path for "no command"), takes the row off the map list and
  removes the marker at the next client step; every other entry runs the game's code unchanged. A received marker's delete
  goes to the server over Kiln's marker link (message MAP_DELETE, capability bit 32).

## Visibility events
`Markers.Changed` reports every accepted change of a marker's value (Added, Updated, Removed, Cleared), at the next step
of its world; its `Cause` says why (`Api`, `OwnerRetired`, `WorldStopped`, `PeerLeft`, `Snapshot`, `LinkStale`, and since
0.2.0-dev.32.16 `PlayerDeleted`: [the player's map Remove](#the-players-map-remove-playerdeleted)). `Markers.VisibilityChanged` reports what each marker gets on screen: per surface `Ready` or the reason it is
not shown (`MapCapacity`, `SurfaceBudget`, `CameraUnavailable`, `BehindCamera`, `OutOfRange`, `FollowMissing`,
`AnchorEnded`, `SourceStale`, `InvalidPosition`, `CapabilityOff`, `WorldInactive`), once when a marker is first
evaluated (`Initial`), then only when that changes, and a last time (`Removed`) when it goes. This is admission, not
pixels: a map marker is "Ready" while the map is closed too.

## Following an entity
```csharp
var a = await Markers.CaptureAnchorAsync(creature);         // a lease on this incarnation of the entity
if (a.Ok) Markers.Set(new MarkerSpec("pet", default, "Rex", MarkerIcon.None, MarkerSurface.World, Follow: a.Anchor, Height: 2.2f));
a.Anchor?.Dispose();                                         // the stored marker keeps its own reference

await Markers.SetNameplate("pet", creature, "Rex");          // the same in one call: a world label that follows
```
An anchor follows one incarnation of an entity. When the entity is destroyed, unloaded or its id is reused, the marker
stays but is hidden with `AnchorEnded` and never jumps to whatever gets that id next; capture again and `Set` to follow
the new one. A moment without a position (`FollowMissing`) recovers by itself. A server mod uses
`Markers.CaptureServerAnchor` on the tick thread for markers it sends; the server sends the positions, so a player sees the
marker move even where their game does not have the entity.

## Server markers
```csharp
Markers.Send(EntityId.None, spec);      // every player, also those who join later in this session
Markers.Send(player, other);            // one player: replaces the broadcast value of that key for them
Markers.SuppressSent(player, "k");      // hide a broadcast marker for one player
Markers.Unsend(player, "k");            // remove that player's override: they see the broadcast value again
Markers.ClearSent(player);              // all of this mod's markers for that player; ClearSent() all of them
```
Server sends are `[ServerOnly, TickThreadOnly]`. The result says what happened per player: `Committed` (the server
stored it), `Queued` (players with Kiln whose update is on its way) and `Refused` (connected players who cannot take
it: no Kiln, a surface they do not have, their handshake still running). `Ok` is true only when nobody was refused;
a refusal is not a rollback, and the marker reaches a player as soon as they can take it. A
`MarkerMapLabel.NativeTooltip` marker goes only to the players whose Kiln shows the game's map tooltip
([above](#the-map-tooltip-nativetooltip)). Players **without Kiln get nothing** (no packet is sent to them) and are counted
as refused. Received markers are the player's to see, not the server's to read back: no visibility comes back to the
server.

On a dedicated server or a world another player hosts, through 0.2.0-dev.31.11 no joined player's link came up:
the game's transport pads every payload with zeros to a multiple of 4 bytes, and both ends refused the padded messages
("a bad marker message from peer 0x…: the message has bytes after its end", every 5 s, while the client kept saying
HELLO). Since 0.2.0-dev.31.12 both ends take up to 3 zero bytes after a message when its length is a multiple of 4,
and nothing else. Both ends need 0.2.0-dev.31.12: an older client still refuses a newer server's padded messages.
Since 0.2.0-dev.31.13 a client whose HELLO gets no answer (such an older server, or a server whose world is gone while
the connection lingers) says HELLO once a second five times, then after 5, 10, 20 and 40 s, then once a minute; a new
connection, client world or lapsed lease starts over at once a second.

## Limits
**No limit on a game's own markers** (since 0.2.0-dev.32.24, kiln#142: before, 128 local markers per mod, 512 in all and
1024 with received ones). **No limit on how many a server holds** (since 0.2.0-dev.32.24; 1024 definitions before).

What one player's game can be sent stays what the marker link (`kiln:markers` v1) carries and what Kiln's receivers
check a server against: **128 per mod per player, 512 per player in total (limits of the marker link)**. A snapshot holds
512 records and a receiver refuses more than 128 records of one mod, so each player's view (the broadcast with that
player's own markers over it) holds at most 128 of one mod and 512 in all; a client keeps 512 received markers. Since
0.2.0-dev.32.24 the 128 is per player: a mod may send 128 to each player (before, 128 across all players and the
broadcast). The broadcast counts for every player, also those who join later, so it holds at most 128 per mod and 512 in
all; a new broadcast marker that would take any connected player over a limit is refused. A per-player `Send` over a
limit is refused for that player only; other players are not affected. An override of a broadcast marker takes no
extra room, and a `SuppressSent` (or a player's map delete) frees one. `Unsend(player, key)` of a suppression and
`ClearSent(player)` bring broadcast markers back, so they are refused when that player would pass a limit. Raising
these needs a new version of the link, not a setting. A call over one is refused with `Full`; nothing is evicted.

Other limits (Kiln's own, unchanged): 64 changes per mod (256 in all) between two client steps (the 65th is `Full`:
spread big loads over steps), 4 MiB of marker text per process and 256 KiB of new text per mod (kept until the game
exits; the same text again costs nothing), 64 mod ids per process. Following: 128 anchor leases per mod, 256 per world,
512 in all, 1024 watched entities; 128 local markers of a client may follow an entity; 64 waiting `CaptureAnchorAsync`
calls per mod (256 in all). Received markers may add at most 1 MiB of new text per link to a server (256 KiB per server
mod); a label whose text keeps changing (a countdown) uses this up, after which that one marker keeps its last text until
the player's next link (a rejoin, another server), while other markers and mods keep updating. A server keeps at most 64
followed markers per player and talks to at most 32 marker peers.

## Threads and errors
`Set`, `Remove`, `Clear`, `Icons` and the events' add/remove work on any thread; events arrive at their world's step
(when a world stops, its last events arrive on the stopping thread: do not call game code then). `CaptureAnchorAsync`
completes on the client's step; `CaptureServerAnchor` and the server sends are tick-thread only. Results follow Kiln's
one rule: a refusal by the current state is `Ok = false` with a reason (`NotFound`, `Full`, `NotReady`,
`CatalogNotReady`, `RequiresClient`, `Partial`), a bad argument throws `ArgumentException`, a capability that is off
throws `KilnUnavailableException` naming it. A spec that asks for a surface whose capability is off is refused whole:
nothing is drawn partly.

## Capabilities
| Row | What it says |
|---|---|
| `kiln.markers` | the table is here |
| `markers.local` | a client's own markers (needs `world.lifecycle`) |
| `markers.catalog` | the icon catalog (`Markers.Icons`); `IsReady` is its warm-up |
| `markers.map` | native map icons: the map list's guards resolved (`markers.client_map`) and the catalog verified for this game build; with `markers.client_map_steps` (not a row of its own) they are written again after every client step |
| `markers.compass`, `markers.world` | the drawn surfaces: kiln.render's camera and kiln.ui's frame and screen state |
| `markers.nameplates` | `markers.world` and `markers.anchors.client` |
| `markers.anchors.client`, `markers.anchors.server` | following an entity of that world |
| `markers.send` | server markers and the built-in receiver's link |
| `markers.map_text` | the game's own map tooltip shows a marker's `Text` (`MarkerMapLabel.NativeTooltip`): `markers.map` and the game build's tooltip check (sigdb `markers.map_tooltip_text`); `WrongSide` on a dedicated server, which sends such markers through `markers.send` |
| `markers.map_color` | a custom-pin map icon takes the nearest of the game's 8 pin colours to `Rgba` ([Map colours](#map-colours)): `markers.map` and the game build's pin colour check (sigdb `markers.map_pin_color`); never refuses (off: white pins); `WrongSide` on a dedicated server |
| `markers.map_delete` | since 0.2.0-dev.32.16: the game's map Remove on a Kiln marker with a custom-pin icon removes it and raises `PlayerDeleted` ([above](#the-players-map-remove-playerdeleted)): on a client `markers.map` and the game build's Remove check (sigdb `markers.map_delete`); on a dedicated server, `markers.send` (its players' deletes of sent markers); guarded by `MapDeleteAvailable` / `MapDeleteUnavailableReason` |
| `markers.game_rows` | since 0.2.0-dev.32.13: the game's own map rows with per-build visibility translation (`Kiln.Map`'s `MapGameMarkers`, [map.md](map.md#the-games-own-markers-mapgamemarkers)): `markers.client_map` and the step link; `WrongSide` on a dedicated server |
| `markers.game_rules` | since 0.2.0-dev.32.13: nonempty `MapGameMarkers.SetRules`, guarded by `RulesAvailable` / `RulesUnavailableReason`; needs the shared `map.markers.refresh` bridge and atomic owner retirement, else Retype/Hide/Show refuse |
| `markers.game_visibility` | since 0.2.0-dev.32.13: qualified per-build `Hidden`/`Hint`/`Visible`/`Completed` translation, never public ordinals written into game memory |
| `markers.game_hidden` | since 0.2.0-dev.32.13: `MapGameMarkerRule.Show` lists the game's hidden markers (sigdb's measured builds; kiln-markers reports it off where it cannot use it) |

## What it cannot do (v1)
- Save markers, or read or write the player's own map pins. Markers are session only; a restart starts empty and a server
  mod repopulates its markers itself.
- Show markers to players without Kiln. (A server can place one of the game's own marker templates as an entity with
  `Spawn.Entity`; vanilla players see that template's stock icon on their map: an advanced route, see chapter 04 §8.1.)
- A tooltip line of a mod's own under the title, names for the game's own markers or the player's pins, the game's own
  compass, dungeon maps, renaming bosses or NPCs. (Since 0.2.0-dev.32.13 `Kiln.Map` hides, re-types and shows the game's
  own map markers, `MapGameMarkers`, and reads the explored map, `MapFog`: see [map.md](map.md).)
- Game art on the compass or world labels (a diamond and text only).
- A map colour outside the game's 8 pin colours, or a colour on map icons other than the custom-pin types.

## Game tests
Real-game checks for the owner's pass (machines L and W): `out/04-markers/CLIENT-CHECKS.md` of the dev.31 wave, and the
`[ClientCheck]` fixtures in `mods/tests/client-pass/Dev31Markers.cs`. Until they pass, these rows are on but unconfirmed.

## Marker appearance (0.2.0-dev.32.23)

The optional native tail adds `KilnMarkersApi.set_local_ex` (offset 144) and `send_ex` (152). Check the table size
(at least 160) and function pointer. `KilnMarkerSpecEx` (128 bytes) embeds the unchanged 104-byte `KilnMarkerSpec`;
set `base.size` to 128. Both operations are atomic and retain the existing owner, thread, capability and result rules.
No new registration or count limits are introduced. Invalid flags, a shape outside 0..3, nonzero reserved, or a BAR
value not finite in [0,1] return `INVALID_ARGUMENT` without changing a record.

`appearance` selects DISTANCE (1), BAR (2), SHAPE (4) and MINIMAP metadata (8). World labels draw the distance on a
separate line (camera to marker point), a 56×6 scaled-pixel graphical bar, and a diamond/circle/square/no glyph (shape
0..3). `image` borrows a `kiln.ui.image_load` handle and draws it as the local world's glyph; keep the image alive until
the marker is removed. The map still uses its game catalog icon and the compass retains its strip presentation.
MINIMAP metadata is retained, not drawn: the service does not supply a built-in minimap.

Server `send_ex` requires `image == 0`: process-local image handles never go on the wire. Handshake property
`markersSchema: "3"` negotiates schema 3 (schema 2 plus `u32 appearance`, `f32 bar`, `u32 shape`); older peers still get
their byte-compatible schema 1/2 presentation. The built-in receiver copies the new fields into the same local render
store. C# adds the thin `MarkerSpec.ShowDistance`, `Bar` and `Shape` properties (`MarkerShape`, mod API 0.2.47).
The managed image-object counterpart needs Kiln.Ui integration and is follow-up; native images work now.

Host evidence: `appearance_test`, `world_label.picture_distance_and_graphical_bar`, `wire.appearance_schema_3`,
`link.appearance_schema_3_snapshot_delta_and_old_peer`, and EMF's `markers_test` and `glue_test` image-cache checks.
No client rendering or joined-player test has run in this lane.
