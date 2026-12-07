# kiln.map / Kiln.Map: the world map's view, clicks, menu entries and map actions

Since dev.32 (mod API 0.2.29; GitHub issue 154). A mod reacts to the game's world map on a client: it reads the map's
view (open or not, centre, zoom, screen-to-world and back), gets every click on the map with the world position and the
Kiln marker under the cursor, adds entries to Kiln's menu at a right-click, and runs the server half of an entry as a
**map action** with a permission check it chooses. Kiln carries the request, the sender's identity and the answer; no
mod writes networking for it. Kiln provides the framework for map mods: players see nothing new until they run a mod that uses it. Evidence for the game's side: [docs/re/map.md](../../re/map.md) section 8.

| Part | Where | What |
|---|---|---|
| `kiln.map.actions` v1 | kiln-core (`kiln_map_actions.h`, `src/services/map_actions.cpp`) | owner-scoped server declarations, snapshots and guarded dispatch; no registration-count limit |
| `kiln.map` v1 | the core (`native/core/abi/services/kiln_map.h`, `src/services/ui_map.cpp`) | the view of each UI frame, read only |
| `kiln.map` v2 | the same table's tail (since 0.2.0-dev.32.11, GitHub issue 178) | the map's screen state; close, open, the menu's tab |
| `kiln.map` v3 | the same table's tail (since 0.2.0-dev.32.13, lane gel-native-map) | the explored map (fog of war): read, reveal, discovery range; the map's zoom steps |
| `kiln.map` v4 | the same table's tail (kiln#184, since 0.2.0-dev.32.25; `src/services/ui_map_layers*.cpp`) | map layers: a mod's tiles drawn inside the game's map, under its icons, below or above the fog |
| `kiln.markers.map` v1 | kiln-markers.dll (`kiln_markers_map.h`) | the Kiln markers a client step put on the map (for the hit test) |
| `kiln.markers.map` v3 | appended `game_rows_detail` (upcoming native API) | the same game rows with entity identity and never-empty display names; v1/v2 prefixes unchanged |
| `kiln.markers.map` v2 | the same table's tail (since 0.2.0-dev.32.13) | rules on the game's own map markers (hide, show hidden, re-type) and their rows |
| `Kiln.Map` | `managed/services/Kiln.Map` | `Map`, `MapView`, `MapClick`, `MapMenu`, `MapActions`, `MapPermission`, the map control (`Map.State`, `Map.Close`, ...), `MapFog`, `Map.SetZoomSteps`, `MapGameMarkers`, map layers (`Map.AddLayer`, `MapLayer`) |

The explored map, the zoom steps and the game's own markers (since 0.2.0-dev.32.13) are guided by **Worst Map** by
GreeneyeDS (`worst-map-mod-enshrouded`, MIT): its fog reader and reveal, its discovery range, its sliding zoom window, its
Map Key filters and its hidden-marker patch showed how the game does each thing. Kiln's APIs are mechanisms a mod drives,
not a port of Worst Map's features, and every game address and offset is a sigdb name measured per game build
(`sigdb/symbols/client.d/map-native.json`), not a value compiled in. Credit: [CREDITS.md](../../../CREDITS.md).

## The view (`Map.View`)

`Map.IsOpen` and `Map.View` (any thread): the M screen or the in-game menu's map tab, as the last UI frame drew it. A view
is a value in the game window's client pixels:

- `WorldRect`: the whole world on the screen (x east from its left edge, z north from its bottom edge); `Visible`: where
  the map shows (the game's `MapCenteringFrame`; `HasVisibleFrame` false where the build gave none).
- `Zoom` (the game's UI units per metre), `PixelsPerMetre`, `MetresPerPixel`, `Center`, `WorldWidth`, `WorldDepth`.
- `ScreenToWorld`, `TryScreenToWorld` (false off the visible map), `WorldToScreen`, `IsOnMap`, `IsVisible`,
  `MetresToPixels`, and `GameCursor` (the world point the game keeps under its own mouse cursor).

Positions from the map have height 0: the map is a view from above, and a client knows no height for a far spot.

## Clicks (`Map.Clicked`)

Every press of any mouse button (left, right, middle, the two side buttons) on the visible map, with the modifiers held,
the world position, the Kiln marker under the cursor (`MapMarkerRef`: its `Id`, its owning mod, local or received, its
icon and position) and the view at the time. The event runs on the game's main thread before the client world's next
step, never inside the game's input handler. The game gets the click too, except a right-click Kiln kept from it because
a mod cancelled or moved the game's map menu (`MapClick.ReachedGame`, below); `MapClick.OpenedMenu` says Kiln's menu
took it.

A marker is under the cursor within 14 of the game's UI units of its point (about half a map icon); the nearest wins.
`MapClick.Marker` is a Kiln marker only (`MapMarkerKind.Kiln`); a followed marker is hit where the map drew it. The
game's own marker under the cursor at the press is `click.View.GameMarker` (below).

## The game's marker under the cursor (`MapView.GameMarker`, since 0.2.0-dev.32.12)

`MapView.GameMarker` is the game's own map marker its hover card names in that frame (its pins, points of interest,
quest and hint markers, fast-travel points and the rest of its map list), or null: no marker under the cursor, a Kiln
marker there (that one is `MapClick.Marker`), or not read here. A `MapGameMarker` is a value:

- `Position`: where the game keeps the marker, metres, **with its height** (`Height`: y, or null where the game keeps 0);
  a mod can land a player on a pin's own height instead of looking for the ground.
- `Icon`: its marker type, the same ids as `Markers.Icons`. `MarkerId`: the game's id for it (equal ids are the same
  marker; nothing more). `NameTag`: the game's text tag of its name, 0 for none.
- `DisplayName` (never null or empty): the game's own text of `NameTag` in the game's language
  (`DisplayNameSource.Game`), else made from the icon's catalog alias ("Well Plant", `Derived`), else "Map marker".

```csharp
Map.Clicked += click =>
{
    if (click.Button == MapButton.Left && click.Mods.HasFlag(KeyMods.Alt) && click.View.GameMarker is { } pin)
        Log.Info($"{pin.DisplayName} at {pin.Position} (height {pin.Height?.ToString() ?? "unknown"})");
};
```

`Map.GameMarkersAvailable` (any thread) says the game's markers are read here, and `Map.GameMarkersUnavailableReason`
why not ("" when they are): a dedicated server, another game build (sigdb feature `map.hover`, qualified for clients
26430625, 27054636, 27063612 and 27093864; static only), a kiln-core older than 0.2.0-dev.32.12, or the map's hooks are not in yet
(the first UI frame after the first use of `Map`).

How: in each UI frame the game's map hit-tests its markers under the mouse cursor and keeps the nearest as the map
screen's hover entry; its hover card names that entry. At the hover-card function's entry, kiln.map copies the entry's
32.32 fixed-point position, type, marker id and name tag through fault-safe reads. Only those copied numbers survive
until the frame is published; no game pointer is retained, and a changed client session discards the hover. Kiln's own
markers are anonymous rows in the same game list: only an entry with zero marker id and name tag, a Kiln row's icon and
within a 0.5 m radius of that row in x/z is deduplicated. An anonymous game marker in that radius cannot be distinguished
by this heuristic. Read only: nothing of the game's markers is shown, hidden, retyped or filtered. A
controller-driven map has no mouse cursor and no hover card. The game's side: [docs/re/map.md](../../re/map.md) "The
marker under the cursor". The knowledge is the same GreeneyeDS's The Worst Map Mod uses (MIT): its `MapHoveredIcon`
export reads the game's hovered marker's position with height; Kiln reads the game's own field per build from sigdb.

## Kiln's map menu (`MapMenu`)

```csharp
MapMenuRegistration[] entries =
[
    MapMenu.Add(new MapMenuEntry("Teleport here") { Scope = MapScope.Ground, Action = "teleport-here" }),
    MapMenu.Add(new MapMenuEntry("Remove base") { Scope = MapScope.OwnMarkers("base:"), Action = "remove-base" }),
    MapMenu.AddProvider(MapScope.AnyMarker, click => [new MapMenuEntry($"Inspect {click.Marker!.Id}", c => Inspect(c))]),
];
foreach (var r in entries) if (!r.Ok) Log.Warn($"map menu: {r.Reason}");   // no game client here, or kiln.map is off
```

- An entry has a label (or a `LabelKey` of the mod's locale files), a `Group` (default: the mod's name) and an `Order`,
  a `State` (shown, hidden, or disabled with a reason shown as its tooltip), `Children` (a submenu, any depth),
  `OnSelect`, and an optional `Action` of the same mod with an `Argument` and an `OnResult`.
