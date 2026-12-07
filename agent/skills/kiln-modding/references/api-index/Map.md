# Map (Kiln.Map)

## Map `0.2.33` — The game's world map on this client: whether it is open, its view (centre, zoom, conversions between the screen and the world) and the clicks on it.
- `static AddLayer(MapLayerOptions options, MapLayerDrawHandler draw) -> MapLayer` `0.2.49` — Adds a layer owned by the calling mod: Kiln calls `draw` each frame the map shows it.
- `static Available { get; } -> bool` — The map view is read on this client (capability `map.view`).
- `static CanControl(MapOperation operation) -> bool` `0.2.39` — `operation` is available on this game build and Kiln.
- `static CanSetZoomSteps { get; } -> bool` `0.2.41` — `Map.SetZoomSteps` works here (capability `map.zoom`).
- `static CenterOn(WorldPosition position, int? zoomStep = null, MapScreen screen = default(MapScreen)) -> Task<MapControlResult>` `0.2.39` — Centres the map that shows on `position` with the map's own focus, the one the game's map uses to show a marker: the...
- `static Clicked -> Action<MapClick>?` — A click with any mouse button on the open map (on its visible part), on the game's main thread after the click.
- `static Close() -> Task<MapControlResult>` `0.2.39` — Closes the map that shows now, with the game's own close: as if the player pressed Escape (the game's close sound...
- `static Close(MapScreen screen) -> Task<MapControlResult>` `0.2.39` — Closes the map only while `screen` still shows (a handle from `Map.State` or a click's `MapView.Screen`): once the...
- `static ControlUnavailableReason(MapOperation operation) -> string` `0.2.39` — Why `operation` is not available here ("" when it is).
- `static CursorPosition { get; } -> WorldPosition?` `0.2.47` — The current foreground game-window pointer on the open map, in world metres (height zero), or null outside the...
- `static GameMarkersAvailable { get; } -> bool` `0.2.40` — This game build's map hover is read here: `MapView.GameMarker` names the game's marker under the cursor while the...
- `static GameMarkersUnavailableReason { get; } -> string` `0.2.40` — Why `Map.GameMarkersAvailable` is false ("" when it is true).
- `static IsOpen { get; } -> bool` — The game's world map is open now (the M screen or the in-game menu's map tab).
- `static LayersAvailable { get; } -> bool` `0.2.49` — Map layers draw on this client and game version (capability `map.layers`).
- `static LayersUnavailableReason { get; } -> string` `0.2.49` — Why `Map.LayersAvailable` is false, in plain words; "" when it is true.
- `const MaxZoomSteps = 32 -> int` `0.2.41` — The largest number of scales `Map.SetZoomSteps` takes.
- `static Open(MapScreenKind kind = MapScreenKind.Standalone) -> Task<MapControlResult>` `0.2.39` — Opens the map as the game's own UI asks for a screen: `MapScreenKind.Standalone` as the map key opens it...
- `static SetZoomSteps(params float[] scales) -> IDisposable` `0.2.41` — Gives the map other zoom steps than the game's (its own are 2, 4, 8 and 16 on the measured builds, in the game's...
- `static State { get; } -> MapState` `0.2.39` — The map's screen state of the last UI frame (see `MapState`).
- `static SwitchTab(MapMenuTab tab, MapScreen screen = default(MapScreen)) -> Task<MapControlResult>` `0.2.39` — Switches the in-game menu (also the map key's map) to `tab`, as the game's own tab keys do; with `screen` only while...
- `static View { get; } -> MapView?` — The map's view now, in the game window's client pixels, or null while it is not open (or not `Map.Available`).

## MapActionRequest `0.2.33` — A map action as the server got it: who asked, and the click's context.
- `MapActionRequest(string Action, string Mod, EntityId Player, string PlayerName, ulong AccountId, WorldPosition Position, MapMarkerRef? Marker, string? Argument)`
- `AccountId { get; init; } -> ulong` — The game's account id of the player (0 when unknown).
- `Action { get; init; } -> string` — The action's id.
- `Argument { get; init; } -> string?` — The entry's `MapMenuEntry.Argument`, or null.
- `FindGround(double fromHeight = 1500) -> WorldPosition?` — The first downward air-to-solid voxel crossing below `fromHeight`, down to Y=-200.
- `FindGroundAsync(double fromHeight = 1500, TimeSpan? timeout = null) -> Task<WorldPosition?>` — `MapActionRequest.FindGround`, with a load and retries when the column is unresolved.
- `Height { get; init; } -> double?` — The height the client knew there (a marker's), or null.
- `Hosted { get; init; } -> bool` — The game is hosted by the player who asked: client and server are this process.
- `Marker { get; init; } -> MapMarkerRef?` — The Kiln marker that was under the cursor, or null.
- `Mod { get; init; } -> string` — The mod the action is of (the one that registered it, and whose entry asked).
- `OfferCheck { get; init; } -> bool` `0.2.45` — Kiln asks whether to offer the action to this player (`MapActions.Offer`), not to run it: there is no click yet, so...
- `Player { get; init; } -> EntityId` — The player who asked: the sender's own player entity on the server world (from its connection, never from the message).
- `PlayerName { get; init; } -> string` — The player's name.
- `Position { get; init; } -> WorldPosition` — The clicked world position (height 0 unless `MapActionRequest.Height` is known).
- `SteamId { get; init; } -> ulong` `upcoming` — The asking player's SteamID64, 0 when unknown (kiln.players cannot say, or the player has no entry yet).
- `TimeLeft { get; } -> TimeSpan` — How long the client still waits for the answer (its limit is 10 seconds from the request, less a second's margin for...

## MapActionResult `0.2.33` — A map action's answer.
- `MapActionResult(MapActionStatus Status, string? Reason)`
- `static Done(string? message = null) -> MapActionResult` — Done, with an optional message for the player.
- `static Fail(string reason) -> MapActionResult` — Failed, with the reason.
- `Message { get; init; } -> string?` — A line the action sends back with an ok (shown by the mod's `MapMenuEntry.OnResult`), or null.
- `Ok { get; } -> bool` — It ran (`MapActionStatus.Ok`).
- `Reason { get; init; } -> string?` — Why it was refused or failed, in words for the player; null when ok.
- `static Refuse(string reason) -> MapActionResult` — Refused, with the reason the player sees.
- `Status { get; init; } -> MapActionStatus` — Ok, refused or failed.

## MapActions `0.2.33` — Map actions: the server half of a map menu entry.
- `static Handle(string id, MapPermission permission, Func<MapActionRequest, MapActionResult> handler) -> IDisposable` — Declares the map action `id` of the calling mod on the server: `permission` is checked first, then `handler` runs...
- `static Handle(string id, MapPermission permission, Func<MapActionRequest, Task<MapActionResult>> handler) -> IDisposable` — Like `MapActions.Handle` for a handler that waits (a teleport): its task's result is the answer (the 10-second limit...
- `const MaxActionsPerMod = 64 -> int` — Not used since 0.2.0-dev.32.17: Kiln does not limit how many map actions a mod declares.
- `const MaxArgumentBytes = 512 -> int` — The most UTF-8 bytes of `MapMenuEntry.Argument`: the size of that field in the request a player's game sends...
- `static MenuTrigger { get; } -> MapTrigger?` `0.2.45` — The trigger this server sends for Kiln's map menu (`MapActions.SetMenuTrigger`), or null: none is held.
- `static Offer(string id, MapOffer offer) -> IDisposable` `0.2.45` — Offers the calling mod's map action `id` as an entry in the map menus of its players.
- `static OfferProvider(string id, Func<MapActionRequest, IReadOnlyList<MapOffer>?> children) -> IDisposable` `0.2.45` — Adds a submenu to the calling mod's offer `id`, made on the server each time a player opens a menu where the offer...
- `static RefreshOffers(EntityId? player = null) -> void` `0.2.45` — Checks every offer's permission again and sends what changed, for `player` or, with null, for every player.
- `static Run(string id, MapClick click, string? argument = null) -> Task<MapActionResult>` — Runs the calling mod's map action `id` on the server with `click`'s context.
- `static SetMenuTrigger(MapTrigger trigger) -> IDisposable` `0.2.45` — Sets what opens Kiln's map menu in this server's players' games, where no mod in that game moved the game's own map...

## MapActionStatus `0.2.33` — How a map action ended.
enum: Ok, Refused, Failed

## MapButton `0.2.33` — A mouse button on the map.
enum: Left, Right, Middle, Back, Forward

## MapClick `0.2.33` — A click on the world map: which button, where in the world, the marker under the cursor if any, and the map's view at the time.
- `MapClick(MapButton Button, KeyMods Mods, Vector2 Pixel, WorldPosition Position, MapMarkerRef? Marker, MapView View)`
- `Button { get; init; } -> MapButton` — The mouse button.
- `Height { get; init; } -> double?` — The ground's height there when it is known (the marker's height on a marker), else null: the map is a view from...
- `Marker { get; init; } -> MapMarkerRef?` — The Kiln marker under the cursor, or null.
- `Mods { get; init; } -> KeyMods` — Ctrl, Shift and Alt held at the press.
- `OnGround { get; } -> bool` — The click was on no Kiln marker (`MapClick.Marker` null).
- `OpenedMenu { get; init; } -> bool` — Kiln's map menu took this click: a plain right-click the game did not get (a mod cancelled or moved the game's map...
- `Pixel { get; init; } -> Vector2` — The cursor in the game window's client pixels.
- `Position { get; init; } -> WorldPosition` — The world position under the cursor (height 0: see `MapClick.Height`); on a marker, the cursor's position, not the...
- `ReachedGame { get; init; } -> bool` — The game got this press as without Kiln.
- `View { get; init; } -> MapView` — The map's view at the press.

## MapControlRefusal `0.2.39` — Why a map control did nothing.
enum: None, Unavailable, NotOpen, StaleScreen, StaleSession, Busy, InputHeld, NotSeen, Closing, NotInGame, NotOnClient, WrongThread, QueueFull

## MapControlResult `0.2.39` — The end of a map control: done, or refused with the reason (nothing happened then).
- `MapControlResult(MapOperation Operation, MapControlRefusal Refusal, string Message)`
- `Message { get; init; } -> string` — What happened, or why not, in words (never null).
- `Ok { get; } -> bool` — It was done.
- `Operation { get; init; } -> MapOperation` — What was asked.
- `Reason { get; } -> string?` — Why not (the message, else the refusal), or null when it was done.
- `Refusal { get; init; } -> MapControlRefusal` — `MapControlRefusal.None` when it was done.

## MapEntryState `0.2.33` — Whether an entry shows, and whether it can be chosen.
- `MapEntryState()`
- `MapEntryState(bool Visible, bool Enabled, string? Reason)`
- `static Disabled(string reason) -> MapEntryState` — Shown greyed out with `reason`.
- `Enabled { get; init; } -> bool` — It can be chosen (a disabled entry shows greyed, with `Reason` as its tooltip).
- `static Hidden { get; } -> MapEntryState` — Not shown at all.
- `Reason { get; init; } -> string?` — Why it is disabled, shown to the player; null when enabled.
- `static Shown { get; } -> MapEntryState` — Shown and enabled.
- `Visible { get; init; } -> bool` — It shows in the menu.

## MapFog `0.2.41` — The explored map (the game's fog of war) on this client: read it, reveal a disc of it, and scale the range the game reveals round the player.
- `static CanRead { get; } -> bool` — The explored map can be read here (capability `map.fog`).
- `static CanReveal { get; } -> bool` — `MapFog.Reveal` and `MapFog.ScaleDiscoveryRange` work here (capability `map.fog.reveal`).
- `static DiscoveryRangeScale { get; } -> float` — The scale of the game's discovery range in force (1: the game's own; see `MapFog.ScaleDiscoveryRange`).
- `static Grid { get; } -> MapFogGrid?` — The explored map's grid now, or null without a client world (the main menu, loading) or where it is not read...
- `const MaxRangeScale = 64 -> float` — The largest `MapFog.ScaleDiscoveryRange` scale.
- `const MaxReadSide = 4096 -> int` — The largest side of one `MapFog.Read`, in texels.
- `const MaxRevealRadius = 512 -> double` — The largest `MapFog.Reveal` radius in metres (one disc, one call of the game's discover; a larger area is several...
- `const MinRangeScale = 0.0625 -> float` — The smallest `MapFog.ScaleDiscoveryRange` scale.
- `static Read() -> MapFogMask?` — A copy of the whole explored map now (a few hundred KB at most), or null without a client world.
- `static Read(WorldPosition center, double radius) -> MapFogMask?` — A copy of the square of the explored map round a disc (the texels it touches), or null without a client world.
- `static Read(int column, int row, int width, int height) -> MapFogMask?` — A copy of the texels of columns [`column`, + `width`) and rows [`row`, + `height`) of `MapFog.Grid` (texels off the...
- `static Reveal(WorldPosition center, double radius) -> Task<MapFogRevealResult>` — Reveals a disc of the explored map with the game's own discover, as the player walking there would: the player's...
- `static ScaleDiscoveryRange(float scale) -> IDisposable` — Scales the range the game reveals round the local player at each step (the game's own discovery range times `scale`)...
- `static UnavailableReason { get; } -> string` — Why reading or revealing is not available here ("" when both are).
- `static WorldExtent { get; } -> Vector2?` `0.2.47` — The unrounded explored-map extent, X east and Y north in metres, or null before a current-session native extent is...

## MapFogGrid `0.2.41` — The explored map's grid: square texels of `MapFogGrid.TexelMetres`, `MapFogGrid.Width` east by `MapFogGrid.Height` south, row 0 at the map's north edge (as the map...
- `MapFogGrid(ulong Session, double TexelMetres, double WorldDepth, int Width, int Height, int TileTexels)`
- `CenterOf(int column, int row) -> WorldPosition` — The world position at the middle of a texel (height 0).
- `Contains(int column, int row) -> bool` — The texel is on the grid.
- `Height { get; init; } -> int` — Texels south (rows).
- `Session { get; init; } -> ulong` — The client session it is of.
- `TexelMetres { get; init; } -> double` — Metres a texel's side.
- `TexelOf(WorldPosition position) -> (int Column, int Row)` — The texel a world position lies in (it may be outside the grid: see `MapFogGrid.Contains`).
- `TileTexels { get; init; } -> int` — Texels a tile's side.
- `Width { get; init; } -> int` — Texels east (columns).
- `WorldDepth { get; init; } -> double` — Metres the map covers north: row 0's north edge is at Z = this.

## MapFogMask `0.2.41` — A copy of the explored map (or of a part of it) at one moment: one byte a texel, 0 unexplored to 255 explored (the game paints soft edges).
- `Column { get; } -> int` — The grid column of this copy's first column.
- `ExploredFraction(byte threshold = 64) -> double` — The share of this copy's texels at least `threshold`, from 0 to 1.
- `const ExploredThreshold = 64 -> byte` — The value at or above which `MapFogMask.IsExplored` counts a texel explored by default (a quarter: Worst Map's...
- `Grid { get; } -> MapFogGrid` — The grid it is of.
- `Height { get; } -> int` — Rows in this copy.
- `IsExplored(WorldPosition position, byte threshold = 64) -> bool` — The texel under a world position is at least `threshold` (default `MapFogMask.ExploredThreshold`).
- `Row { get; } -> int` — The grid row of this copy's first row.
- `Texels { get; } -> ReadOnlySpan<byte>` — The texels, row by row (north first), `MapFogMask.Width` bytes a row.
- `this[int column, int row] { get; } -> byte` — The texel at a grid column and row; 0 outside this copy.
- `ValueAt(WorldPosition position) -> byte` — The texel under a world position (0 outside this copy).
- `Width { get; } -> int` — Columns in this copy.

## MapFogPlacement `0.2.49` — Where a map layer draws against the explored-map fog.
enum: BelowFog, AboveFog

## MapFogRefusal `0.2.41` — Why a `MapFog.Reveal` did nothing.
enum: None, Unavailable, NotInWorld, StaleSession, NotSeen, NotOnClient, WrongThread, QueueFull

## MapFogRevealResult `0.2.41` — The end of a `MapFog.Reveal`: painted, or refused with the reason (nothing was painted then).
- `MapFogRevealResult(MapFogRefusal Refusal, string Message)`
- `Message { get; init; } -> string` — What happened, or why not, in words (never null).
- `Ok { get; } -> bool` — The game painted the disc.
- `Reason { get; } -> string?` — Why not (the message, else the refusal), or null when it was painted.
- `Refusal { get; init; } -> MapFogRefusal` — `MapFogRefusal.None` when the game painted the disc.

## MapGameMarker `0.2.40` — One of the game's own markers on the world map: the one under the game's mouse cursor in a frame (`MapView.GameMarker`).
- `DisplayName { get; } -> string` — The marker's name for players, never null or empty: the game's own text of `MapGameMarker.NameTag` in the game's...
- `DisplayNameSource { get; } -> DisplayNameSource` — Where `MapGameMarker.DisplayName` came from.
- `Height { get; } -> double?` — The marker's height (`MapGameMarker.Position`'s y) when the game keeps one, else null (the game keeps 0 for a marker...
- `Icon { get; } -> MarkerIcon` — Its marker type, the same ids as `Icons` (`MarkerIconInfo.Icon`).
- `MarkerId { get; } -> uint` — The game's id of the marker (a hash the game keeps with it; 0 for some).
- `NameTag { get; } -> uint` — The game's text tag of the marker's name, or 0 when the entry names none.
- `Position { get; } -> WorldPosition` — Where the game keeps the marker, metres, with its height (`WorldPosition.Y`; 0 where the game keeps none: see...

## MapGameMarkerAction `0.2.41` — What a `MapGameMarkerRule` does.
enum: Hide, Show, Retype

## MapGameMarkerDetail `0.2.47` — A game-map marker with its entity identity and a nonempty display name, from the same native snapshot.
- `DisplayName { get; } -> string` — Never null or empty: localized game text, catalog name, then a derived readable name.
- `Entity { get; } -> EntityId` — The associated entity, or `EntityId.None` when it has none.
- `Marker { get; } -> MapGameMarkerRow` — The game's original row and any presentation rules applied to it.

## MapGameMarkerRow `0.2.41` — One of the game's own markers on its map at the last client step, as the game wrote it, with what the rules did to it.
- `MapGameMarkerRow(MarkerIcon Type, MarkerIcon ShownAs, MapGameMarkerVisibility Visibility, WorldPosition Position, uint LocaId)`
- `DisplayName { get; } -> string` — Its name for players: the game's text of `MapGameMarkerRow.LocaId`, else its type's...
- `DisplayNameSource { get; } -> DisplayNameSource` — Where `MapGameMarkerRow.DisplayName` comes from.
- `LocaId { get; init; } -> uint` — The game's text id of its name (0: none); `MapGameMarkerRow.DisplayName` reads it.
- `Position { get; init; } -> WorldPosition` — Where it is.
- `Removed { get; init; } -> bool` — A rule took it off the map (`MapGameMarkerAction.Hide`, or a hidden marker no `MapGameMarkerAction.Show` rule keeps).
- `Retyped { get; init; } -> bool` — A `MapGameMarkerAction.Retype` rule draws it as `MapGameMarkerRow.ShownAs`.
- `ShownAs { get; init; } -> MarkerIcon` — The type it is drawn as (`MapGameMarkerRow.Type` unless `MapGameMarkerRow.Retyped`; `MarkerIcon.None` when...
- `ShownByRule { get; init; } -> bool` — A hidden marker a `MapGameMarkerAction.Show` rule draws.
- `Type { get; init; } -> MarkerIcon` — The type the game wrote.
- `TypeDisplayName { get; } -> string` — The name of its type ("Well Plant"): the game's text where it has one, else made from its icon's name.
- `Visibility { get; init; } -> MapGameMarkerVisibility` — The game's visibility of it.

## MapGameMarkerRule `0.2.41` — A rule for one type of the game's own map markers: `MapGameMarkerRule.Hide`, `MapGameMarkerRule.Show` or `MapGameMarkerRule.Retype`.
- `Action { get; } -> MapGameMarkerAction` — What it does.
- `DrawAs { get; } -> MarkerIcon` — `MapGameMarkerAction.Retype`: the type whose icon is drawn; else `MarkerIcon.None`.
- `static Hide(MarkerIcon type) -> MapGameMarkerRule` — The type's markers are not drawn on the map.
- `static Retype(MarkerIcon type, MarkerIcon drawAs) -> MapGameMarkerRule` — The type's markers are drawn with `drawAs`'s icon (a type of `Icons`).
- `static Show(MarkerIcon type, MapGameMarkerVisibility showAs = MapGameMarkerVisibility.Hint) -> MapGameMarkerRule` — The type's markers the game hides are drawn too, with `showAs`'s look (it needs `MapGameMarkers.CanShowHidden`...
- `ShowAs { get; } -> MapGameMarkerVisibility` — `MapGameMarkerAction.Show`: the look a hidden marker is drawn with.
- `Type { get; } -> MarkerIcon` — The marker type it is for (the game's type id, as `Icons` lists them).
- `TypeDisplayName { get; } -> string` — The name of `MapGameMarkerRule.Type` for players ("Well Plant"): the game's text where it has one, else made from...

## MapGameMarkers `0.2.41` — The game's own markers on its world map, on this client: rules that hide a type, draw it with another type's icon or show the markers the game hides, and the game's...
- `static Available { get; } -> bool` — `MapGameMarkers.Current` works here (capability `markers.game_rows`); the running build's visibility bytes are...
- `static CanShowHidden { get; } -> bool` — `MapGameMarkerAction.Show` rules draw the hidden markers here (capability `markers.game_hidden`).
- `static ClearRules() -> void` — Drops this mod's rules: the game's own markers come back at the next client step.
- `static Current { get; } -> IReadOnlyList<MapGameMarkerRow>` — The game's own markers on the map list at the last client step, as the game wrote them, with what the rules did...
- `static Details { get; } -> IReadOnlyList<MapGameMarkerDetail>` `0.2.47` — The same native snapshot with entity identities and nonempty display names.
- `const MaxRules = 256 -> int` — The most rules one mod may set.
- `static RulesAvailable { get; } -> bool` — Nonempty `MapGameMarkers.SetRules` works here: the rows, their per-build visibility translation, the shared...
- `static RulesUnavailableReason { get; } -> string` — Why nonempty rules (including Retype) are refused here, or "" when available.
- `static SetRules(IEnumerable<MapGameMarkerRule> rules) -> IDisposable` — Sets this mod's rules (replacing its earlier ones; none: `MapGameMarkers.ClearRules`), from the next client step...
- `static SetRules(params MapGameMarkerRule[] rules) -> IDisposable` — Sets this mod's rules (replacing its earlier ones; none: `MapGameMarkers.ClearRules`), from the next client step...
- `static UnavailableReason { get; } -> string` — Why the read-only rows are not available here ("" when they are).

## MapGameMarkerVisibility `0.2.41` — The game's visibility of one of its map markers.
enum: Hidden, Hint, Visible, Completed

## MapGameMenu `0.2.33` — The game's own menu on the world map: the "(Waypoint)" popup a right-click opens on empty map (Send Ping, Create Marker, Set Waypoint) and the one it opens on a marker.
- `static Opening -> Action<MapGameMenuOpening>?` — A press the game's map menu is about to get, on the visible map: the right button (with the modifiers of...
- `static Rebind(MapTrigger trigger) -> MapGameMenuBinding` — Moves the game's map menu to `trigger` for as long as the returned binding is held (and the mod is loaded): a...
- `static SetBy { get; } -> string?` — The id of the mod whose trigger applies now (`MapGameMenu.Trigger`), or null.
- `static Trigger { get; } -> MapTrigger?` — The trigger the game's map menu opens on now, or null: no mod asked, the game gets every right-click as without Kiln.

## MapGameMenuBinding `0.2.33` — A trigger a mod gave the game's map menu (`MapGameMenu.Rebind`).
- `Dispose() -> void` — Takes the trigger back.
- `Ok { get; } -> bool` — It was registered (it may still be overridden by a newer one: `MapGameMenu.SetBy`).
- `Reason { get; } -> string?` — Why not, or null.
- `Trigger { get; } -> MapTrigger` — The trigger this binding asks for.

## MapGameMenuOpening `0.2.33` — A press the game's map menu is about to get (`MapGameMenu.Opening`): cancel it and the game never sees that press, so its menu does not open.
- `Cancel() -> void` — The game does not get this press: its map menu does not open, and where the press is a plain right-click Kiln's own...
- `Cancelled { get; } -> bool` — A handler cancelled it (also one before this handler).
- `CancelledBy { get; } -> string?` — The id of the mod whose handler cancelled it first, or null.
- `Click { get; } -> MapClick` — The press: the button, the modifiers, the world position, the Kiln marker under the cursor and the view.

## MapLayer `0.2.49` — A mod's layer on the game's world map (`Map.AddLayer`).
- `ClearLayer() -> void` — Forgets every key of the layer and starts its next tile generation: Supply calls made with an older generation are...
- `DisplayName { get; set; } -> string` — The layer's name for players.
- `Dispose() -> void` — Removes the layer.
- `Fog { get; set; } -> MapFogPlacement` — Under the explored-map fog or over it.
- `IsDisposed { get; } -> bool` — The layer is gone: disposed, or its mod unloaded.
- `Opacity { get; set; } -> float` — 0 (invisible) to 1 (the pixels' own alpha); clamped to 0..1.
- `ReleaseTile(ulong key) -> void` — Forgets one key: `MapLayerFrame.DrawTile` says Missing from now on; Kiln recycles the GPU image once the GPU is done...
- `SortOrder { get; set; } -> int` — Lower draws under higher, within one fog placement.
- `Stats { get; } -> MapLayerStats` — The layer's tiles now (all zero once disposed, or where map layers do not draw).
- `Supply(ulong generation, ulong key, int width, int height, ReadOnlySpan<byte> rgba8, int stride = 0) -> MapSupplyResult` — Copies the pixels of `key` (the span may be reused at once) and queues them for upload.
- `Visible { get; set; } -> bool` — On or off: an off layer is not drawn and its handler is not called; its tiles stay.

## MapLayerDrawHandler `0.2.49` — A map layer's draw handler: on the game's main thread, in its UI frame, each time the map draws while it shows the layer (the map can draw more than once a frame).
- `Invoke(MapLayerFrame frame) -> void`

## MapLayerFrame `0.2.49` — What a layer's draw handler gets: the map's view in this frame and `MapLayerFrame.DrawTile`.
- `DrawTile(ulong key, MapWorldBounds bounds) -> MapTileResult` — Draws the tile `key` over `bounds` this frame: Kiln projects it onto the map, cuts it at the edge of the visible map...
- `Generation { get; } -> ulong` — The layer's tile generation now (from 1): pass it to `MapLayer.Supply` with the pixels painted for this frame.
- `InMenuTab { get; } -> bool` — The in-game menu's map tab, not the M map.
- `Layer { get; } -> MapLayer` — The layer being drawn.
- `PixelsPerMetre { get; } -> double` — Screen pixels per world metre now (0 when not known): for choosing a level of detail.
- `View { get; } -> MapView` — The map's view in this frame (the same type as `Map.View`).
- `VisibleWorld { get; } -> MapWorldBounds` — The part of the world the visible map shows now, in metres.

## MapLayerOptions `0.2.49` — How a new map layer looks (`Map.AddLayer`).
- `MapLayerOptions(string DisplayName)`
- `DisplayName { get; init; } -> string` — The layer's name for players, e.g. "Roads": shown wherever a mod or Kiln lists layers.
- `Fog { get; init; } -> MapFogPlacement` — Under the explored-map fog (the default) or over it.
- `Opacity { get; init; } -> float` — 0 (invisible) to 1 (the default: the pixels' own alpha): multiplies every pixel's alpha.
- `SortOrder { get; init; } -> int` — Within one fog placement, a lower number draws first (under higher numbers); equal numbers draw the older layer first.
- `Visible { get; init; } -> bool` — On (the default) or off: an off layer is not drawn and its handler is not called; its tiles stay.

## MapLayerStats `0.2.49` — A layer's tiles (`MapLayer.Stats`).
- `MapLayerStats(int Tiles, int Pending, long GpuBytes, long Uploaded, long Evicted)`
- `Evicted { get; init; } -> long` — Tiles evicted so far.
- `GpuBytes { get; init; } -> long` — GPU bytes the tiles hold.
- `Pending { get; init; } -> int` — Tiles waiting for upload.
- `Tiles { get; init; } -> int` — Tiles held (ready or pending).
- `Uploaded { get; init; } -> long` — Tiles uploaded so far.

## MapMarkerKind `0.2.33` — What kind of map marker a `MapMarkerRef` is.
enum: Kiln

## MapMarkerRef `0.2.33` — A marker under the cursor: a Kiln.Markers marker on the map (`MarkerSpec.Id` and the mod that set or sent it).
- `MapMarkerRef(string Id, string Owner, MarkerSource Source, MarkerIcon Icon, WorldPosition Position)`
- `Icon { get; init; } -> MarkerIcon` — Its map icon.
- `Id { get; init; } -> string` — The marker's id (`MarkerSpec.Id`), unique within `Owner`.
- `IsOwnedBy(string modId) -> bool` — The marker belongs to the mod `modId`.
- `Kind { get; init; } -> MapMarkerKind` — What kind of marker it is (Kiln markers only: the game's own marker under the cursor is `MapView.GameMarker`, since...
- `Owner { get; init; } -> string` — The id of the mod the marker belongs to (its namespace in Kiln.Markers: the mod that set it on this client, or the...
- `Position { get; init; } -> WorldPosition` — Where the map shows it (a marker that follows an entity: where it was at the click).
- `Source { get; init; } -> MarkerSource` — Set on this client (`MarkerSource.Local`) or sent by the server (`MarkerSource.Received`).

## MapMenu `0.2.33` — Kiln's menu at a right-click on the world map.
- `static Add(MapMenuEntry entry) -> MapMenuRegistration` — Adds a static entry for the calling mod.
- `static AddProvider(MapScope scope, Func<MapClick, IEnumerable<MapMenuEntry>?> entries) -> MapMenuRegistration` — Adds a provider for the calling mod: `entries` is called each time the menu opens on a spot in `scope`, with the...
- `static Close() -> void` — Closes Kiln's map menu if it is open.
- `static IsOpen { get; } -> bool` — Kiln's map menu is open now.
- `const MaxEntries = 128 -> int` — Not used since 0.2.0-dev.32.17: Kiln does not limit how many entries one menu shows.
- `const MaxEntriesPerMod = 32 -> int` — Not used since 0.2.0-dev.32.17: Kiln does not limit how many entries a mod shows in one menu.
- `const MaxRegistrationsPerMod = 64 -> int` — Not used since 0.2.0-dev.32.17: Kiln does not limit how many registrations a mod holds.
- `static ServerTrigger { get; } -> MapTrigger?` `0.2.45` — What the server this game is in set to open Kiln's map menu (`MapActions.SetMenuTrigger`), or null: it set none (or...

## MapMenuEntry `0.2.33` — One entry of Kiln's map menu.
- `MapMenuEntry(string Label, Action<MapClick>? OnSelect = null)`
- `Action { get; init; } -> string?` — A map action of the same mod to run on the server with the click when the entry is chosen (`MapActions.Handle`)...
- `Argument { get; init; } -> string?` — A string for `MapMenuEntry.Action` (`MapActionRequest.Argument`; at most 512 UTF-8 bytes).
- `Children { get; init; } -> IReadOnlyList<MapMenuEntry>?` — A submenu: choosing the entry opens these (its `MapMenuEntry.OnSelect` and `MapMenuEntry.Action` are not used).
- `Group { get; init; } -> string?` — The heading it is shown under (default: the mod's name).
- `Label { get; init; } -> string` — The text shown, any length (not empty unless `MapMenuEntry.LabelKey` is set); `MapMenuEntry.LabelKey` takes its...
- `LabelKey { get; init; } -> string?` — A key of the mod's locale files (`ModContext.Locale`): the text in the game's language is shown instead of...
- `OnResult { get; init; } -> Action<MapActionResult>?` — The action's answer (main thread).
- `OnSelect { get; init; } -> Action<MapClick>?` — Runs when the player chooses it, with the click (main thread).
- `Order { get; init; } -> int` — Its place within its group, smaller first (then the order entries were added).
- `Scope { get; init; } -> MapScope` — Where it applies (default anywhere).
- `State { get; init; } -> Func<MapClick, MapEntryState>?` — Asked when the menu opens (main thread): shown, hidden, or disabled with a reason.

## MapMenuRegistration `0.2.33` — A registration in Kiln's map menu (`MapMenu.Add`, `MapMenu.AddProvider`).
- `Dispose() -> void` — Removes it.
- `Ok { get; } -> bool` — It was added.
- `Reason { get; } -> string?` — Why not, or null.

## MapMenuTab `0.2.39` — A tab of the game's in-game menu (the tabbed screen the map is one tab of).
enum: None, Map, Journal, Crafting, Inventory, Character, Skills, Social, Other

## MapOffer `0.2.45` — An entry a server offers in its players' map menus (`MapActions.Offer`).
- `MapOffer(string Label)`
- `Argument { get; init; } -> string?` — The text the map action gets as `MapActionRequest.Argument` when this entry is chosen.
- `Children { get; init; } -> IReadOnlyList<MapOffer>?` — A submenu: choosing the offer opens these instead of running the action.
- `Group { get; init; } -> string?` — The heading it is shown under (default: the offering mod's name).
- `Label { get; init; } -> string` — The text shown.
- `LabelKey { get; init; } -> string?` — A key of the offering mod's locale files (`ModContext.Locale`).
- `Order { get; init; } -> int` — Its place among the entries of its heading, or of its submenu for a child: smaller first, then the order the offers...
- `Scope { get; init; } -> MapScope` — Where it applies (default anywhere).

## MapOperation `0.2.39` — A map control operation.
enum: Close, Open, SwitchTab, CenterOn

## MapPermission `0.2.33` — Who may run a map action: the check runs on the server before the handler, on the tick thread.
- `MapPermission(MapPermission original)`
- `static Admin { get; } -> MapPermission` — Server admins only (Kiln.Permissions: `Permissions.IsAdmin` of the player).
- `static AllOf(params MapPermission[] all) -> MapPermission` — Allowed when every one of `all` allows (the first refusal's reason).
- `static AnyOf(params MapPermission[] any) -> MapPermission` — Allowed when any one of `any` allows (else the first refusal's reason).
- `static AnyPlayer { get; } -> MapPermission` — Every player.
- `abstract Check(MapActionRequest request) -> string?` — Null when `request` may run, else the reason the player sees.
- `static Custom(Func<MapActionRequest, string?> check) -> MapPermission` — The mod's own check: `check` returns null to allow, else the reason.
- `static MarkerOwner(Func<MapActionRequest, EntityId?> ownerOf) -> MapPermission` — The owner of the marker the click was on: `ownerOf` says who owns it (the mod knows: a base's owner, its own...
- `static Node(string node) -> MapPermission` — Players who hold the permission node `node` (Kiln.Permissions; register it with `Permissions.Register`).

## MapRect `0.2.33` — A rectangle: `MapRect.X`, `MapRect.Y` its top-left corner.
- `MapRect()`
- `MapRect(float X, float Y, float Width, float Height)`
- `Bottom { get; } -> float` — The bottom edge.
- `Center { get; } -> Vector2` — The centre.
- `Contains(Vector2 point) -> bool` — `point` is inside (the right and bottom edges are outside).
- `Height { get; init; } -> float` — The height.
- `IsEmpty { get; } -> bool` — The rectangle has an area.
- `Right { get; } -> float` — The right edge.
- `Width { get; init; } -> float` — The width.
- `X { get; init; } -> float` — The left edge.
- `Y { get; init; } -> float` — The top edge.

## MapScope `0.2.33` — Where a map menu entry applies: empty ground, any marker, the registering mod's own markers, another mod's markers, markers with an icon, or anywhere.
- `static AnyMarker { get; } -> MapScope` — Any marker, whoever's it is.
- `static Anywhere { get; } -> MapScope` — Anywhere on the map: empty ground and every marker.
- `static Ground { get; } -> MapScope` — Empty ground: no marker under the cursor.
- `Icon { get; } -> MarkerIcon` — The icon of `MapScope.MarkerIcon`.
- `IdPrefix { get; } -> string?` — The id prefix of `MapScope.OwnMarkers` and `MapScope.MarkersOf`, or null.
- `static MarkerIcon(MarkerIcon icon) -> MapScope` — Markers drawn with the map icon `icon` (any mod's).
- `static MarkersOf(string modId, string? idPrefix = null) -> MapScope` — The markers of the mod `modId`, optionally only those whose id starts with `idPrefix`.
- `Matches(MapClick click, string? modId) -> bool` — Whether a click at `click` is in this scope for the mod `modId` (the mod that registered it: "own" markers are its).
- `static OwnMarkers(string? idPrefix = null) -> MapScope` — The registering mod's own markers (set by it on this client, or sent by its server half), optionally only those...

## MapScreen `0.2.39` — A handle of one showing of the map (or of the in-game menu): the client session and Kiln's counter of screens.
- `MapScreen()`
- `MapScreen(ulong Session, ulong Generation)`
- `Generation { get; init; } -> ulong` — Kiln's number of that showing (0: none).
- `IsNone { get; } -> bool` — This is `MapScreen.None`.
- `static None { get; } -> MapScreen` — No screen: a control given it acts on whatever shows when Kiln acts.
- `Session { get; init; } -> ulong` — The client session it showed in.

## MapScreenKind `0.2.39` — How the game shows its world map.
enum: None, Standalone, MenuTab

## MapState `0.2.39` — The map's screen state of the last UI frame: whether the map shows and how, the in-game menu's tab, the map's centre and zoom, and the screen's handle.
- `MapState(bool IsOpen, MapScreenKind Screen, MapMenuTab Tab, MapScreen Handle)`
- `CanZoom { get; init; } -> bool` — This game build's zoom steps are read here: `MapState.ZoomStep` while the map shows, and `Map.CenterOn` takes a zoom...
- `Center { get; init; } -> WorldPosition?` — The world position at the middle of the map (height 0), or null while it does not show.
- `Closing { get; init; } -> bool` — The map's menu is closing (Escape, its key, or `Map.Close`) and fades out.
- `Frame { get; init; } -> ulong` — The UI frame this is of (0: none yet).
- `Handle { get; init; } -> MapScreen` — The screen that shows (the map, else the in-game menu); `MapScreen.None` before the first UI frame.
- `InGame { get; init; } -> bool` — The game's InGame HUD shows (no screen over the game).
- `IsOpen { get; init; } -> bool` — The map shows.
- `Screen { get; init; } -> MapScreenKind` — How it shows.
- `Tab { get; init; } -> MapMenuTab` — The in-game menu's tab while the tabbed menu shows (also on another tab than the map), else `MapMenuTab.None`.
- `TabDisplayName { get; } -> string` — The menu's tab as words for players ("Map", "Journal", ...; "No menu" without one).
- `Zoom { get; init; } -> double?` — The map's zoom (the game's UI units per metre), or null while it does not show.
- `ZoomStep { get; init; } -> int?` — The map's zoom step: 0 is its widest view, `MapState.ZoomStepCount` - 1 its closest (Kiln orders the game's steps by...
- `ZoomStepCount { get; init; } -> int?` — How many zoom steps the map has (the game's zoom buttons step through them), or null as for `MapState.ZoomStep`.

## MapSupplyReason `0.2.49` — Why `MapLayer.Supply` deferred or refused.
enum: None, BadSize, BadStride, TooLarge, NotReady, OutOfMemory, LayerRemoved, BadKey, Stale, ShortBuffer, Busy

## MapSupplyResult `0.2.49` — `MapLayer.Supply`'s answer.
- `MapSupplyResult()`
- `MapSupplyResult(MapSupplyStatus Status, MapSupplyReason Reason)`
- `Accepted { get; } -> bool` — `MapSupplyResult.Status` is `MapSupplyStatus.Accepted`.
- `Reason { get; init; } -> MapSupplyReason` — Why it was deferred or refused (`MapSupplyReason.None` when accepted).
- `Status { get; init; } -> MapSupplyStatus` — Accepted, Deferred or Refused.

## MapSupplyStatus `0.2.49` — What `MapLayer.Supply` did.
enum: Accepted, Deferred, Refused

## MapTileResult `0.2.49` — What `MapLayerFrame.DrawTile` did with a tile.
enum: Drawn, Pending, Missing

## MapTrigger `0.2.33` — When the game's own map menu opens (`MapGameMenu.Rebind`), or Kiln's in a server's players' games (`MapActions.SetMenuTrigger`, since 0.2.0-dev.32.17): the right...
- `IsNever { get; } -> bool` — The game's map menu never opens from the mouse.
- `Matches(MapButton button, KeyMods mods) -> bool` — A press of `button` with `mods` is this trigger.
- `Mods { get; } -> KeyMods?` — The modifiers held with the right button, or null for `MapTrigger.Never`.
- `static Never { get; } -> MapTrigger` — Never: the game's map menu does not open from the mouse at all.
- `static RightClick { get; } -> MapTrigger` — A plain right-click (no Ctrl, Shift or Alt).
- `static RightClickWith(KeyMods mods) -> MapTrigger` — A right-click with exactly `mods` held (e.g. `KeyMods.Shift`).

## MapView `0.2.33` — The game's world map as one frame showed it on this client: where the world is on the screen, the part of it that shows, the zoom, and conversions between the game...
- `AgeMilliseconds { get; } -> long` — How old the view was when it was read, in milliseconds.
- `Center { get; } -> WorldPosition` — The world position at the middle of `MapView.Visible` (height 0).
- `ClientSize { get; } -> Vector2` — The game window's client size the pixels are of.
- `Frame { get; } -> ulong` — The game UI frame this view is of (it counts up while the game runs).
- `GameCursor { get; } -> WorldPosition?` — The world position under the game's own mouse cursor as the game kept it that frame, or null (a controller drives...
- `GameMarker { get; } -> MapGameMarker?` `0.2.40` — The game's own map marker under the game's mouse cursor in that frame (the one its hover card names), or null: no...
- `HasVisibleFrame { get; } -> bool` — `MapView.Visible` is the map's own frame (feature `map.view.clip`).
- `InMenuTab { get; } -> bool` — The map is the in-game menu's map tab (true) or the map screen M opens (false).
- `IsOnMap(Vector2 pixel) -> bool` — `pixel` shows the map: inside `MapView.Visible` and inside the world.
- `IsVisible(WorldPosition world) -> bool` — `world` shows on the map now (inside `MapView.Visible`).
- `MetresPerPixel { get; } -> double` — Metres per client pixel at this zoom.
- `MetresToPixels(double metres) -> float` — The distance on the screen, in client pixels, of `metres` on the map at this zoom.
- `PixelsPerMetre { get; } -> double` — Client pixels per metre at this zoom.
- `Screen { get; } -> MapScreen` `0.2.39` — The map's screen this view is of: a handle that `Map.Close` and the other map controls check, so they do nothing...
- `ScreenToWorld(Vector2 pixel) -> WorldPosition` — The world position under `pixel` (client pixels), anywhere on the plane, also off the map (height 0).
- `TryScreenToWorld(Vector2 pixel, out WorldPosition world) -> bool` — The world position under `pixel` when it is on the map: inside `MapView.Visible` and inside the world.
- `Visible { get; } -> MapRect` — Where the map shows, client pixels (the map's frame; the whole `MapView.WorldRect` where the game build gave Kiln no...
- `WorldDepth { get; } -> double` — Metres the map covers from south to north (z).
- `WorldRect { get; } -> MapRect` — The whole world on the screen, client pixels: its left edge is x 0 and its right edge `MapView.WorldWidth`; its...
- `WorldToScreen(WorldPosition world) -> Vector2` — The client pixel where `world` is on the map (its height is ignored).
- `WorldWidth { get; } -> double` — Metres the map covers from west to east (x).
- `Zoom { get; } -> double` — The game's zoom: its UI units per metre (larger is closer).

## MapWorldBounds `0.2.49` — An axis-aligned rectangle of the world in metres: x grows east, z grows north (the numbers of `WorldPosition` and `MapView`).
- `MapWorldBounds()`
- `MapWorldBounds(double MinX, double MinZ, double MaxX, double MaxZ)`
- `Depth { get; } -> double` — North to south, metres.
- `Intersects(MapWorldBounds other) -> bool` — The two rectangles overlap (edges that only touch do not).
- `IsValid { get; } -> bool` — All four edges are finite and the rectangle has an area.
- `MaxX { get; init; } -> double` — The east edge.
- `MaxZ { get; init; } -> double` — The north edge.
- `MinX { get; init; } -> double` — The west edge.
- `MinZ { get; init; } -> double` — The south edge.
- `Width { get; } -> double` — East to west, metres.
