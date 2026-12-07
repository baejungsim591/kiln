// Made by tools/docs-site/snippets.py from docs/kiln/services/map.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_services_map_1
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 67 "docs/kiln/services/map.md"
Map.Clicked += click =>
{
    if (click.Button == MapButton.Left && click.Mods.HasFlag(KeyMods.Alt) && click.View.GameMarker is { } pin)
        Log.Info($"{pin.DisplayName} at {pin.Position} (height {pin.Height?.ToString() ?? "unknown"})");
};
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_2
{
    using static DocSnippets.docs_services_map_2.Stubs;
    internal static class Stubs
    {
        public static void Inspect(MapClick click) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 93 "docs/kiln/services/map.md"
MapMenuRegistration[] entries =
[
    MapMenu.Add(new MapMenuEntry("Teleport here") { Scope = MapScope.Ground, Action = "teleport-here" }),
    MapMenu.Add(new MapMenuEntry("Remove base") { Scope = MapScope.OwnMarkers("base:"), Action = "remove-base" }),
    MapMenu.AddProvider(MapScope.AnyMarker, click => [new MapMenuEntry($"Inspect {click.Marker!.Id}", c => Inspect(c))]),
];
foreach (var r in entries) if (!r.Ok) Log.Warn($"map menu: {r.Reason}");   // no game client here, or kiln.map is off
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_3
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 133 "docs/kiln/services/map.md"
// the game's waypoint menu on Shift+right-click; a plain right-click opens Kiln's menu (this mod's entries)
var binding = MapGameMenu.Rebind(MapTrigger.RightClickWith(KeyMods.Shift));
if (!binding.Ok) Log.Warn($"the game's map menu stays on right-click: {binding.Reason}");
// or per press: keep the game's menu off this mod's markers only
MapGameMenu.Opening += e => { if (e.Click.Marker?.IsOwnedBy("my-mod") == true) e.Cancel(); };
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_4
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 168 "docs/kiln/services/map.md"
// both halves in one mod (side "both")
MapActions.Handle("remove-base", MapPermission.AnyOf(MapPermission.Admin, MapPermission.Node("mymod.remove")), r =>
{
    if (r.Marker is not { } m || !m.IsOwnedBy(Context.Info.Id)) return MapActionResult.Refuse("not one of my markers");
    // ... look the base up again on the server, remove its altars ...
    return MapActionResult.Done("removed");
});
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_5
{
    using static DocSnippets.docs_services_map_5.Stubs;
    internal static class Stubs
    {
        public static IReadOnlyList<(string Name, ulong SteamId)> Online() => [];
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 259 "docs/kiln/services/map.md"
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
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_6
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 329 "docs/kiln/services/map.md"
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
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_7
{
    using static DocSnippets.docs_services_map_7.Stubs;
    internal static class Stubs
    {
        public static WorldPosition home => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 375 "docs/kiln/services/map.md"
var opened = await Map.Open();
if (opened.Ok)
{
    var centred = await Map.CenterOn(home, zoomStep: 1);   // on the game's main thread, as every map control
    if (!centred.Ok) Log.Info($"centre: {centred.Reason}");
}
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_8
{
    using static DocSnippets.docs_services_map_8.Stubs;
    internal static class Stubs
    {
        public static WorldPosition here => default!;
        public static WorldPosition fragmentCenter => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 409 "docs/kiln/services/map.md"
if (MapFog.CanRead && MapFog.Read(here, 256) is { } near)   // on the game's main thread
    Log.Info($"explored round you: {near.ExploredFraction():P0}");

// the player chose to reveal a map fragment's area: the game's own discover paints it, as walking there would
var r = await MapFog.Reveal(fragmentCenter, radius: 300);
if (!r.Ok) Hud.Toast($"map fragment: {r.Reason}", ToastKind.Warning);   // a refusal says why (Unavailable, NotInWorld, ...)
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_9
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 451 "docs/kiln/services/map.md"
if (!Map.CanSetZoomSteps) return;
var steps = Map.SetZoomSteps(0.5f, 1f, 2f, 4f, 8f, 16f, 32f, 64f);   // farther out and closer in than the game's
// keep it while the mod wants them: steps.Dispose() (or the mod's unload) gives the game's own steps back
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_10
{
    using static DocSnippets.docs_services_map_10.Stubs;
    internal static class Stubs
    {
        public static MarkerIcon chestType => default!;
        public static MarkerIcon wellType => default!;
        public static MarkerIcon shrineType => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 471 "docs/kiln/services/map.md"
if (!MapGameMarkers.RulesAvailable) return; // MapGameMarkers.RulesUnavailableReason says why (also guards the rows)
var rules = MapGameMarkers.SetRules(
    MapGameMarkerRule.Hide(chestType),                              // types of the game's icon catalog (Markers.Icons)
    MapGameMarkerRule.Retype(wellType, shrineType),
    MapGameMarkerRule.Show(shrineType, MapGameMarkerVisibility.Hint));  // only when the player asked to see what they have not found
foreach (var m in MapGameMarkers.Current) Log.Info($"{m.DisplayName} at {m.Position}{(m.Removed ? " (hidden)" : "")}");
// rules.Dispose() (or the mod's unload) gives the game's own markers back at the next step
#line default
        }
    }
}

namespace DocSnippets.docs_services_map_11
{
    public static class MyTiles { public static IEnumerable<(ulong Key, MapWorldBounds Bounds)> Visible(MapWorldBounds visible, double pixelsPerMetre) => []; public static void PaintLater(ulong generation, ulong key) { } }
    public sealed partial class Snippet : Mod
    {
#line 617 "docs/kiln/services/map.md"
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
#line default
    }
}
