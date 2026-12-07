# Render events: code every frame, drawing on screen and in the world

Client only. A mod subscribes to `RenderFrameEvent` and draws through it: shapes, text and images in pixels, and
markers, labels, lines, boxes and rings at world positions, projected with the camera the game renders with.
Forge: `RenderGuiEvent` (2D) and `RenderLevelStageEvent` (world). Sample: `mods/samples/RenderSample` (FPS counter,
compass, waypoints). Since 0.2.0-dev.30.3 a mod can also outline an entity's model with the game's own highlight
(`Ui.World.Outline`, [Outlines](#outlines-since-020-dev303)). Since 0.2.0-dev.32.14 it can capture the game's picture into a
texture of its own and draw images on planes in the world ([Render textures](#render-textures-since-020-dev3214)).

**Native owner retirement.** `owner_revoke` releases the owner's render-frame demand and cancels its UI frame callbacks
without waiting for calls already admitted. `acquire_frames` and `outline` return `KILN_ERR_REVOKED` for a retired owner.
Unsubscribe before revoking the owner and unloading native code to drain in-flight callbacks. Ownerless calls such as
`gpu_frames` are unaffected, and the API and service tables remain valid across a Greeneye generation's retirement.

| Layer | Where |
|---|---|
| C# | `managed/services/Kiln.Ui/Render.cs` (`RenderFrameEvent`, `RenderDraw`, `WorldDraw`, `RenderCamera`, `Render`), `RenderDispatch.cs`; outlines: `UiWorldOutline.cs` (`Ui.World`, `WorldOutline`, `OutlineOptions`) |
| C table | `native/core/abi/services/kiln_render.h` (`kiln.render` v9: drawing and camera, outlines appended in 0.2.0-dev.30.3, game-style text in 0.2.0-dev.32.2, through-walls model shapes (v5) in 0.2.0-dev.32.14, `image_quad` and render textures (v6) in 0.2.0-dev.32.14, world faces (v7) in 0.2.0-dev.32.16, the GPU frame clock (v8) in 0.2.0-dev.32.17, the outline flag `KILN_RENDER_OUTLINE_NO_SHAPES` (v9, no new member) in 0.2.0-dev.32.28), registered by `kiln-ui.dll` |
| Native | `native/services/ui/render.cpp`, projection `render_math.h`; outlines `outline.cpp`, `outline_core.h` |
| Camera hook | `sigdb/symbols/client.d/render.json` (feature `render.camera`); RE: [../re/client-render.md](../re/client-render.md#the-camera) |
| Outline hooks | `sigdb/symbols/client.d/outline.json` (feature `ui.world_outline`); RE: [../re/client-render.md](../re/client-render.md#highlight-groups-outlines) |
| Tests | `managed/tests/Kiln.Ui.Tests` (projection, budget, dispatch, `WorldOutlineTests`), the test kit's fake (`KilnHarness.Outlines`, [modding/unit-tests.md](modding/unit-tests.md#outlines)), `native/services/ui/tests/run.sh` (projection, outlines, host) |

## C#
```csharp
public sealed class Markers : Mod
{
    private UiImage? _pin;
    private WorldPosition _home = new(3790, 846, 1467);

    public override void OnLoad()
    {
        _pin = Ui.LoadImage("pin.png");                      // a PNG in the mod's folder
        Events.On<RenderFrameEvent>(OnFrame);                // or [Subscribe] private void OnFrame(RenderFrameEvent e)
    }

    private void OnFrame(RenderFrameEvent e)                 // the render thread, every frame
    {
        e.Draw.Text(10, 10, $"{e.Fps:F0} fps");             // pixels, top left
        if (!e.Camera.Valid) return;                         // menu, loading
        e.World.Marker(_home, Color.Orange);                 // skipped when behind the camera
        e.World.Label(_home, $"Home {e.World.DistanceTo(_home):F0} m");
        e.World.Circle(_home, 3, Color.Orange);              // a ring on the ground, cut at the camera
        if (!e.World.ToScreenClamped(_home, 40, out var edge, out var angle))
            e.Draw.Arrow(edge, angle, 16, Color.Orange);     // off screen: an arrow on the edge
    }
}
```

### `RenderFrameEvent`
| Member | What |
|---|---|
| `Frame`, `DeltaSeconds`, `Fps` | overlay frame number, seconds since the last frame (at most 0.25), smoothed frames per second |
| `Width`, `Height`, `Scale` | screen size in pixels, UI scale (multiply your pixel sizes by it) |
| `MenuOpen`, `Capturing`, `Screen` | the Kiln menu is open, a Kiln screen has the input, the game's screen (`GameScreen`) |
| `Camera` | `RenderCamera` for this frame (below) |
| `Draw` | `RenderDraw`: pixels, over everything, the game's menus included |
| `PlayHud` | `RenderDraw`: pixels like `Draw`, but nothing while a game menu covers the world (since 0.2.0-dev.32.2, below) |
| `PlayHudShown` | the play HUD shows this frame: `PlayHud` and `World` draw (since 0.2.0-dev.32.2) |
| `World` | `WorldDraw`: world positions; draws nothing over the game's menus (since 0.2.0-dev.31, below) |
| `WorldOverMenus` | `WorldDraw` that also draws over the game's menus (since 0.2.0-dev.31) |

`RenderDraw` (origin top left, y down, colours `Color`): `Line`, `Rect` / `FillRect` (rounding), `Circle` / `FillCircle`,
`Triangle` / `FillTriangle`, `Polyline` (closed or not), `FillPolygon` (convex), `Arrow(tip, angle, size)`,
`Text(x, y, text, color, size, TextAlign, TextStyle, middle)` (`Plain`, `Shadow`, `Outline`), `MeasureText`,
`Image(UiImage, x0, y0, x1, y1, tint)`, `ImageCentered`, and since 0.2.0-dev.32.14 `ImageQuad(image, a, b, c, d, tint)` (any
four corners, optionally with each corner's texture coordinates). Images come from `Ui.LoadImage` (a PNG file in the mod or
bytes) or a render texture (`RenderTexture.Image`) and show from the frame after loading; the mod's images are freed when it unloads.

`WorldDraw` (metres, x east, y up, z north): `Ready` (the camera is known), `DistanceTo`, `ToScreen(p, out pixel)`,
`ToScreenClamped(p, margin, out pixel, out angle)` (off screen or behind: on the edge, in its direction),
`Marker(p, color, size, MarkerShape)` (`Diamond`, `Circle`, `Square`, `Triangle`, `Cross`), `Label(p, text)`,
`Icon(p, image, size)`, `Line(a, b)`, `Box(min, max)` / `Box(center, size)`, `Circle(center, radius)`, and since
0.2.0-dev.32.14 `Image(image, center, right, up, width, height)` (an image on a plane, [Render textures](#render-textures-since-020-dev3214)). Points behind the
camera are not drawn; lines, boxes and rings are clipped to the near plane and viewport, so visible segments still show.

**Over the game's menus** (since 0.2.0-dev.31, GitHub issue #138): `e.World` submits nothing while one of the game's menus
covers the world: the map, the inventory and its tabbed menu, crafting (the player's, a station's, an NPC's, a production
station's screen), storage chests, the character screen, the journal, the skill tree, NPC dialog, the pause and settings
menus, and the main menu, loading, cinematic and credits screens. Its markers, labels, icons, lines, boxes and rings are
left out for that frame; `Ready`, `ToScreen`, `ToScreenClamped`, `DistanceTo` and the return values of `Marker`,
`Label` and `Icon` stay what they would be on the HUD, so a mod's own logic sees no difference. Kiln reads the game's screen
once per frame (`e.Screen` is that reading). On the HUD, in the text chat, on a screen Kiln does not know
(`ScreenKind.Other`) and while the screen is not known (no game-UI integration on this build, `ScreenKind.None`) it draws as
before. A mod that means to draw over a menu uses `e.WorldOverMenus` (the same calls); `e.Draw` (pixels) is never hidden.

**A HUD of your own** (since 0.2.0-dev.32.2): `e.PlayHud` is `e.Draw` with `e.World`'s rule. Its lines, shapes, text and images
are left out on the same screens, so a mod's HUD shows only while playing, not over the map or the inventory;
`MeasureText` measures the same either way. `e.PlayHudShown` is true on the frames it draws (the negation of
`e.Screen.CoversWorld`), for a mod that skips its own work when nothing would show. `HudLine.PlayHudOnly` does the same
for `Hud.Show` lines ([ui.md](ui.md#hud-and-toasts)).

### Game text styles

**Since 0.2.0-dev.32.2.** `RenderDraw.GameText(x, y, text, GameTextStyle, size, align)` uses a named game appearance:
`PlayerName`, `MapPlayerName`, `MapLabel`, `PlaceName`, `BossName`, `Title`, `Notice` or `Hint`. The style supplies the game's
regular/bold face, colours, uppercase, spacing, shadow and outline. For example, inside a frame handler:

```csharp
private void OnFrame(RenderFrameEvent e)
{
    e.Draw.GameText(e.Width * 0.5f, 80, "Welcome", GameTextStyle.Title, align: TextAlign.Center);
    e.Draw.GameText(24, 160, "Camp", GameTextStyle.MapLabel, size: 24);
}
```

Positions are **screen pixels**, but `size` is **UI units** of the font's em, as the game sizes its text: one em is
units * `min(e.Width / 1920, e.Height / 1080)` pixels. Do not multiply it by `e.Scale`. The default `size: 0` (or a
negative size) selects the game's style size: `PlayerName` and `Hint` use its small font size, `Title` its
caps-extra-large size, and the others their stored style sizes. `TextAlign.Left` (the default), `Center` and `Right`
place the corresponding horizontal edge or centre at x. The native renderer handles scaling; `MeasureText` still
measures the existing overlay font in pixels, not this game style.

`Capabilities.Is("ui.text_styles")` is true only when `kiln.render` has the styled-text tail. With an older native table,
a missing tail function, or `GameTextStyle.None`, `GameText` calls the existing `Text` with its default **white colour and
shadow**, keeping size and alignment. In that managed fallback, size is **pixels** (0 = overlay font size), not UI units.
If the native tail is present but the game style is unreadable or unknown, its separate plain fallback applies
([native details](#native-game-style-text)). Outlines are an eight-copy, one-pixel approximation, not the game's outline
shader; italic is not supported. Like every `RenderDraw` call, this draws only inside the current frame callback on its
render thread; outside it, or without the render service, it does nothing.

### `RenderCamera`
`Valid`, `Position`, `Rotation` (quaternion, camera space to world), `Forward` / `Right` / `Up`, `Heading` (degrees: 0
north, 90 east), `Pitch`, `FovY` (radians, vertical), `Near`, `Far`, `Distance` and `Pivot` (what the third-person
camera looks at: about the character's head), `ToCameraSpace(p)`, `Project(p, width, height, out pixel, out depth)`.
`Render.Camera` reads the latest one from any thread (key handlers, `Client.Tick`).

### `Render`
`Available`, `CameraAvailable`, `Camera`, `HandlerBudgetMs` (default 2), `Stats` (`Handlers`, `Frames`, `LastFrameMs`,
`MaxFrameMs`, `Disabled`, camera state), `FieldOfViewIsHorizontal` (a calibration switch for checking the projection on a
new game build; off).

## Threads
`RenderFrameEvent` is posted on the **game's render thread** (the thread that presents frames), inside Kiln's overlay
frame, not on the tick thread. It runs on the bus's subscriptions: `Events.On`, `[Subscribe]`, priorities, the handler
runs as its mod, and every subscription ends when the mod unloads. In a handler:
- read what your mod keeps (copies, immutable snapshots swapped whole); don't touch game state;
- act with `Client.Post` (client world, main thread) or `Context.Scheduler.Post` (server world when hosting);
- post other bus events with `Events.Enqueue` (`Events.Post` is for the tick thread and throws here); render frame events
  themselves cannot be reposted through either method;
- don't keep `e`, `e.Draw` or `e.World`: they are reused next frame. Drawing outside the handler does nothing.

Managed unsubscribe and unload do not wait for a handler that dispatch has already admitted. `OnUnload` can overlap
that final call, so use snapshots and coordinate disposal of resources you own.

A handler of a base class (`KilnEvent`) does not get render frames; subscribe to `RenderFrameEvent` itself.

## Cost
- Nobody subscribed: render events request no overlay frames. Existing Kiln windows and HUD can still request frames.
  The camera hook still copies the camera on client updates, and the subscription timer still checks periodically.
- Subscribed: one overlay frame per present. A frame in which nothing is drawn records no GPU work; drawing adds one
  render pass over the swapchain image (the same pass Kiln's HUD and windows use).
- Dispatch reuses cached subscription arrays; the overlay's frame demand follows subscriptions within a quarter second.

## Safety: the budget
Nothing can stop a handler that is running, so a slow one is turned off instead:
- over `Render.HandlerBudgetMs` (2 ms) in more than 60 of the last 120 frames (the first 30 calls have grace for JIT and
  initial uploads), or three calls of 100 ms or more, including warm-up and throwing calls;
- five exceptions (like the bus).
The handler is unsubscribed, the mod's log says why, and a toast names the mod. Other handlers keep running. Handler
times show in `Events.Diagnostics.Handlers` like any bus handler.

## Layers
Everything drawn here goes under Kiln's own windows, screens, HUD lines and toasts and over the game's picture,
including the game's HUD and menus. Handlers draw in priority order (a `High` handler's shapes are under a `Normal`
one's). Full-screen colour effects (`ScreenEffects`, [services/screen.md](services/screen.md)) are under all of it.

## The camera
The camera is the local player's view as the client writes it each frame (position, rotation, field of view), read by a
hook on the game's main thread (feature `render.camera`). Points drawn this way follow the scene; camera shake (a glider's
wobble) is not in it, so markers may tremble a little against the scene there. The camera expires 500 ms after its last
write, including when returning to the main menu or loading. On a game build where the camera is not found,
`Render.CameraAvailable` is false, `RenderCamera.Valid` stays false and world drawing does nothing; screen drawing still works.

## C (native plugins)
`kiln_render.h`: draw inside a kiln.ui frame callback (`kiln_ui.h` `subscribe_frame`); call `acquire_frames` so a frame
happens at every present while you draw. Before unloading, unsubscribe the frame callback with `ui->unsubscribe(sub)`
from your cleanup thread (outside callbacks), then call `r->release(frames)`. Unsubscribe cancels pending callbacks and
waits for an in-flight callback to finish; releasing frame demand alone does not unsubscribe it. These service handles
require explicit cleanup; core owner revocation does not remove them. A callback trying to unsubscribe a different
callback that is currently running gets `KILN_ERR_WRONG_THREAD`; retry from the cleanup thread.
```c
#define S(x) (KilnStr){x, sizeof(x) - 1}
const KilnUiApi* ui = api->service(S(KILN_UI_SERVICE), 1);
const KilnRenderApi* r = api->service(S(KILN_RENDER_SERVICE), 1);
r->acquire_frames(owner, &frames);
ui->subscribe_frame(owner, on_frame, NULL, &sub);
static void on_frame(const KilnUiFrame* f, void* user) {
    double home[3] = {3790, 846, 1467};
    float px[3];
    if (r->world_to_screen(home, f->width, f->height, px)) r->circle(px[0], px[1], 6, 0xFF9030FF, 0, 1, 1);
    r->text(10, 10, 0xFFFFFFFF, 0, KILN_RENDER_TEXT_SHADOW, S("hello"));
}
```
`camera(KilnRenderCamera*)` and `world_to_screen` work on any thread.

### Native game-style text

**Since 0.2.0-dev.32.2.** `kiln.render` v4 appends one member to the existing table (160 bytes, offset 152).
The managed game-style overload above wraps this member; it does not change markers or network formats.

```c
KilnResult (*text_styled)(uint32_t style, float x, float y, const char* text, float size_units, uint32_t flags);
```

Check `r->header.size >= offsetof(KilnRenderApi, text_styled) + sizeof(void*)` and `r->text_styled` before calling it,
just as for other appended members. Call it inside a `kiln.ui` frame callback, with NUL-terminated UTF-8 text and `x`, `y`
in screen pixels. The eight styles take the game's own regular/bold face, colours, uppercase, tracking, outline and shadow
from its UI bundle; Kiln reads and caches them on the same worker as the game palette, never during drawing.

| Style (`KILN_TEXT_STYLE_` prefix) | ID | Appearance | Default size in UI units |
|---|---|---|---|
| `PLAYER_NAME` | 1 | HUD player name | Bundle's small font size |
| `MAP_PLAYER_NAME` | 2 | Map player name | Stored style size |
| `MAP_LABEL` | 3 | Map marker label | Stored style size |
| `PLACE_NAME` | 4 | Map location name | Stored style size |
| `BOSS_NAME` | 5 | HUD boss name | Stored style size |
| `TITLE` | 6 | Menu title | Bundle's caps-extra-large font size |
| `NOTICE` | 7 | HUD celebration headline | Stored style size |
| `HINT` | 8 | Menu button hint | Bundle's small font size |

`size_units <= 0` selects that default; a positive value overrides it. The size is the font's em, as the game sizes its
text: `size_units * min(viewport_width / 1920, viewport_height / 1080)` pixels per em (Dear ImGui's own sizes are the
font's height, 1.2 ems for the game's Harmonique Display, so the renderer converts). It is **not** multiplied by Kiln's
`dpi_scale` or player look scale. A 24-unit style is 24 pixels per em at 1920×1080 and 32 at 2560×1440. Tracking adds
`spacing * pixel_size` between glyphs, using the same advances in alignment and drawing. Uppercasing covers ASCII and
Latin-1 letters only; other scripts are left unchanged. Glyph rasterization uses a bounded 1–512 pixel bake; sizes
outside that range scale its glyph quads and advances to the requested pixel size, rather than rounding a tiny bake to
zero or allocating a giant atlas glyph. This does not clamp the UI-unit size or change the size/scaling rule above.

Only `KILN_RENDER_TEXT_CENTER_X`, `CENTER_Y` and `RIGHT` affect styled text (`RIGHT` wins over `CENTER_X`). `SHADOW` and
`OUTLINE` flags are ignored: the style decides. Drawing order is shadow in its own colour at its offset scaled by the
viewport ratio, then outline, then fill. **Approximations:** outline uses eight copies at ±1 pixel and diagonals,
regardless of the game's stored `outlineSize`; this is not the game's outline shader. No italic font is selected.
Inactive properties use plain defaults: white fill, no outline/shadow, regular face, unchanged case, zero tracking, and
current font size if no size is active (except the three contextual defaults above).

`NONE` (0), an unknown ID, or a style not yet readable uses the existing plain `text` call with white fill and **no flags**.
In that fallback, positive size is the existing call's pixel size (capped at 512), non-positive size selects its current
font size, and alignment is not applied. `KILN_OK` includes this fallback and empty text; `KILN_ERR_WRONG_THREAD` means
outside a frame, and `KILN_ERR_INVALID_ARGUMENT` means NULL text or invalid/non-finite coordinates or size.

```c
if (r->header.size >= offsetof(KilnRenderApi, text_styled) + sizeof(void*) && r->text_styled)
    r->text_styled(KILN_TEXT_STYLE_TITLE, f->width * 0.5f, 80, "Welcome", 0, KILN_RENDER_TEXT_CENTER_X);
```

## Outlines (since 0.2.0-dev.30.3)
Client only. `Ui.World.Outline` lights an entity's model with the game's own highlight, the outline the game draws
around the building cursor's target. Use it to show the player which chests just received items, or where a searched
item lies. It is not drawing: there is no frame event, it works on any thread, and the outline stays until it ends.
GitHub issue #111 (thanks Fuzen777).

```csharp
public sealed class ChestGlow : Mod
{
    private static readonly OutlineOptions Filled = new()
    {
        Color = Color.Green, Pulse = true, Duration = TimeSpan.FromSeconds(8),
    };

    // on the client, when your server half says these chests just received items (a network message)
    private void OnFilled(IReadOnlyList<EntityId> chests)
    {
        if (!Ui.World.OutlinesAvailable) return;     // a server, an older Kiln, a game build without it
        foreach (var chest in chests)
            Ui.World.Outline(chest, Filled);         // ends by itself after 8 s
    }
}
```
Keep the handle when you end the outline yourself:
```csharp
_found?.Dispose();                                   // the previous search result
_found = Ui.World.Outline(target, new OutlineOptions { Priority = 10 });
// later (a tick, a key press): it shows from the next client step
if (_found is { State: OutlineState.Waiting, Reason: OutlineReason.NoModel }) Hud.Toast("Too far away to light up");
```
- `Ui.World.Outline(entity, options)` returns a `WorldOutline`. `Dispose()` takes the outline away; it is idempotent
  and never throws. `Ui.World.ClearOutlines()` takes away every outline of your mod. Your mod's outlines end when it
  unloads.
- The entity is the client world's: a replicated entity has the server's id, so the id your server half sends works.
- `Ui.World.OutlinesAvailable`: the row `ui.world_outline` is on and kiln.render has outlines. `Outline` throws
  `KilnUnavailableException` when it is off, `ArgumentException` for entity 0 or a colour with alpha 0, and
  `InvalidOperationException` when your mod holds 1024 outlines already.
- The outline shows from the next client step, not at once.

### `OutlineOptions`
| Member | What |
|---|---|
| `Color` | the colour; alpha must be above 0. Default `Ui.World.DefaultOutlineColor`, gold (255, 196, 64) |
| `Pulse` | the colour breathes (1.2 s period, 40 % to 100 % brightness) |
| `Priority` | among mods' outlines on the same entity: the highest wins; on a tie, the newest. When more than two colours are in use, the colours of the highest-priority outlines keep the two groups |
| `Duration` | null (the default): until disposed. Otherwise above zero and at most `uint.MaxValue` ms (`ArgumentOutOfRangeException`) |
| `ThroughWalls` | (0.2.0-dev.30.5, mod API 0.2.14) also seen through walls: Kiln draws its own screen-space silhouette on its UI layer every frame, projected with the camera world labels use, as a soft halo, a soft fill and an edge in `Color`, breathing with `Pulse`, ending with the outline. Its shape is `Silhouette`'s. Row `ui.world_outline.through_walls` (`Ui.World.ThroughWallsAvailable`); asking while it is off throws `KilnUnavailableException` with that row's reason. Only a `Shown` outline draws a silhouette; suppression and priority follow the normal outline |
| `Silhouette` | (since 0.2.0-dev.32.13) the through-walls silhouette's shape; no effect without `ThroughWalls`. `SilhouetteShape.Auto` (the default): the hull of the entity's own model, placed, turned and scaled as the game draws it, and the box while that shape is not known (being read, a model Kiln cannot read, or the row `ui.world_outline.mesh` off). `Box`: always the box, about 1.2 m wide and high at the entity's position (the look before 0.2.0-dev.32.13); since 0.2.0-dev.32.28 Kiln also tells kiln.render not to read the entity's model for the request (`KILN_RENDER_OUTLINE_NO_SHAPES`, on a kiln.render v9 or later), so a Box silhouette costs no model reads each client step. `Mesh`: only the model's shape, nothing while it is not known; asking for it while `Ui.World.MeshSilhouettesAvailable` is false throws `KilnUnavailableException` with the row's reason |
| `GlowIntensity` | (since 0.2.0-dev.32.13) how strongly the silhouette glows: its halo, fill and edge at this share of `Color`'s alpha. Above 0 and at most 1 (`ArgumentOutOfRangeException`), default 1. The game's highlight on the model is not changed |

### States
`WorldOutline.State` and `Reason` ask kiln.render at each read. `Active` is `State != Ended`. `ColorShared`: a
third colour is in use and this one shows with the nearest other colour.

| State | Reasons |
|---|---|
| `Waiting` | `Pending` (not applied yet, or no client world), `Outshone` (another outline on the entity wins), `NoModel` (no model instance now: hidden, not streamed in, a voxel model), `SwitchedOff` (the player's setting is `off`) |
| `Shown` | `None`: the model shows this outline's colour |
| `GameHighlight` | `None`: the game's own highlight (the building cursor's) or another tool's shows instead, for now |
| `Ended` | `Removed` (Dispose, ClearOutlines), `Despawned`, `WorldEnded` (left the game, joined another), `Expired` (the duration ran out), `ModUnloaded`, `Failed` (Kiln's hooks or its stage stopped; kiln.log says why) |

A waiting outline takes over when the reason goes away (the winner ends, the model streams in, the cursor moves on).

`WorldOutline.SilhouetteShown` (since 0.2.0-dev.32.13) is the through-walls silhouette the latest overlay frame drew:
`Mesh`, `Box`, or null for none. `SilhouetteReason` says why it was not drawn as asked: `None` (it was), `NotThroughWalls`,
`OutlineNotShown` (the outline waits, the game's highlight shows, or it ended), `ShapePending` (the model's shape is being
read: a client step or a few frames; `Auto` shows the box meanwhile), `NoMeshShape` (Kiln cannot read this model's shape;
`Auto` shows the box), `MeshUnavailable` (the row `ui.world_outline.mesh` is off; `Auto` shows the box) or `NotInView`
(the camera or the position is not known, or the shape is behind the camera or off the screen).
```csharp
// Find-style: a found chest pulses gold, seen through walls in its own shape
var found = Ui.World.Outline(chest, new OutlineOptions
{
    Pulse = true, Duration = TimeSpan.FromSeconds(30),
    ThroughWalls = Ui.World.ThroughWallsAvailable,   // Silhouette = Auto: the chest's shape, the box until it is known
    GlowIntensity = 0.8f,
});
```

### Limits
- **Two colours at once.** Kiln uses two of the game's highlight groups, Group1 and Group2, and colours them itself.
  Each distinct (colour, pulse) pair in use takes one; a third pair shares the group whose colour is nearest
  (`ColorShared`). Group3 and Group4 stay free for other tools. Which groups the game uses:
  [../re/client-render.md](../re/client-render.md#highlight-groups-outlines).
- **The game's highlight wins** over every mod outline, unless the player's kiln.json says
  `"ui": {"outlines": "mods-first"}`. `"off"` turns mod outlines off: requests are accepted and wait
  (`SwitchedOff`). The default is `"game-first"` ([client.md](client.md#kilnjson-per-side)). Another tool's highlight
  (Greeneye's Quick Deposit and Find, The Worst Map Mod) always shows instead, `"mods-first"` included: Kiln never
  takes a group it did not set, other than the building cursor's.
- **Through walls is Kiln's own silhouette.** The game draws its highlight with the model, so what stands in front of
  the entity hides it. `ThroughWalls` (0.2.0-dev.30.5) adds a screen-space silhouette instead: kiln.render v3 reads the
  entity's position (its RenderTransform, as world labels do) for that request at each client step (`outline_info`'s
  position, `KILN_RENDER_OUTLINE_THROUGH_WALLS`), Kiln.Ui projects a box at it and draws the hull over everything. It
  shows where the model is in view too, next to the game's highlight. Nothing is drawn while the camera or the position
  is not known, or a point is behind the camera.
- **The model's shape (since 0.2.0-dev.32.13).** For a shown through-walls outline, kiln.render v5 also reads the
  entity's model instance as the renderer holds it, once per client step: its pose and its model (the in-memory
  `keen::RenderModel`; sigdb feature `ui.world_outline.mesh` says where an instance keeps them, kiln.types gives every
  layout by name). Kiln.Ui decodes the model's positions once per model from its render data (the first LOD, 21-bit
  quantized positions; read from the game's content files on a worker, never on a frame), keeps its support points in 98
  directions, and every frame places them with the pose and draws their hull: the outline of the model's convex shape,
  turned and scaled as the game draws it. The managed cache retains at most 256 models, evicting completed,
  least-recently used entries; one worker handles at most eight queued/active decodes, with a resident blob of at most
  64 MiB. No file read, decode or worker join runs on a game/render thread. Failed reads can retry after five seconds.
  Leaving a world or unloading the last through-walls user retires queued work without waiting; work already reading
  cannot repopulate the retired cache. Native heads are also bounded to 256 targets; additional targets keep the box
  in `Auto`. Concave parts (the space under an arch, between a table's legs) are filled. An unsupported position format
  in any first-LOD mesh, an invalid/truncated vertex group or a mesh that cannot form a visible hull makes `Auto` keep
  the old box, never a partial silhouette. Render data that is not resident has no mesh shape (`NoMeshShape`). A guarded
  game-memory read fault switches only mesh silhouettes off (`ui.world_outline.mesh`, reason `faulted`); regular
  outlines and their boxes keep working. The approach follows
  GreeneyeDS' Quick Deposit and Find (MIT), whose "smooth silhouettes" draw the same hull ([CREDITS.md](../../CREDITS.md)).
  **A Box silhouette skips these reads (since 0.2.0-dev.32.28).** Kiln.Ui sends `KILN_RENDER_OUTLINE_NO_SHAPES` with a
  through-walls request whose `Silhouette` is `Box` (on a kiln.render v9 or later; an older kiln-core refuses an unknown flag, so
  it is not sent there, and the request is read as before): kiln.render reads no instance, resource, pose or model for it,
  `outline_shape` answers `KILN_RENDER_SHAPE_NONE`, and the position for the box is read as for any through-walls request. An
  entity another live request names with `Auto` or `Mesh` is still read, for that request.
  Not yet seen in a running game client. The silhouette follows the native outline's suppression and winner: only
  `Shown` draws, never `Waiting` or `GameHighlight`. Turning outlines off hides it too. New requests are refused with
  the `ui.world_outline.through_walls` capability's reason when that row is unavailable; existing requests draw no
  silhouette until it returns. Expiry, despawn, leaving the world and mod unload retire the silhouette automatically,
  without the mod reading `State` or disposing an ended handle.
- **Many at once.** Kiln reads up to 64 entities' models per client step, so a batch of hundreds lights up over a few
  steps. A model that is remade (or hidden) is noticed at the next step; one that appears later (streamed in, shown
  again) is found within 16 steps.
- **Models only.** Entities drawn through `ModelComponent` can be outlined: props, chests, stations, NPCs, creatures,
  dropped items. Voxel models and the terrain cannot (they wait with `NoModel`).
- **Client only.** On a dedicated server `OutlinesAvailable` is false. Nothing is installed for a player whose mods
  never ask: the first request puts kiln.render's hooks in, and they pass the game's colours through again once no
  request is left.
- Tests: the test kit fakes kiln.render's outlines ([modding/unit-tests.md](modding/unit-tests.md#outlines)).

### C table
Appended to `kiln.render` in v2; check `header.size >= offsetof(KilnRenderApi, outline_status) + sizeof(void*)`.
Every function works on any thread.

| Function | What |
|---|---|
| `outline(owner, entity, opts, out)` | a new request; `opts` is `KilnRenderOutline` (`size`, `rgba` 0xRRGGBBAA, `priority`, `flags` `KILN_RENDER_OUTLINE_PULSE`, `_THROUGH_WALLS` (v3 and later) and `_NO_SHAPES` (v9 and later, since 0.2.0-dev.32.28: with `THROUGH_WALLS`, no model shape is read for the request; check `header.version >= 9`, an older core refuses the flag), `duration_ms` 0 = until removed, `reserved` 0). `KILN_ERR_UNAVAILABLE` (a server, the feature off, the mechanism failed), `KILN_ERR_INVALID_ARGUMENT`, `KILN_ERR_BUFFER_TOO_SMALL` (1024 live requests per owner) |
| `outline_info(handle, out)` | `KilnRenderOutlineInfo`: `state` (`KILN_RENDER_OUTLINE_WAITING`, `_SHOWN`, `_GAME`, `_ENDED`), `reason`, `entity`, `group` (4 or 5, 0 when none), `merged`. Also after the request ended, until the owner's next `outline_clear` |
| `outline_remove(handle)` | ends one request |
| `outline_clear(owner)` | ends every request of the owner; call it when your plugin unloads |
| `outline_status(out)` | `KilnRenderOutlineStatus`: available, hooks in, the player's setting, counts, and `detail` (why it is off, in words) |
| `outline_shape(handle, out, head, cap)` | (v5, since 0.2.0-dev.32.13; check `header.size >= offsetof(KilnRenderApi, outline_shape_status) + sizeof(void*)`) a shown `THROUGH_WALLS` request's model shape: `KilnRenderOutlineShape` `state` (`KILN_RENDER_SHAPE_OK`, `_NONE`, `_OFF`, `_UNREADABLE`), the client `step`, the instance's `position` (metres), `rotation` (x y z w) and `scale`, `model_key` (changes with the instance's model) and `head_bytes`. With `head` non-NULL it also copies the model head: the `keen::RenderModel` as the game holds it, through the end of its root, `meshes` and `lods` (read it with kiln.types); `KILN_ERR_BUFFER_TOO_SMALL` when `cap` is short. Call it with `head` NULL per frame and read the head again when `model_key` changes |
| `outline_shape_status(out)` | `KilnRenderShapeStatus`: `available`, the shapes read at the latest step, heads copied, and `detail` (why shapes are off) |
```c
const KilnRenderApi* r = api->service(S(KILN_RENDER_SERVICE), 1);
if (r && r->header.size >= offsetof(KilnRenderApi, outline_status) + sizeof(void*)) {
    KilnRenderOutline o = {sizeof o, 0x6ED26EFF, 0, KILN_RENDER_OUTLINE_PULSE, 8000, 0};   /* green, 8 s */
    KilnHandle h = 0;
    if (r->outline(owner, chest, &o, &h) == KILN_OK) {
        KilnRenderOutlineInfo info = {sizeof info};
        r->outline_info(h, &info);   /* info.state, info.reason */
    }
}
/* at unload */
r->outline_clear(owner);
```

## Render textures (since 0.2.0-dev.32.14)
`Render.CreateTexture(width, height)` gives a mod a GPU picture of its own, filled by captures of the picture the game
presents (`RenderTexture.Capture`, `CaptureEvery`; the game's view with its HUD, never Kiln's overlay) and drawn through
`RenderTexture.Image` like any `UiImage`. `RenderDraw.ImageQuad` draws an image over four corners in pixels and
`WorldDraw.Image` on a plane at a world position (over the game's picture, not hidden by the world). Owner-scoped, ended at
the mod's unload and when the client world changes, with a per-frame and per-second capture budget. Check
`Render.TexturesAvailable` (capability `ui.render_texture`) and `Render.WorldImagesAvailable` (`ui.world_image`). C:
`kiln.render` v6 `image_quad` and `texture_*`. The whole guide: [services/render-textures.md](services/render-textures.md).

## World faces (since 0.2.0-dev.32.16)
`Render.CreateFaces(faces, options)` gives a mod a batch of translucent four-sided faces in the world (`WorldFace`: a
corner and two edges in metres from the batch's origin, a colour each; `WorldFace.CellSide` for a voxel's side), drawn by
Kiln's overlay at every frame until the batch is disposed, under Kiln's windows and `RenderDraw`'s drawings. Unlike
`WorldDraw`'s shapes they can be tested against the game's scene depth (`WorldFaceOptions.Depth`: `Tested`,
`TestedOrPlain`, `Plain`), so terrain, walls and characters in front hide them (or dim them: `OccludedAlpha`). The depth
is read at the game's upscaler pass (sigdb feature `ui.world_faces.depth`): with anti-aliasing that does not upscale a
frame has none. One GPU draw a batch, up to 131,072 faces a frame. Check `Render.FacesAvailable` (capability
`ui.world_faces`) and `Render.FaceDepthAvailable` (`ui.world_faces.depth`). Where world faces are off, draw the shapes
with `RenderDraw.FillPolygon` in a `RenderFrameEvent` instead (untested against the scene). Faces tested against the
scene's depth follow GreeneyeDS' Town Portals (MIT). C: `kiln.render` v7 `faces_*`. The whole guide:
[services/world-faces.md](services/world-faces.md).

## GPU frame clock (since 0.2.0-dev.32.17)
The game's graphics device counts its frames: the one its renderer builds now, the last one it handed to the GPU and
the last one the GPU finished. Before it reuses a frame slot it waits for that slot's last frame, so these numbers say
exactly when the GPU is done with something a frame used. `Render.GpuFrames` reads them (`GpuFrameClock`: `Next`,
`Submitted`, `Completed`, `FramesInFlight`, `IsFinished(frame)`); nothing is written, hooked or called. It is for mods
that fill one of the game's own UI images themselves and reuse it, as a map that refills its tiles does:

```csharp
// each frame that draws the tile
var clock = Render.GpuFrames;
tile.LastUse = clock.Available ? clock.Next : 0;  // 0: drawn without a clock, so only your own margin decides
tile.FramesSinceDrawn = 0;
// before refilling it with another part of the map
clock = Render.GpuFrames;
if (clock.Available && tile.LastUse != 0 ? clock.IsFinished(tile.LastUse) : tile.FramesSinceDrawn > 3)
    Refill(tile);
```

- `IsFinished(stamp)` is true once `Completed` reached the stamp: every GPU command of that frame has run. This replaces
  a guess such as `FramesInFlight + 2` with the game's own fence-backed number.
- **When a refilled image shows.** The game's image upload lands in the frame being built (`Next` at that time) and the
  game orders the copy after all earlier GPU work, so the GPU never overwrites pixels an earlier frame still reads. Draws
  recorded in earlier frames never see the new pixels; every draw recorded in that frame and later does. So do not draw
  the image with its old meaning in the frame you refill it or after (stamp every frame that draws it). The upload
  discards the image's old contents first: upload whole images (whole tiles).
- **When the game runs out of upload memory.** If the game cannot get staging memory for an upload (its log says
  `allocateDynamicUploadMemory ... failed`), the copy is queued anyway, with no source buffer, and the game reads that
  buffer at the end of the frame with no check that Kiln found; expect a crash then (read from the game's code, not seen
  at run time). Keep uploads whole and few per frame (a few tiles, not hundreds at once). Kiln's overlay images go
  through its own Vulkan code; only Kiln's internal native images (below) call the game's image upload, at most a quarter
  of the upload heap's limit a frame.
- `Available` false: the numbers are 0 (so `Next` is no stamp then) and `Detail` says why: the sigdb feature
  `render.gpu_frames` off on this game build (all four supported client builds have it), the character preview's frame
  link not in (the clock reaches the game's graphics device through the application that link sees; it adds no link of
  its own), no frame drawn yet, or the device not as Kiln measured it (then the clock stays off for the session and the
  capability says so). A dedicated server has no graphics device: there the capability is `wrong-side`. Check
  `Render.GpuFramesAvailable` (capability `render.gpu_frames`). Any thread, and it takes no lock: a few reads of game
  memory.
- The game numbers its frames from 1, and `Completed` only rises after the game waited for that frame's GPU fence, so
  it never runs ahead of the GPU: a minimised window or a lost device only makes it stop rising (you keep the image
  longer), never claim a frame early.
- C: `kiln.render` v8 `gpu_frames(KilnRenderGpuFrames*)` (check `header.size >= offsetof(KilnRenderApi, gpu_frames) +
  sizeof(void*)`). A Greeneye Loader mod reaches it through `kiln_greeneye_bridge`
  ([engines/greeneye.md](engines/greeneye.md#reaching-kiln-from-a-greeneye-mod)).
- Sources: `native/services/ui/gpu_frames.cpp`, `gpu_frames_core.h`; sigdb `client.d/gpu-frames.json` (probes on the
  game's BeginFrame, EndFrame and device teardown capture the counters' offsets per build;
  `tools/sigport/tests/test_gpu_frames.py` checks them on all four clients). Tests: `native/services/ui/tests/
  gpu_frames_test.cpp` (the reads' order under a moving writer, every refusal), `managed/tests/Kiln.Ui.Tests/
  GpuFramesTests.cs`. Not yet tried in a real game.

## Kiln-owned native images (internal, kiln#184)
Kiln's map layers (kiln.map v4) draw their tiles as the game's own UI images. kiln-ui keeps those
images for them through `kiln.ui.native_image`, a Kiln-internal table (`native/core/abi/services/kiln_native_image.h`):
it is not in the SDK's headers or these API pages, and no mod calls it. What it does, for anyone reading a log or a
capability row:

- **Supply** (any thread) copies a tile's RGBA8 pixels. Keys are immutable: a key already held (waiting, uploading or
  shown) takes no new copy. The copies waiting may hold up to the largest upload heap limit seen; past that a supply
  is deferred (`Busy`), and while the game can make no image and none of Kiln's can go it is deferred (`OutOfMemory`);
  the layer supplies the tile again later.
- **Upload** (the game's render thread, from the character preview's frame link): at most a quarter of the game's
  upload heap's limit a frame, at least one tile up to half of it; a tile larger than half the largest limit seen is
  refused (`TooLarge`). Each tile goes into one of the game's images (a kept one of its size, or a new one) with the
  game's own upload, and shows from the next frame. When the game's upload gives no memory the tile goes back to
  Missing and its layer supplies it again. The game's upload fills a 0x40-byte result block (docs/re/map.md section 14,
  sigdb `ui/upload.result_bytes`); Kiln gives it a larger buffer, and if that value is missing or bigger than the buffer
  native images stay off with a logged reason and a supply is deferred (`NotReady`), so the game's upload is never called.
- **Draw** (the game's main thread, inside the map's draw): the image is registered in the game's UI image registry once,
  bound again on every use, and its last use stamped with the GPU frame clock's next frame plus one (a UI frame may be
  built ahead of the render thread), read again after the bind (the render thread may move on meanwhile).
- **Give back**: an image is reused, its UI id freed (on the UI thread) or the image released (on the render thread)
  only once the GPU frame clock's completed frame reached its last use. A free image no tile took for 600 frames goes
  back to the game. When the game makes no image, Kiln gives back its kept images, then the least recently drawn tile's
  (hidden layers first, never one a frame in flight draws).
- **Ends**: a world change, the game's render-graph owner changing (no game call is made on the old images), a layer
  removed or its mod unloaded. A fault in any game call turns native images off for the session (one log line,
  capability `ui.native_images` unavailable with the reason; the layers then answer Missing). Each draw answer carries
  an epoch that moves at a world change, a render-graph owner change, the game ending a UI image registry and that
  fault; the map layers see it move and supply their tiles again.
- Sources: `native/services/ui/native_images.cpp` (game side), `native_images_core.h/.cpp` (pure logic); sigdb
  `client.d/native-images.json` (feature `ui.native_images`, qualified on all four client builds); the game's code:
  [re/map.md](../re/map.md#14-kiln-owned-native-images-kiln184-clients-26430625-27054636-27063612-27093864-static-only).
  Tests: `native/services/ui/tests/native_images_test.cpp` (state machine, clock rule, pacing, eviction, threads),
  `native_images_map_test.cpp` (kiln.map's layers over these real images: a layer's tiles, ready or pending),
  `native_images_sigdb_test.py`. Not yet tried in a real game.

## The fog shader patch (kiln#203)
A cooked light (`kiln_light`, a `light` in a VFX block) can say how much of the game's volumetric fog it lights: `fog` from 0 to
1 ([modding/vfx.md](modding/vfx.md#lights-and-fog)). The game has no such switch: its fog pass adds every visible point light's
radiance to a froxel's in-scattered light and reads a light's `flags` word for bit 0 (shadowed) and bit 1 (spot) only. kiln.ui
therefore hands the driver a changed copy of that one shader. The cook stores `round((1 - fog) * 255)` in bits 8-15 of the light's
`flags` (`KL_FLAGS`, `KL_FOG_SHIFT` in `kiln_vfx_params.h`); the copy multiplies each light's radiance by `(255 - cut) / 255` before
it is added to the sum. At cut 0 (a light with no `fog`, and every light of the game's own) the factor is exactly 1.0 and the fog
looks as before.

**With Kiln's overlay off, a light's `fog` has no effect and the fog looks as it does today.** The patch is installed together with
the overlay's Vulkan hooks (`"ui": {"overlay": "off"}`, `KILN_UI_OVERLAY=0`, frame generation or another reason the overlay does not
draw: [ui.md](ui.md#frame-generation-mods-and-drawing-off)), so when those are not installed nothing is hooked and the game's own
shader runs. There is no installer for the patch alone. The hooks are installed by one function, `prepare_fog_shader_hooks` in
`vk.cpp`, which a later change could call by itself.

**Switch.** `"ui": {"fogPatch": false}` in `kiln.json`, or `KILN_FOG_PATCH=0` (`KILN_FOG_PATCH=1` turns it on over `kiln.json`; the
variable wins). On by default, read once at start ([client.md](client.md)). With it off nothing is hooked for the patch and the game
makes its shader as it always did.

### What it finds
`native/services/ui/fog_patch.{h,cpp}` is plain C++ with no Windows or Vulkan headers and no data about any one game build. It reads
a SPIR-V module's words and looks for the shape of that loop:
- **Which module.** A compute shader with one entry point `cs_main`, a 3D storage image, and the int32 constants 52 (a light's size)
  and 44 (the offset of `flags`). That test (`candidate`) reads the header and the part before the first function and is all that
  runs for each of the game's other shaders.
- **The flags word F.** An `OpLoad` of a `uint` from `lights[0][(i * 52 + 44) >> 2]`, a runtime array in a StorageBuffer.
- **The sum S.** An `OpFAdd` of a float3 whose operands are a loop-header `OpPhi` and the radiance R, with S one of that phi's
  incoming values. The loop header must dominate F's block, F's block must dominate S's block (F earlier when in the same block),
  and all of it must be reachable from the entry point.
- **Reserved bits.** Every use of F must be an `OpBitwiseAnd` with a constant whose bits 8-15 are clear. A future build that reads
  those bits itself is left alone.
- Exactly one such pair, or the answer is `no_site` (none), `ambiguous` (more than one), `reserved_bits`, or `malformed`.

The change is 3 constants and 6 instructions before S and S's R operand redirected to the scaled value (+41 words, the id bound up by
9). The result is run through the matcher once more, and anything it does not recognise is `refused` and the game's code is used. The
code that is read is a copy: the game's bytes are copied under an SEH guard and never changed.

### Where it hooks
`native/services/ui/fog_shader.{h,cpp}`. `vkCreateShaderModule` and `vkCreateComputePipelines` are hooked the way `vkQueuePresentKHR` is:
the proc-address wrappers on Windows (`swap_in`), inline hooks on winevulkan's exports on Wine/Proton, both from `vk.cpp`.
The game makes this shader at container load, on one of its seven `Task-Shader` threads: it creates the module, makes the pipeline
and destroys the module on that thread ([re/shaders.md](../re/shaders.md#5-where-a-compute-shader-is-made-fog-patch-kiln203-dis-spv-hyp)).
- A module that is not a candidate goes to the driver as it came: one thread-local test and the driver's own function.
- A candidate is looked up in a cache of up to 16 entries (code size, FNV-1a-64, and a `memcmp` against the stored original), so the
  seven threads and a second device patch the code once. More than 16 candidates is not a case a game has: the others are left alone
  with one log line.
- The patched code is passed to the real `vkCreateShaderModule` in a copy of the create info (flags and `pNext` unchanged).
- The pipeline made from it is the one place the driver can still say no. `fog-patch.trying` is written before that call and removed
  after it. On an error below 0 the pipeline is made again, in the same call, from the game's own code, and the shader goes on
  `fog-patch.off`. `VK_ERROR_DEVICE_LOST` is returned as it came.
- The patched module is not in the game's pipeline cache the first time, so one start pays one compile of it (a measured 135-228 ms
  on NVIDIA and 56-93 ms on RADV, on a shader thread), and it is cached after that.

### When it leaves the game's shader alone
Each of these is one kiln.log line and nothing else changes; the player sees the fog as it is today.
- The matcher's answers other than `patched` for a candidate, and the 600th present with no candidate seen at all (a game build
  where the shader is not recognisable).
- The driver refusing the patched module or its pipeline: that shader is added to `kiln/state/fog-patch.off` as
  `<size>-<fnv64 hex16> v<patch version>` and is not tried again on this machine. The patch version is bumped when the matcher or the
  inserted code changes, so a Kiln update tries a shader again that an older patch failed on.
- A game that ended while `fog-patch.trying` existed (the driver crashed inside the compile): at the next start the marker becomes
  an `.off` entry.
- A state folder Kiln cannot write: the marker cannot be written, so the game's own shader is used for that start.
- The switch, or the overlay off (above).

Delete `kiln/state/fog-patch.off` to let Kiln try again.

### kiln.log
Every line starts `ui: fog patch: `.
- At start: `on (kiln.json "ui": {"fogPatch": false} or KILN_FOG_PATCH=0 turns it off)`, or `off (KILN_FOG_PATCH=0)`,
  `off (kiln.json ui.fogPatch)`, `off (Kiln's overlay hooks are off: <reason>)`.
- `patched the fog volume's light loop (shader N B, set S binding B): mod lights' "fog" is honoured`
- `a fog-volume shader (N B) was left as the game made it: <why>`, and the same with `it is on kiln/state/fog-patch.off (delete the file
  to try again)`.
- `the driver refused the patched fog shader (<VkResult>): the game's own is used, and stays so for this shader`
- `the game ended while its patched fog shader was being compiled last time: that shader stays as the game made it (delete
  kiln/state/fog-patch.off to try again)`
- `kiln/state/fog-patch.trying cannot be written: the game's own fog shader is used for this start`
- `more than 16 fog-volume shaders: the others stay as the game made them`
- `the fog shader's light loop was not found on this game build: mod lights' "fog" has no effect (vanilla fog)`

### Tests
`native/services/ui/tests/run.sh` runs them; each is also a script of its own.
- `fog_patch_test.sh`: the matcher under ASan and UBSan on fixtures built from `fixtures/fog_min.hlsl` (`spirv-val` on the result,
  every truncation of a module, thousands of random mutations, the scale curve over cuts 0-255, and the `no_site`, `ambiguous` and
  `reserved_bits` cases).
- `fog_patch_game_test.py` (needs `KILN_GAME`): the installed game's shader containers, read with `tools/kfc`, so that exactly one
  module of its 1,502 is patched and it validates.
- `fog_patch_gpu.py` (needs a Vulkan device): under the Khronos validation layer, the game's fog shader and its patched copy both
  compile with the game's own pipeline layout (needs `KILN_GAME`), and the fixture is run vanilla and patched on three lights
  (fog 1, fog 0 and fog 0.5): the sums are (8, 8, 8) and (8, 0, 3.98).
- `fog_shader_test.sh`: the hooks over a fake driver and a temporary state folder, 13 cases in forked processes (patch and marker, the
  cache, the module and pipeline fallbacks, `DEVICE_LOST`, an old-version record, a crash marker at start, an unwritable folder,
  threads, the 600th present, the switches).
- Sources: `fog_patch.{h,cpp}`, `fog_shader.{h,cpp}`, `vk.cpp` (`prepare_fog_shader_hooks`, the two `hk_*`), `ui.cpp` (`fog_shader_start`).

Not yet tried in a real game: the hooks in a Windows and a Wine/Proton client, how a `fog` 0 light looks, Windows AMD and Intel
drivers, and the exact point in start-up where the game opens the fog shader container.