- Scopes: `Anywhere`, `Ground` (no marker), `AnyMarker`, `OwnMarkers(idPrefix)`, `MarkersOf(modId, idPrefix)`,
  `MarkerIcon(icon)`. A provider is called per click in its scope and returns the entries for that spot; its entries are
  filtered by their own scope too.
- Entries of several mods coexist: groups in the order of their first registration, entries by `Order` then
  registration. A provider or state callback that throws is logged under its mod and left out; five in a row remove it.
  Nothing a mod does breaks the menu or the other mods' entries.
- **The right-click is the game's unless a mod opts in:** a plain right-click on the map opens the game's own menu (on
  empty map the "(Waypoint)" menu with Send Ping, Create Marker and Set Waypoint; on a marker its own menu). Kiln's menu
  opens only on a plain right-click the game does not get, because a mod cancelled the game's menu for that press or
  moved it to another trigger (`MapGameMenu`, below), and only where a registration's scope matches. With no mod opting
  in, every right-click stays the game's, exactly as without Kiln, also when mods have entries. Since 0.2.0-dev.32.17 a
  server's mod can also opt in for its players: its trigger for Kiln's menu (`MapMenu.ServerTrigger`), and its entries
  shown among the others ([Server offers](#server-offers-map-menu-entries-from-a-server-mod-mapactionsoffer-since-020-dev3217)).
- **Why a Kiln popup:** the game's own map menu is a list of its input actions with fixed ids that its handler checks;
  a mod's entry has none, and rows there would need a hook inside the window the inventory's item menu shares and native
  rows whose look and focus nobody could check without a game client. [docs/re/map.md](../../re/map.md) section 8 has
  the details. Kiln's popup is drawn by its overlay at the cursor; it closes on a choice, "Cancel", a click outside it
  and when the map closes.
- **No Kiln limits** (since 0.2.0-dev.32.17): any number of registrations and entries per mod and per menu, labels of
  any length, submenus of any depth. Before, Kiln allowed 64 registrations and 32 entries per mod, 128 entries in a menu,
  labels of 128 characters and three levels; `MapMenu.MaxRegistrationsPerMod`, `MaxEntriesPerMod` and `MaxEntries` stay
  for old builds, marked obsolete and not used. An entry needs a label or a `LabelKey`. One entry may be in several
  submenus, but an entry inside its own submenu is refused (`ArgumentException`; that menu has no end). If a mod's list
  forms such a loop after it was added, Kiln leaves the entry out where it loops and says so in kiln.log.

## The game's own map menu (`MapGameMenu`)

```csharp
// the game's waypoint menu on Shift+right-click; a plain right-click opens Kiln's menu (this mod's entries)
var binding = MapGameMenu.Rebind(MapTrigger.RightClickWith(KeyMods.Shift));
if (!binding.Ok) Log.Warn($"the game's map menu stays on right-click: {binding.Reason}");
// or per press: keep the game's menu off this mod's markers only
MapGameMenu.Opening += e => { if (e.Click.Marker?.IsOwnedBy("my-mod") == true) e.Cancel(); };
```

- `MapGameMenu.Opening` fires at each press the game's map menu is about to get on the visible map: the right button
  with the trigger's modifiers (any modifiers while no mod rebound it). It carries the click (`Button`, `Mods`, the world
  `Position`, the `Marker` under the cursor, the `View`). `Cancel()` keeps that press, and its release, from the game, so
  its menu does not open; a cancelled plain right-click opens Kiln's menu where an entry applies. The game may still open
  nothing for a press it got.
- `MapGameMenu.Rebind(trigger)` moves the game's menu to `MapTrigger.RightClickWith(mods)` (Ctrl, Shift, Alt) or
  `MapTrigger.Never`, with no per-click code, for as long as the returned binding is held. A right-click on the map that is
  not the trigger never reaches the game; the trigger's press does, unchanged. Kiln makes no clicks, so a trigger is
  always the right button.
- **Conflicts: later wins.** The newest binding still held applies; disposing it (or its mod unloading) falls back to
  the one before, then to the game's own behaviour. kiln.log says each change, the winner and whom it overrode
  ("the game's map menu opens on Shift+right-click now (mod-b; it overrides mod-a's Ctrl+right-click (later wins))");
  `MapGameMenu.Trigger` and `MapGameMenu.SetBy` read it.
- `MapClick.ReachedGame` says whether the game got a press; `MapClick.OpenedMenu` whether Kiln's menu took it.
- Mechanism, not policy: Kiln moves or cancels nothing by itself. Whether the game opens its menu with a modifier held
  is the game's: Kiln lets the trigger's press through unchanged (a real client shows it).
- **What a kept press costs:** Kiln decides at the press, the game decides click or drag at the release. A right press
  Kiln keeps from the game is no drag for it either: while the game's menu is rebound away from the plain right-click,
  a plain right-drag no longer pans the map (the game's canvas drags with both of its mouse buttons, docs/re/map.md;
  the left one still does). A controller opens the game's menu with its own button
  as before (Kiln sees no map press from a pad).
- Threads: `Opening` runs on the game's window thread at the press, before the game sees it, like a
  `KeyInput.Listen` listener: keep it short and call no game services from it. A handler that throws is logged under its
  mod and cancels nothing; five throws in a row remove it; one slower than 4 ms is logged once.

## Map actions (`MapActions`)

```csharp
// both halves in one mod (side "both")
MapActions.Handle("remove-base", MapPermission.AnyOf(MapPermission.Admin, MapPermission.Node("mymod.remove")), r =>
{
    if (r.Marker is not { } m || !m.IsOwnedBy(Context.Info.Id)) return MapActionResult.Refuse("not one of my markers");
    // ... look the base up again on the server, remove its altars ...
    return MapActionResult.Done("removed");
});
```

- The server (a dedicated server, or the hosting client's own server world) declares an action with a permission
  (`MapPermission.AnyPlayer`, `Admin`, `Node(node)`, `MarkerOwner(ownerOf)` where the mod says who owns a marker,
  `Custom(check)`, `AllOf`, `AnyOf`). Kiln provides them and picks none: `Handle` has no default.
- A client runs it with `MapMenuEntry.Action` or `MapActions.Run(id, click, argument)`; the answer is ok (with an optional
  message), refused (with the reason the player sees) or failed. Without `OnResult` Kiln shows a refusal or a failure as a
  toast.
- `MapActionRequest`: the action and mod, the asking player (`Player`, `PlayerName`, `AccountId`: from the connection,
  never from the message; `SteamId`, their SteamID64 or 0 when unknown, which Kiln reads from kiln.players when it builds
  the request, so it is right in the permission check and in a handler that waits, after the player has left too, since
  the release after 0.2.0-dev.32.27), the clicked `Position`, the `Marker`, the `Argument`, `Hosted`, `FindGround()` (the first
  resolved downward voxel crossing there, `queries.ground`) and `FindGroundAsync()` (loads and retries unresolved
  searches with `Build.Load`, within `TimeLeft` by default). `TimeLeft` is how long the client still waits for the answer (its 10 seconds less a
  second's margin): budget a handler that waits with it, as the sample's teleport does; past it the client has said
  "no answer" while the action's effects would still happen.
- **Dedicated server:** the request travels over Kiln.Network's channel `kiln:map` v1 (not required: players without it
  are not refused). **Hosted game:** client and server are this process: the request is served on the server world's
  tick thread with the host's own player as the sender, without the network.
- **No Kiln limit on how many actions a mod declares** (since 0.2.0-dev.32.17; 64 before, and
  `MapActions.MaxActionsPerMod` stays, obsolete and not used). What kiln:map v1 carries: ids of 1 to 48 of
  `A-Z a-z 0-9 _ . - :` and arguments up to 512 UTF-8 bytes in the request; a reason and a message of up to 512 UTF-8 bytes
  each in the answer (a longer one is cut at a whole character; before 0.2.0-dev.32.17 a reason was also cut to 128
  characters). Against a remote player's flood: 20 requests a player per 10 seconds. The player's game waits 10 seconds
  for an answer.
- The marker, position and argument are what the client sent: check what matters on the server (the sample looks the
  base up again from the marker's id and only accepts its own markers).

### Ground-selection contract

`MapActionRequest.FindGround(fromHeight = 1500)` searches the clicked x, z **downward**, from `fromHeight` to Y=-200.
It does not search above the starting height. The result is a voxel crossing, not a guaranteed safe teleport destination:
terrain and building voxels count (including roofs); props, colliders, headroom and room for the player are not checked.

| What the search knows | What it returns |
|---|---|
| A downward ray from air hits solid at a positive distance, and all preceding segments are resolved | The first such crossing's position |
| The origin is inside an occupied voxel (distance zero, or the hit is still at the origin) | Not that origin. Visit lower cells until air is reached, then find the first downward air-to-solid crossing. A floor under the starting slab can be returned; the slab's top above `fromHeight` cannot |
| The whole range is clear, or stays inside solid down to the lower bound | `null`: there is no crossing in range |
| Any segment before a candidate is unresolved (`NotLoaded`, `OutOfGrid`, `BudgetExceeded`, `FrameBudget`, or another refusal) | `null`, never a lower hit presented as the first surface |
| Invalid/empty range, unavailable queries, or missing grid geometry needed to leave an occupied origin | `null` |

Clear (`Ok` with no hit) is not the same as unresolved (`Ok = false`). In particular, an out-of-grid upper segment is
**not** assumed to be empty high air. Where the caller knows an in-grid starting height, it can pass that height instead.
Long clear segments keep their one-metre overlap; the final ray is clipped at Y=-200. Occupied cells are visited using
`Build.Grid`'s cell size and origin, not whole ray-length jumps that could skip a single air cell between stacked slabs.
No new public result type is needed: the nullable return remains the same, but the helper keeps clear and unresolved
states separate internally. A mod needing the raw refusal reason can ask `Queries.GroundBelow` itself.

`MapActionRequest.FindGroundAsync` uses the same selection rule. A resolved crossing returns immediately; a completely
resolved range with no crossing returns `null` without loading or waiting. An unresolved search can ask `Build.Load`
once for the bounded column, recheck from the top after loading, and wait for the ray cache on later mod steps. Budget
refusals resume at the unqueried segment/cell on the next step rather than restarting an already clear prefix forever;
loading that later becomes necessary still rechecks the prefix. It retries on each mod step until the column answers or
`timeout` (default `TimeLeft`) runs out: Kiln sets no retry count of its own (since 0.2.0-dev.32.18; before, it gave up
after 50 retries, which on ground nobody had visited could be about 2 seconds while time was left). No mod context, a
failed load, data still unresolved at the deadline or an expired budget returns `null`. `Timeout.InfiniteTimeSpan` is
no deadline, as in .NET's own waits: the search goes on until the column answers, and its `Build.Load` waits without an
end too (since 0.2.0-dev.32.18; before, it returned `null` at once with `reason=deadline`). Any other negative timeout
has already run out.
The budget includes the initial scan, with the deadline checked between rays as well as waits. No ray starts after the
deadline; an in-flight native ray cannot be cancelled, but a result that arrives after the deadline is discarded. Like
every world query, the result is not an atomic snapshot across steps.

Every `null` from `FindGroundAsync` writes one debug-level log line (the mod's log, `kiln.map:`), for example
`FindGroundAsync null: reason=deadline first=NotLoaded last=NotLoaded load=ok retries=401 elapsed=4000ms budget=4000ms`.
`reason` is `no-crossing`, `invalid-range`, `refused` (the deadline came on a lasting refusal such as `OutOfGrid`),
`exception:<type>`, `no-mod-context`, `load-failed` (`Build.Load` said no or timed out) or `deadline` (the caller's
budget ran out with the data still `NotLoaded` or budget-limited). `budget` is `infinite` under `Timeout.InfiniteTimeSpan`
(since 0.2.0-dev.32.18). `retry-cap` is no longer given (since
0.2.0-dev.32.18; it meant 50 retries on `NotLoaded` or budget refusals); `first`/`last` are the first and last ray refusal
reasons, `load` is `not-run`, `ok`, `failed` or `threw`. The line has no coordinates and no player data; a found
surface writes nothing (kiln#177, 32.11).

These are **high-level map-helper rules**. Raw voxel rays still report an occupied origin as a successful hit at distance
zero; their result, refusal reasons and shared budget are unchanged ([queries.md](queries.md)).

## Server offers: map menu entries from a server mod (`MapActions.Offer`, since 0.2.0-dev.32.17)

A mod on the server puts entries in its players' map menus without a client half (KILN-ASK from Kilnwarden: "Place a
Flame Altar here" in the game's own map). Kiln's game shows the entries without the mod installed there and runs the
mod's map action when a player chooses one.

```csharp
// a server-only mod (side "server")
MapActions.Handle("place-altar", MapPermission.AnyOf(MapPermission.Admin, MapPermission.Node("mymod.place")),
    r => MapActionResult.Done("A Flame Altar was placed"));
var place = MapActions.Offer("place-altar", new MapOffer("Place a Flame Altar here")
{
    LabelKey = "map.placeAltar", Scope = MapScope.Ground,
});
// players' plain right-click stays the game's waypoint menu; Shift+right-click opens Kiln's menu where an entry applies
var trigger = MapActions.SetMenuTrigger(MapTrigger.RightClickWith(KeyMods.Shift));

// a submenu made for each click: one entry per player online
MapActions.Handle("give-altar", MapPermission.Admin, r => MapActionResult.Done($"given to {r.Argument}"));
var give = MapActions.Offer("give-altar", new MapOffer("Give a Flame Altar to") { Scope = MapScope.Ground });
var who = MapActions.OfferProvider("give-altar", r => Online().Select(p => new MapOffer(p.Name) { Argument = p.SteamId.ToString() }).ToList());
```

- **Who sees an entry.** Each player whose check passes for the action's own `MapPermission`. Kiln runs that check with
  `MapActionRequest.OfferCheck` set: there is no click yet, so the position is the origin, the marker is null and the
  argument is the offer's. `MapPermission.MarkerOwner` lets an offer check through, because the marker is only known at
  the click. A `Custom` check can test `OfferCheck` itself. The run checks the permission again with the click, as
  every map action does. A mod can map `SteamId` (or `AccountId`) to its own records (Kilnwarden: a panel account with a linked Steam
  ID and its permission); the offer check and a provider's request carry `SteamId` as well.
- **When it is sent.** At join, once the player has a character. Again when an offer, a provider, a trigger or an action
  comes or goes, when Kiln.Permissions' rules change (`PermissionsChangedEvent`), and when the mod calls
  `MapActions.RefreshOffers(player)` (null: everyone), for example after its own records changed. Kiln checks again at
  the server's next step and sends only the players whose list may have changed. Nothing is sent on a server where
  nothing was ever offered.
- **The entry (`MapOffer`).** `Label`, or `LabelKey` of the mod's locale files: the server sends the key's text in every
  language the mod's files have, and each player's game picks its language, then English, then `Label`. `Scope` is any
  `MapScope` (`OwnMarkers` means the offering mod's markers, such as the ones it sends with Kiln.Markers). `Group` is the
  heading (default: the mod's name). `Order` sorts within the heading or submenu. `Argument` goes to the action
  (`MapActionRequest.Argument`). `Children` is a submenu of any depth: each child runs the same action with its own
  argument.
- **Where it shows.** In Kiln's map menu, beside the entries of the player's own mods. Kiln's menu opens where a mod in
  the player's game opted in (`MapGameMenu`, above), or on the server's trigger: `MapActions.SetMenuTrigger(trigger)`
  is sent with the offers and applies while no mod in that game moved the game's own menu (a client mod's `Rebind`
  wins there). The trigger's press opens Kiln's menu only where an entry applies; elsewhere the game gets it as before.
  `MapTrigger.RightClick` takes the plain right-click from the game where an entry applies. Later wins on the server
  (`MapActions.MenuTrigger` reads it, kiln.log says each change). A player's game reads it as `MapMenu.ServerTrigger`.
  Kiln sets no trigger by itself: with none, an offer shows only where a mod in the player's game opens Kiln's menu.
- **Choosing an entry** sends kiln:map v1's request, as `MapActions.Run` does. The answer shows as Kiln's toast: an
  ok's message (the server wrote it for the player), or the entry's label with the reason for a refusal or a failure.
- **A provider** (`MapActions.OfferProvider(id, r => children)`) adds entries to the offer's submenu for each menu that
  opens where the offer applies: players online, teams. It runs on the server's tick thread, as the mod, with the click
  (`Position`, `Marker`, `Height`, `TimeLeft`), after the action's permission passed for that click. One request per menu
  carries every such offer. The menu opens at once with the static entries and "…" in the offer's submenu. The provider's
  entries come after the offer's own `Children`. When no answer comes within a map action's wait (10 seconds), the
  player's game stops waiting and keeps the static entries; the server never cuts the provider short. An offer whose
  submenu is then empty leaves the menu. A provider that throws or returns null adds nothing (kiln.log says why).
- **No Kiln caps.** Kiln does not limit how many offers, children or levels a mod has, how long their labels are, or how
  long its provider runs. An entry inside its own submenu is refused (`ArgumentException`), or left out with a line for a
  provider's entries: that menu has no end. The only limits are wire limits: an action id of 1 to 48 characters and an argument of at most 512 UTF-8 bytes (kiln:map v1's
  request fields). A message holds at most `network.json`'s `maxMessageBytes` (256 KiB unless the server sets more), so a
  player's list goes in parts. An offer larger than one message is not sent, and kiln.log says so. A player's provider
  requests count against an anti-abuse rate (20 per 10 seconds), as kiln:map's requests do.
- **Wire.** Channel `kiln:map.offers` v1, not required: message 1 is a part of a player's list with the trigger (server
  to client), 2 is a provider request (client to server) and 3 its answer. A player's game without it (Kiln older than
  0.2.0-dev.32.17, or no Kiln) is never sent a message and keeps the game's right-click; a 0.2.0-dev.32.17 game in an
  older server's world gets no offers. Hosted game: the host's own game gets the offers like any joined one (its
  connection, machine slot 0); its runs and provider requests are served in the same process.
- Not yet tried in a running game: the host tests cover the server's send, the wire, the client's menu, the press, the
  provider and the hosted path, on fakes.

## Map control: close, open, read its state, switch the menu's tab, centre and zoom

Since 0.2.0-dev.32.11 (GitHub issue 178). A mod closes the world map the way the game does, opens it, reads how it shows,
switches the in-game menu's tab, and centres it on a world position at a zoom step. Close the map once a teleport from its
menu is done:

```csharp
var teleport = MapMenu.AddProvider(MapScope.Ground, click =>
[
    new MapMenuEntry("Teleport here")
    {
        Action = "teleport-here",
        // on the game's main thread; the click's screen: nothing happens once the player closed or reopened that map
        OnResult = r =>
        {
            if (r.Ok) _ = Map.Close(click.View.Screen);   // a Task<MapControlResult>: Ok, or the refusal and its reason
            else Hud.Toast($"Teleport here: {r.Reason}", ToastKind.Warning);   // with OnResult, refusals are yours to show
        },
    },
]);
if (!teleport.Ok) Log.Warn($"map menu: {teleport.Reason}");   // no game client here, or kiln.map is off
```

- **`Map.Close()` / `Map.Close(screen)`** close the map with the **game's own close**, exactly as Escape does: the game's
  close sound and fade, then back to the screen before (or to the game). Kiln answers the game's own close decision for
  one frame; it writes no screen state and calls no screen-stack function. Both the map key's map and the in-game menu's
  map tab close this way (one game menu draws both).
- **Mouse input.** Kiln closes only in a frame where no mouse button is held: a press made on the map gets its release on
  the map, as without Kiln (it waits 5 seconds at most, then `InputHeld`, nothing closed). From the close until the game
  is back, Kiln keeps every new mouse press, with its release, from the game: nothing clicks the fading map, and no press
  carries into the game's own controls (an attack). The keyboard is left alone (a held Shift stays held, as after Escape).
- **`Map.Open(kind)`** opens the map as the game's own UI asks for a screen: `MapScreenKind.Standalone` as the map key
  does, `MapScreenKind.MenuTab` as the in-game menu on its map tab. From the game's HUD only; while the in-game menu is up
  on another tab it switches to the map tab; over a chest, a dialogue or the pause menu it refuses (`Busy`). Done when the
  map shows.
- **`Map.SwitchTab(tab, screen)`** switches the in-game menu (also the map key's map) to `Map`, `Journal`, `Crafting`,
  `Inventory`, `Character` or `Skills`, as the game's own tab keys do. Not to `Social` (the game offers it only in some
  sessions; refused `Unavailable`).
- **`Map.State`** (any thread): `IsOpen`, `Screen` (`None`, `Standalone`, `MenuTab`), `Tab` and `TabDisplayName` (the menu's
  tab, also on another tab than the map), `Center` and `Zoom` (as `Map.View`), `ZoomStep` and `ZoomStepCount` (the map's
  zoom step, 0 its widest view; null while it does not show), `CanZoom` (this build's zoom steps are read), `Closing`,
  `InGame`, and `Handle`: the `MapScreen` that shows. `MapView.Screen` is the screen a view (and so a `MapClick`) was made
  on.
- **`Map.CenterOn(position, zoomStep, screen)`** centres the map that shows on a world position with the **map's own
  focus**, the function the game's map calls when it shows a marker: the view glides there (about two thirds of a second)
  and stays on the map; a position beyond the map's edge is kept on the edge (`Y` is not used). `zoomStep` steps the zoom
  as the map's own zoom buttons do: `0` is the widest view, `Map.State.ZoomStepCount - 1` the closest (a larger number is
  the closest; Kiln orders the game's steps by scale), `null` keeps the player's zoom. Only while the map shows (the map
  key's map or the menu's map tab: else `NotOpen`); with a handle only while that map still shows. Where this build's zoom
  steps are not read (`Map.State.CanZoom` false) a call with a zoom step is refused `Unavailable` and nothing moves; centre
  without one there. Open and then centre:

  ```csharp
  var opened = await Map.Open();
  if (opened.Ok)
  {
      var centred = await Map.CenterOn(home, zoomStep: 1);   // on the game's main thread, as every map control
      if (!centred.Ok) Log.Info($"centre: {centred.Reason}");
  }
  ```
- **Results, not exceptions.** Every call returns a `Task<MapControlResult>`: `Ok`, or a `Refusal` and its `Reason`, and
  then nothing happened: `NotOnClient`, `WrongThread` (call on the game's main thread: a mod tick, `Client.Post`, a map
  callback), `Unavailable` (`Map.ControlUnavailableReason(op)` says why: another game build, a kiln-core without kiln.map
  v2), `NotOpen`, `StaleScreen` (another map than the handle's shows), `StaleSession` (another world), `Busy`,
  `InputHeld`, `Closing` (also a centre on a map that fades out), `NotInGame`, `NotSeen` (the game did not do it in 120 UI
  frames), `QueueFull` (8 open requests, every mod together). Kiln acts in the game's next UI frame and checks the screen again there; the task completes on the
  game's main thread after that frame. A mod's unload cancels its open tasks, and Kiln then does nothing more for them.
- **Builds.** Measured statically on clients 26430625, 27054636, 27063612 and 27093864 (sigdb features `map.close`, `map.open`,
  `map.tabs`, `map.center` and `map.zoom`, each with its measured-build qualification): another game build keeps them off
  until Kiln is updated for it. Client 26430625 keeps its map view's centre and zoom in other places than the newer
  builds; the map's own focus and zoom buttons work on all three, and Kiln uses those. The game's side:
  [docs/re/map.md](../../re/map.md) section 9.

## The explored map (`MapFog`)

Since 0.2.0-dev.32.13. The explored map is the game's fog of war: what the player has seen of the world. A mod reads it
(a minimap's shading, "how much of this region have I explored"), reveals a disc of it, or widens the range the game
reveals round the player.

**It is the player's progress.** The game paints it round the local player at each client step and saves it with the
character on that player's client. There is no server copy: a dedicated server has no explored map and no server decides
what a client has explored, so `MapFog` works only on a game client and acts on that player's character. `MapFog.Read`
changes nothing. `MapFog.Reveal` and `MapFog.ScaleDiscoveryRange` change the saved progress **for good**: the game has no
un-explore. A mod should reveal only what its player chose to (a map item they bought, a setting they switched on) and say
so in its description. Kiln logs every reveal in kiln.log with the mod that asked.

```csharp
if (MapFog.CanRead && MapFog.Read(here, 256) is { } near)   // on the game's main thread
    Log.Info($"explored round you: {near.ExploredFraction():P0}");

// the player chose to reveal a map fragment's area: the game's own discover paints it, as walking there would
var r = await MapFog.Reveal(fragmentCenter, radius: 300);
if (!r.Ok) Hud.Toast($"map fragment: {r.Reason}", ToastKind.Warning);   // a refusal says why (Unavailable, NotInWorld, ...)
```

- **`MapFog.Grid`** (any thread): the grid of the client world's explored map, or null without a client world. Texels of
  `TexelMetres` (8 m on the measured builds), `Width` east by `Height` south, row 0 at the map's north edge (as the map
  shows it): `TexelOf(position)` and `CenterOf(column, row)` convert. The game paints, uploads and saves it in tiles of
  `TileTexels` (32) a side.
- **`MapFog.Read()`**, **`Read(center, radius)`**, **`Read(column, row, width, height)`** (the game's main thread): a copy
  at this moment, one byte a texel (0 unexplored to 255 explored; the game paints soft edges). `MapFogMask` answers by
  grid texel (`mask[column, row]`) or position (`ValueAt`, `IsExplored(position, threshold = 64)`, Worst Map's minimap
  threshold) and `ExploredFraction`. Null without a client world; `KilnUnavailableException("map.fog")` where it is off
  (`MapFog.UnavailableReason` says why), or when a read faulted (off for the session then).
- **`MapFog.Reveal(center, radius)`** (the game's main thread): one disc of at most 512 m radius, painted with **the game's
  own discover** (the function its fog-of-war system calls for the player each step), called from Kiln's link on it right
  after the game's own call of the next client step: the game marks the tiles for its upload and saves them with the
  character. One reveal a client step (a larger area is several reveals), so the game uploads few tiles a frame. The task
  completes on the game's main thread after the UI frame that ended it: `Ok`, or a `MapFogRefusal` with its reason, and
  then nothing was painted: `NotOnClient`, `WrongThread`, `Unavailable`, `NotInWorld` (the main menu, loading),
  `StaleSession` (another world before it was painted), `NotSeen` (the game's discover did not run in 10 s: paused, not
  spawned), `QueueFull` (256 open, every mod together). A mod's unload cancels its open reveals.
- **`MapFog.ScaleDiscoveryRange(scale)`** (any thread): the range the game's discover paints round the player each step is
  the game's own (`FogOfWarDiscovery.discoveryRange`, a diameter) times `scale` (1/16 to 64) until the handle is disposed or
  the mod unloads. One scale per mod (a new call replaces the mod's earlier one); the newest mod's scale wins.
  `MapFog.DiscoveryRangeScale` is the scale in force. What it revealed stays revealed.
- **Builds.** `map.fog` (the read) and `map.fog.reveal` (the reveal and the range) are sigdb features measured statically
  on clients 26430625, 27054636, 27063612 and 27093864 (the explored map's header read from the discover's own code per build);
  another game build keeps them off until Kiln is updated for it. The game's side: [docs/re/map.md](../../re/map.md),
  "The explored map". **Not seen in a game yet**: the reveal and the range are proven on the game's code and on Kiln's host
  fakes, not in a running client.

## Zoom steps (`Map.SetZoomSteps`)

Since 0.2.0-dev.32.13. `Map.SetZoomSteps(scales)` (any thread) gives the map other zoom steps than the game's own (2, 4, 8
and 16 on the measured builds, in the game's unit: the zoom is the scale times the map's fit-to-screen scale), from the
widest view to the closest, 2 to 32 rising scales, until the handle is disposed or the mod unloads:

```csharp
if (!Map.CanSetZoomSteps) return;
var steps = Map.SetZoomSteps(0.5f, 1f, 2f, 4f, 8f, 16f, 32f, 64f);   // farther out and closer in than the game's
// keep it while the mod wants them: steps.Dispose() (or the mod's unload) gives the game's own steps back
```

The map's view has room for a few steps only (5 on the measured builds), so Kiln writes a window of the list into it and
slides the window by one when the zoom reaches the window's first or last step and the list has more, keeping the zoom
where it is (Worst Map's sliding window). It is written at the next frame that draws the map; the game's own steps come
back when the list goes. One list per mod; the newest mod's list wins. `Map.State.ZoomStep` and `ZoomStepCount` and
`Map.CenterOn`'s zoom step count the steps of the window that shows. Needs `map.zoom` (`Map.CanSetZoomSteps`). **Not seen
in a game yet.** The map's texture budget (a closer zoom may draw the terrain blurry where the game's own budget runs out)
is not changed: see "Not covered yet".

## The game's own markers (`MapGameMarkers`)

Since 0.2.0-dev.32.13. Rules on the markers the game itself puts on its map (towns, shrines, chests, ...): hide a type,
draw a type with another type's icon, or draw the markers the game hides because the player has not found them yet. A
filter a player sees (a legend with switches) is a mod's; Kiln gives the mechanism.

```csharp
if (!MapGameMarkers.RulesAvailable) return; // MapGameMarkers.RulesUnavailableReason says why (also guards the rows)
var rules = MapGameMarkers.SetRules(
    MapGameMarkerRule.Hide(chestType),                              // types of the game's icon catalog (Markers.Icons)
    MapGameMarkerRule.Retype(wellType, shrineType),
    MapGameMarkerRule.Show(shrineType, MapGameMarkerVisibility.Hint));  // only when the player asked to see what they have not found
foreach (var m in MapGameMarkers.Current) Log.Info($"{m.DisplayName} at {m.Position}{(m.Removed ? " (hidden)" : "")}");
// rules.Dispose() (or the mod's unload) gives the game's own markers back at the next step
```

- **`MapGameMarkers.SetRules(rules)`** (any thread): this mod's rules (replacing its earlier ones; `ClearRules()` drops
  them) from the next client step until the handle is disposed or the mod unloads. At most 256, one per type. `Hide`
  takes the type's markers off the map; `Retype` draws them with another type's icon (a type of `Markers.Icons`: a type
  the catalog does not have is an `ArgumentException`); `Show` draws the type's hidden markers with the look it names
  (`Hint`, `Visible`, `Completed`). Rules match the type the game wrote, never a type a rule gave. For a type with rules
  of several mods, the newest mod's rule wins.
- **Availability and refusal.** `MapGameMarkers.Available` / `UnavailableReason` describe the read-only rows.
  `RulesAvailable` / `RulesUnavailableReason` also require `markers.game_rules`: the owner-retirement callback and
  kiln.map's per-build `map.markers.refresh` hook must be ready. A nonempty `SetRules` throws
  `KilnUnavailableException("markers.game_rules")` if that bridge is absent, unqualified, still waiting for its first UI
  tick, or faulted. This includes `Retype`, `Hide` and `Show`; no operation guesses a refresh offset. Clearing and a
  handle's disposal can still drop earlier rules when refresh went off. A new/unknown build refuses until its names and
  qualification are supplied, without disabling the independent read-only rows.
- **The cached icon layer.** The game caches a slot's type, even while its position is live. When the rules change the
  presentation (including a new type at an unchanged count, another kept order, or the last rule going), kiln-markers
  asks kiln.map to invalidate it. The next UI frame writes only the build's named dirty byte on each live map-state
  argument, before the game's original rebuild. Requests coalesce; an unchanged presentation does not force a rebuild
  every frame. No map pointer is kept across frames or worlds. Guided by Worst Map's `RefreshMapMarkers` and
  `RebuildPinListsHook` (GreeneyeDS, MIT).
- **Visibility translation.** `MapGameMarkerVisibility` is a stable Kiln protocol, not raw game bytes. The
  `markers.game_visibility` feature supplies named per-build `Hidden`, `Hint`, `Visible` and `Completed` bytes. Kiln
  translates both a `Show` write and `Current`'s visibility. Missing/duplicate translation values or an unknown live
  byte refuse the feature before any row is written; there is no ordinal fallback.
- **Ownership and threads.** Retiring an owner atomically marks it and drops its rules against a late setter. Native
  fog range, zoom and reveal publication likewise checks retirement under its state lock: a stale earlier alive check
  cannot reinstall a setting or queue a reveal after unload. The managed range, zoom and marker-rule handles serialize
  their native update, newest-handle publication and disposal, so an old handle on another thread cannot clear a newer
  setting. Remembered source rows are cleared on a new world or UI object.
- **Nothing is saved and nothing changes in the world.** The game fills its map list again at every step; after each
  client step kiln-markers applies the rules to the game's rows, before its own (Kiln.Markers') rows go in. When the
  rules go, the game's own markers are back at the next step. The compass, the world labels and the game's other marker
  lists (labels, special markers) are not changed.
- **`Show` shows the player what they have not found.** A mod should do it only when its player asks. It needs
  `markers.game_hidden` (`MapGameMarkers.CanShowHidden`): a mid at the game's hidden-marker test, active only while a
  `Show` rule is set, sends a hidden marker down the game's own path for a marker without visibility, so the list gets
  it and the rules keep only the `Show` types'. Without it `Show` rules are kept but show nothing. While `Show` rules are
  set the game's list holds its hidden markers too (1024 entries): what does not fit is left out in the game's own
  order.
- **`MapGameMarkers.Current`** (any thread): the game's rows (`MapGameMarkerRow`) of the last client step as the game wrote them, with what the
  rules did (`Removed`, `Retyped` and `ShownAs`, `ShownByRule`), each with its `DisplayName` (the game's text of the
  marker, else its type's name: never null or empty) and `TypeDisplayName`. Kept while a mod has rules or read them
  within 2 seconds: the first read starts it and may be empty.
- **Builds.** `markers.game_rows` needs kiln-markers' map list guards and its step link (`markers.client_map`,
  `markers.client_map_steps`) and `markers.game_visibility`; writes also need `markers.game_rules` and
  `map.markers.refresh`. These features and `markers.game_hidden` are measured statically on clients 26430625,
  27054636, 27063612 and 27093864. The game's side: [docs/re/map.md](../../re/map.md), "Hidden markers". **Not seen in a game
  yet.**

The current record for client 26430625 still has its pre-existing `markers.client_map` guard unresolved, so game-row
reads and rules refuse there even though the new visibility and refresh names resolve. Both newer clients resolve the
base list guard. Kiln does not guess the missing older-build list piece to advertise rule support.

## Threads

| Member | Thread |
|---|---|
| `Map.IsOpen`, `Map.View`, `MapView` members | any |
| `Map.Clicked`, providers, `State`, `OnSelect`, `OnResult` | the game's main thread, before the client world's next step |
| `MapGameMenu.Opening` | the game's window thread, at the press (keep it short) |
| `MapGameMenu.Rebind`, `Trigger`, `SetBy` | any |
| `MapMenu.Add`, `AddProvider`, `Close`, `MapActions.Handle`, `MapActions.Run` | any (`Run`'s task completes on the main thread) |
| `Map.State`, `Map.CanControl`, `Map.ControlUnavailableReason` | any |
| `Map.GameMarkersAvailable`, `Map.GameMarkersUnavailableReason`, `MapView.GameMarker` | any |
| `Map.Close`, `Map.Open`, `Map.SwitchTab`, `Map.CenterOn` | the game's main thread (elsewhere `WrongThread`); the task completes there after the UI frame Kiln acted in |
| `MapFog.CanRead`, `CanReveal`, `Grid`, `ScaleDiscoveryRange`, `Map.SetZoomSteps`, `MapGameMarkers` members | any |
| `MapFog.Read` | the game's main thread (elsewhere `InvalidOperationException`) |
| `MapFog.Reveal` | the game's main thread (elsewhere `WrongThread`); the task completes there after the UI frame that ended it |
| `MapActions.Offer`, `OfferProvider`, `SetMenuTrigger`, `MenuTrigger`, `RefreshOffers`, `MapMenu.ServerTrigger` | any |
| a map action's permission check and handler, an offer's check, a provider | the server world's tick thread |
| the press decision, the popup | Kiln's own (the window thread, the overlay); only `Opening` handlers run there |

## Capabilities

| Row | Owner | What |
|---|---|---|
| `kiln.map` | core | kiln.map's table is here |
| `map.view` | sigdb | the map screen's view on this game build (client 5d9ef2f1; static only) |
| `map.view.clip` | sigdb | the map's visible frame (`MapView.Visible`) |
| `map.clicks` | Kiln.Map | the press listener (needs `map.view` and Kiln's overlay); wrong side on a server |
| `map.menu` | Kiln.Map | Kiln's map menu (needs `map.clicks`) |
| `map.actions` | Kiln.Map | map actions (needs `kiln.net`); a server's offers travel with it (`kiln:map.offers`), and a player's game shows them with `map.menu` |
| `map.close` | sigdb | `Map.Close`: the game menu's close decision (clients 26430625, 27054636, 27063612, 27093864; static only) |
| `map.tabs` | sigdb | `Map.SwitchTab` and the menu's tab in `Map.State` (the same builds) |
| `map.open` | sigdb | `Map.Open`: toggleHudScreen from GameUiFrame's insertion point (the same builds; kiln.types names the HUD screens) |
| `map.center` | sigdb | `Map.CenterOn`: the map's own focus, called from Kiln's map-draw link (the same builds) |
| `map.zoom` | sigdb | `Map.CenterOn`'s zoom step, `Map.State.ZoomStep` and `Map.SetZoomSteps`: the map's zoom fields (the same builds) |
| `map.hover` | sigdb | `MapView.GameMarker`: the game's marker under the cursor, a mid at the game's hover-card read (the same builds; since 0.2.0-dev.32.12) |
| `map.fog` | sigdb | `MapFog.Read`, `MapFog.Grid`: the explored map read (the same builds) |
| `map.fog.reveal` | sigdb | `MapFog.Reveal`, `MapFog.ScaleDiscoveryRange`: Kiln's link on the game's discover (the same builds) |
| `markers.game_rows` | kiln-markers | `MapGameMarkers.Current`, `Available`: the game rows with per-build visibility translation; wrong side on a server |
| `markers.game_rules` | kiln-markers | `MapGameMarkers.SetRules`, `RulesAvailable`: writes also require shared cache invalidation and owner retirement |
| `markers.game_visibility` | sigdb, kiln-markers | named per-build visibility translation, in both directions; missing/unknown bytes refuse |
| `map.markers.refresh` | sigdb, core | shared native `kiln.map` invalidation: the live map's named dirty byte before its rebuild (the same three builds) |
| `markers.game_hidden` | sigdb, kiln-markers | `MapGameMarkerRule.Show`'s hidden markers (the same builds; kiln-markers reports it off where it cannot use it) |

A missing symbol turns `map.view` off with the reason, and Kiln.Map's rows follow; the game's own map works as without
Kiln. The view is read only; the control writes only what its operations say (the close decision, the tab, a zoom step,
a mod's zoom steps); the explored map changes only through the game's own discover (a reveal, the range); the game's
marker rows only by a mod's rules, again at every step.
kiln.map checks its game sites at the first use, on any thread, and puts its hooks in at kiln.ui's next post-frame UI tick
(requests made meanwhile wait for it).

## Samples and tests

- `mods/samples/MapActionsSample`: the opt-in (`MapGameMenu.Rebind(MapTrigger.RightClickWith(KeyMods.Shift))`: the
  game's waypoint menu on Shift+right-click), then "Teleport here" (admins) and "Remove base" on base markers the server
  sends (admins or the node `map-actions-sample.remove-base`) in Kiln's menu on a plain right-click.
- `mods/tests/map-actions-test`: the lab command `maplab` serves the sample's actions for a lab bot through
  `MapActionsLab` (lab only, `KILNX001`: a lab server, kiln.json policy `"any"` and kiln.net's lab port as the row
  `labbot.join` reports, with `kiln/control/map.lab`; the file alone never turns it on).
- Lab (dev.32, 2026-11-27, dedicated server `dev32-map`, two lab bots and a tools/nettest lab peer; 17 of 17 checks):
  `teleport-here` refused for a 'least' bot ("only an admin may do this") and done for an admin bot (moved onto the
  ground at the clicked x, z); `remove-base` refused for the 'least' bot and for another mod's marker, done for the
  admin (the base's Flame Altar removed, the base gone); a lab peer's request over the `kiln:map` v1 wire answered on the
  wire (refused: a lab peer has no player, so the identity is the connection's). The client half (clicks, the popup,
  the view) needs a game client and is not proven.
- Review lab (dev.32, 2026-11-27, `dev32-rmap`, UDP 32360; 16 of 16 checks), with the lab entry behind the lab-server
  rule: the same refusals and removals, `teleport-here` to a far spot (9000, 9000) answered Ok in 0.7 s (the ground was
  found at once there, so `FindGroundAsync`'s load stage still did not run), and the `kiln:map` wire refused for a lab
  peer.
- Host tests: `native/core/tests/test-ui-map.sh` (the capture on fakes, and the sigdb anchors on the client exe; since
  0.2.0-dev.32.13 also `map_native_test` (the fog grid and copy, the zoom window), the reveal and zoom steps on fakes in
  `ui_map_test`, and `map_native_sigdb_test.py` on the three measured clients), `native/services/markers/tests/run.sh`
  (`map_hits_test`, `game_rows_test`: the rules on a fake list), `managed/tests/Kiln.Map.Tests` (`MapFogTests`). That project's
  `FindGroundTests` scripts voxel queries, grid geometry, loading, tick budgets and time: occupied origins, single-cell
  gaps between stacked slabs, unresolved upper segments, the lower range bound, cache lag, budget resumption and the
  async deadline. These are managed fake-world tests, not new in-game evidence. `MapOfferTests` (since 0.2.0-dev.32.17):
  who is sent which offers and when, parts, the trigger, a provider's submenu (joined and hosted), the wire, no caps.

## Map layers (`Map.AddLayer`, kiln#184)

Since 0.2.0-dev.32.25. A mod draws its own pictures **inside the game's world map**: over the terrain, under every
marker icon, and under the explored-map fog (the default) or over it. Roads, regions, a route, a heat map: the mod
paints tiles, Kiln places them. It works on the M map and on the in-game menu's map tab. Players see nothing new until
they run a mod that uses it.

```csharp
MapLayer? roads;
public override void OnLoad()
{
    // at load, also while no world is loaded yet: the layer starts drawing by itself once map layers work
    roads = Map.AddLayer(new MapLayerOptions("Roads") { SortOrder = 10 }, Draw);
}
// the game's main thread, each map frame: draw what is ready, ask for what is not
void Draw(MapLayerFrame f)
{
    foreach (var (key, bounds) in MyTiles.Visible(f.VisibleWorld, f.PixelsPerMetre))
        if (f.DrawTile(key, bounds) == MapTileResult.Missing)
            MyTiles.PaintLater(f.Generation, key);   // a worker paints, then roads!.Supply(generation, key, 256, 256, rgba)
}
```

- **A layer** has a display name (never empty; for a list a mod shows), a fog placement (`MapFogPlacement.BelowFog`, the
  default, or `AboveFog`), a sort order (lower draws under higher within one placement; equal orders draw the older layer
  first), `Visible` and `Opacity` (0..1, times the pixels' own alpha). All can change at any time, from any thread; the
  next frame shows the change. Kiln does not list or switch mods' layers itself: that is left to mods.
- **Draw order on the map**, bottom to top: terrain, BelowFog layers, the game's under-fog markers, the fog, AboveFog
  layers, every marker icon and hovered markers.
- **The draw handler** runs on the game's main thread in its UI frame, each time the map draws while it shows the layer
  (not while the map is closed or the layer is off). `MapLayerFrame` has the map's `View`, the `VisibleWorld` (metres),
  `PixelsPerMetre` (for a level of detail), `InMenuTab` and the layer's tile `Generation`. `VisibleWorld` is the part of the
  map the layers clip to: the game's visible frame, or where the game gives none (it sizes its `MapCenteringFrame` 0 by 0,
  so on today's game builds) the game window, always cut at the map's own edge; the frame's `View` carries that clip,
  while `Map.View` and `HasVisibleFrame` keep to the game's own frame. The frame is valid only during the call;
  `DrawTile` throws outside it. Keep the handler short. An exception is logged under the mod and skips that call; after
  three in a row the layer stops drawing until the next world.
- **`DrawTile(key, bounds)`** places the pixels of `key` over a world rectangle (x east, z north, metres). Kiln projects it
  with the map's own numbers, cuts it at the visible map's edge and crops the picture to match. It answers `Drawn`,
  `Pending` (supplied, still uploading: it shows by itself) or `Missing` (Kiln holds nothing for the key: supply it).
- **`Supply(generation, key, width, height, rgba8, stride)`** (any thread) copies 8-bit RGBA, straight alpha, row 0 at
  the tile's north edge, and queues it for upload; the span can be reused at once. 256 x 256 tiles are a good default.
  - **Keys are immutable.** A key is one version of some pixels: supplying a key the layer holds again is accepted and
    copies nothing. New pixels take a new key (or `ReleaseTile` the old one first).
  - **Generations.** Each layer counts tile generations from 1. `ClearLayer` starts the layer's next one; leaving or
    changing world, a renderer change (a graphics change that rebuilds it) and anything else that drops Kiln's images
    start every layer's next one and drop the tiles. `Supply` takes the generation of the frame the pixels were painted
    for; an older one is refused (`Stale`) before any byte is read, so pixels painted for the last world never show in
    this one.
  - **Answers.** `Accepted`; `Deferred` with `NotReady` (no world, the renderer not ready, layers still starting),
    `OutOfMemory` (the game is out of image room and nothing could be evicted, or Kiln could not hold the copy) or
    `Busy` (the pixels waiting for upload are over Kiln's pending budget): supply again later; `Refused` with `BadKey`, `BadSize`, `BadStride`, `ShortBuffer`,
    `TooLarge` or `Stale` (the call can never work as given; checked before any byte is read) or `LayerRemoved`. An
    accepted tile whose upload fails later reads `Missing` again.
- **GPU images are Kiln's.** It uploads a few tiles a frame below the game's own upload limit (tiles drawn in the last
  frame first), never reuses an image the GPU may still read, and evicts (least recently drawn first, hidden layers
  first) only when the game cannot make another image; an evicted tile reads `Missing`. Kiln sets no cap on how many
  tiles or bytes a mod holds: the limits are the game's.
- **Lifetimes.** `Dispose` never blocks: once it returns no draw call starts (one running then, also the handler disposing
  its own layer, finishes first). A mod's unload or hot reload removes its layers the same way. `Stats` reads the
  layer's tiles, pending uploads, GPU bytes, uploads and evictions.
- **Availability.** `Map.LayersAvailable` / `Map.LayersUnavailableReason` (capability `map.layers`: a game client, kiln.map
  v4 and this build's map draw pass in sigdb). A layer added where they are off is still made and never draws; one added
  before the first map frame of a session starts drawing then.
- **Native mods and Greeneye mods** use kiln.map v4 (`native/core/abi/services/kiln_map.h`): `layer_create`,
  `layer_update`, `layer_destroy`, `layer_draw_tile`, `layer_supply`, `layer_release_tile`, `layer_clear` and
  `layer_info` (layer 0: the service as a whole), with an optional `release(user)` callback that runs once after a
  layer's last draw callback. Check `header.size >= KILN_MAP_V4_SIZE` (160) first. A Greeneye mod reaches it through
  Kiln's Greeneye bridge: [greeneye.md](../engines/greeneye.md).
- Evidence for the game's side: [docs/re/map.md](../../re/map.md) section 13.

### Diagnosing a layer that never draws

A layer that registers (`Map.LayersAvailable` true, `layer.IsDisposed` false) but whose handler is never called has a
stage in kiln.map's draw pass that stops it. Kiln can say which one. Switch the trace on, open the map once (the M map, then
the in-game menu's map tab), close it, and send `kiln/logs/kiln.log`:

- **Switch:** `KILN_MAP_LAYERS_TRACE=1` in the game's environment (Steam launch options: `KILN_MAP_LAYERS_TRACE=1 %command%`),
  or `"mapLayersTrace": true` in `kiln/kiln.json` (also inside the `"client"` section). It is off by default and costs one
  flag test per call while off. Nothing is written to the game.
- **Output:** a first line `kiln.map trace: on`, then for each map screen (`M map`, `menu map tab`) one block of five lines,
  one per stage, `kiln.map trace [M map #3, 10.0 s, open] 1 link: ...`. The counts are those of the frames the map drew since
  the previous block. Blocks come 2 s after the map opens, again 10 s later, then every 30 s while it stays open, and one
  when it closes (`closed`); a session writes at most 150 blocks. If the HUD shows the M map and Kiln's draw link did not
  run in that frame, a single line says so (at most every 5 s).
- **The five stages**, in the order a frame reaches them (the first one with zeros is where it stopped):
  1. `link`: the game's map draw reached kiln.map's link (`link_calls`, `first_calls`), and the first call of a frame read the
     map's own numbers (`view_read_ok`). No `1 link` line while the map is on screen: the link is not installed or not reached.
  2. `clip`: kiln.map's mid at the game's `MapCenteringFrame`: `centering_mid` ran, `rect_read` found the frame's node,
     `rect_valid` took its rectangle as the map's visible frame. `rect=(x,y,w,h)` is what the game's node held (also when
     it was not taken), `parent=` its parent node's (`none` unless Kiln knows the build's parent pointer, which no build
     has yet), `window=` the game window in UI units as the UI system's mapping gives it, `canvas=` the UI canvas. The
     game gives this frame a size of 0 by 0, so `rect_valid` stays 0 and `Map.View.HasVisibleFrame` is false: that is the
     game's own frame, and it is not what stops layers. Layers clip to `used=`, from `source=`: `node` (the game's frame
     had an area), `parent` (its parent node's rectangle) or `ancestor` (the nearest node above with an area), both only
     where Kiln knows the parent pointer, or `window` (the game window, what today's builds use). `none` means no
     rectangle at all, the stage 3 `no_clip` stop; layers do not draw in a frame the centering mid did not run in.
  3. `gate`: the link's own conditions, counted per call: `stopped[view=` (no map numbers this frame), `no_clip=` (stage 2
     gave no `used=` rectangle), `not_planned=` and `state_not_on=` (map layers are off or not started: `Map.LayersUnavailableReason`
     says why), `no_visible_layer=` (every layer hidden, disposed or faulted), `reached=` (went on to stage 4).
  4. `draw`: `view_open` / `view_clip` (the frame's view flags), `context_ok` (the UI context of this call records draws, the
     condition the game's own image draw has) and `stopped[node,owner,ctx,kind,list]`, the step that did not hold; `last_kind`
     is the context kind found when `kind` stopped it. A layout pass of the UI does not record draws: it stops here, by design.
  5. `layers`: `passes`, `stopped[state,bounds,no_layers]` (`bounds`: the numbers gave no visible rectangle), `eligible`
     layers, `callbacks` that ran, `faulted`, the tiles your handler's `DrawTile` calls answered (`drawn`, `pending`,
     `missing`) and the `visible=` world rectangle and pixels per metre the handler was given.
- **Compare the two screens**: the M map and the menu tab have separate blocks with the same lines; a stage that differs
  between them is the lead.

What to send back with an issue: the `kiln.map trace` lines of one M-map opening and one menu-tab opening, plus the line
`kiln.map: map layers draw inside the game's map` from the start of the log.

## Not covered yet, later without an API break

A minimap on the map's renderer, map layers in other game screens, rotated or non-rectangular tiles and formats other
than RGBA8, the map's texture budget at closer zooms, a pan clamp, and the explored map's colour and alpha: Worst Map
shows how on some builds, but their
sites are not measured on the three clients Kiln supports yet (or need code Worst Map does not show), so they are not
in 0.2.0-dev.32.13. They read more of the same view block; `MapView`, `MapClick` and `MapFog` gain members, nothing
changes.

### Detailed native game-map rows (upcoming)

`KilnMarkersMapApi.game_rows_detail` is appended after the v2 slots, at byte 32 of
`native/core/abi/services/kiln_markers_map.h`. The v2 `KilnMarkerGameRow` stays 48 bytes. The new
`KilnMarkerGameRowDetail` is 312 bytes: a caller-sized stride, the entity (0 for an entity-less row), the unchanged
v2 values, and a NUL-terminated `display_name[256]` that is never empty. Names prefer the game's localized text
when its name-tag field is qualified, then the icon catalog's readable alias, then `Map marker <type id>`.
The new managed counterpart is `MapGameMarkers.Details` (`MapGameMarkerDetail.Marker`, `.Entity`, `.DisplayName`).

The call is read-only and any-thread, from the same lazy, session-only snapshot as v2. It sets `*count` to the total
rows, copies up to capacity at `rows[0].size`, and accepts a null buffer with capacity 0 to count. Short strides or a
null count are `KILN_ERR_INVALID_ARGUMENT`; the dedicated server or missing `markers.game_identity` /
`markers.game_rows` returns `KILN_ERR_UNAVAILABLE`, never fabricated entity-zero rows. World teardown clears both
views. Existing v1/v2 callers remain valid. No new owner quota or request limit is introduced; the normal game list
has its existing physical capacity of 1024 entries.

Identity reads are gated by `qualified/markers.game_identity` and its `markers/entry.entity` constant, plus the
existing measured entry/stride/type guards. The independent name-tag read uses `qualified/map.hover` and
`map/entry.loca`. This lane reused the recorded static MapEntry evidence; real-executable/fptool qualification and
client display are reserved for the merged pass. Host coverage: `game_rows_test`, `MapRowDetailsTests`, and EMF's
`test_game_markers` / `test_types`.

## Current pointer (native optional tail, 0.2.0-dev.32.23)

`KilnMapApi.cursor(double* x, double* z)` (slot offset 80, table size at least 88) projects the current OS pointer in
foreground game-window client pixels through the latest map rectangle, viewport and UI scale. It reads no game memory
and installs no additional hooks: capability `map.view` gates the existing frame capture. Any thread. `KILN_OK` writes
world metres; `NOT_FOUND` leaves outputs untouched for a closed or >120 ms-old frame, a changed session, no foreground
pointer, or a point outside the world/known clip. Null outputs give `INVALID_ARGUMENT`; a server or unavailable map
capture gives `UNAVAILABLE`. `view().cursor_*` remains the game's cursor **at the frame**, unchanged.

C#: `Map.CursorPosition` is the thin nullable counterpart (mod API 0.2.47); height is zero, not a ground lookup.
Host evidence: `ui_map_test.cpp` cursor cases, `MapCursorTests`, and EMF `map_test.cpp::test_current_cursor`.

## Exact explored-map extent (native optional tail, 0.2.0-dev.32.23)

`KilnMapApi.fog_extent(KilnMapFogExtent*)` (offset 88, table size at least 96) returns the unrounded east/north
world extent from the explored map's `float2` size, captured alongside `fog()` at the UI tick. This is not
`width * texel_metres`, which includes the eastern tile's padding. The read uses `map.fog`'s existing measured-build
qualification and its captured second-float offset; other layouts yield no extent, never a guessed width.
Evidence for the header: [creative-mode-146.md, Part 3.1](../../re/creative-mode-146.md#1-map-reveal-client-only).

Any thread. Set the 24-byte record's size first. `KILN_OK` copies the extent and client session. `NOT_FOUND` means no
current-session extent was captured, `UNAVAILABLE` a server/unavailable fog read, and `INVALID_ARGUMENT` a null or short
output. Failure leaves output untouched; a larger record keeps its tail. C#: the thin `MapFog.WorldExtent` returns a
nullable `Vector2` (X east, Y north). Existing `KilnMapFog` and `MapFogGrid` members keep their contracts and layouts.
Host evidence: `ui_map_native_test.inc` unrounded-width case, `map_test::test_fog_extent`, and `MapCursorTests` extent case.

## Native server map actions (`kiln.map.actions`, 0.2.0-dev.32.23)

The independent v1 table in `native/core/abi/services/kiln_map_actions.h` changes no existing slot. Native API reference:
[generated native rows](../../../agent/skills/kiln-modding/references/api-index/native.md).

| Function | Contract |
|---|---|
| `set(owner, spec, callback, user)` | Copy the id, display name and hold duration; add or replace only this owner's id. A missing/empty display name uses the id, never null. Any thread. |
| `remove(owner, id)` | Remove only that owner's id; `NOT_FOUND` for none, `REVOKED` for a retired owner. Any thread. |
| `visit(visitor, user, revision)` | Snapshot declarations in registration order with a revision; visitor outside the lock, strings borrowed only during the call. A null visitor reads just the revision. Any thread. |
| `dispatch(owner, id, request)` | Trusted host bridge: synchronous guarded callback, only on the current server world's tick thread; checks live owner/id, nonzero player and finite x/z. A fault removes that registration alone. No callback on refusal. |

The service reads no game memory and needs no new sigdb qualification. Its `kiln.map.actions` capability row says
whether its table is present on either side. Owner retirement removes all its declarations. There is no count cap.
An id is 1–48 ASCII letters/digits/underscore/dot/dash/colon, matching the existing action wire field.

Kiln.Map bridges native actions into its existing `MapActionServer.Serve`: identity is the authenticated network sender
(or the host's own player), never fields a player claims. The existing shared 20 requests per player per ten seconds
is remote-input flood protection, not a registration limit. Native handlers choose their own permission policy.
The bridge uses a reserved `native-map:<owner in hex>` route, so an arbitrarily long owner name never exceeds the
64-byte wire field and cannot collide with a managed mod's manifest namespace.

`kiln:map.actions` v1 sends declarations one per message plus a final commit marker, in registration order, with no
count cap. A partial/out-of-order snapshot never replaces the last complete list. Display labels alone are cut at a
whole UTF-8 character to the wire's 512-byte field; ids and callback labels are unchanged. Removed declarations and
owner retirement advance the revision; new peers receive the current snapshot. Disconnect/world stop clears it.
The client uses the first declaration's hold, as EMF does, and routes completion through `kiln:map` v1. Both peers
need this Kiln bridge; it does not speak EMF's map-action protocol.

Shift-left over a fresh map owns the press and its eventual release. A ring fills at the original world point. Early
release, another map/session, map closure, focus loss, ownership loss, input capture and world teardown cancel without
calling the server action. Completion happens once and the release stays owned. The request is posted to the client
thread, then the host's server service tick (or authenticated network transport); no game callback runs on the window
or render thread. Existing C# `MapActions.Handle`/`Run` remain unchanged. A public programmable held-gesture definition
is a follow-up rather than a thin service wrapper; no public C# API was changed here.

Host evidence: `native/core/tests/test-map-actions.sh` (C11 header, production service and fault boundary),
`native/plugins/emf/tests/actions_test.cpp` (production EMF adapter and registry), and
`managed/tests/Kiln.Map.Tests/NativeActionsTests.cs` (authenticated dispatch, chunks and hold lifecycle).
No Windows/game/client drawing or multiplayer run has been performed for this addition.
