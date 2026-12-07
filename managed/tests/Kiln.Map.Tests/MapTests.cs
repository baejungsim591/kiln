// SPDX-License-Identifier: MIT
using System.Numerics;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

[assembly: CollectionBehavior(DisableTestParallelization = true)]

namespace MapTests;

/// <summary>The fakes every test resets: a view, markers, the client area, a transport.</summary>
internal sealed class FakeTransport : IMapTransport
{
    public bool ServerHasKiln { get; set; } = true;
    public bool IsHosting { get; set; }
    public EntityId LocalPlayer { get; set; } = new(42);
    public long NowMs { get; set; } = 100_000;
    public readonly List<MapActionWire> Sent = new();
    public readonly List<(MapSender To, MapAnswerWire A)> Answers = new();
    public readonly Queue<Action> Client = new(), Server = new();
    public Action<MapActionWire, MapSender>? OnRequest;
    public Action<MapAnswerWire>? OnAnswer;
    public bool SendOk = true;

    public void Open(Action<MapActionWire, MapSender> onRequest, Action<MapAnswerWire> onAnswer) => (OnRequest, OnAnswer) = (onRequest, onAnswer);
    public bool SendToServer(MapActionWire request)
    {
        Sent.Add(request);
        return SendOk;
    }
    public bool Answer(MapSender to, MapAnswerWire answer)
    {
        Answers.Add((to, answer));
        return true;
    }
    public void PostClient(Action work) { lock (Client) Client.Enqueue(work); }
    public void PostServer(ModContext? mod, Action work) { lock (Server) Server.Enqueue(work); }

    // runs the posted work until nothing has come for 40 ms (continuations may post from the thread pool)
    public void RunAll()
    {
        var idle = 0;
        for (var i = 0; i < 2000 && idle < 20; i++)
        {
            var any = false;
            while (TryTake(Server, out var s)) { s(); any = true; }
            while (TryTake(Client, out var c)) { c(); any = true; }
            idle = any ? 0 : idle + 1;
            Thread.Sleep(2);
        }
    }

    private static bool TryTake(Queue<Action> q, out Action a)
    {
        lock (q) return q.TryDequeue(out a!);
    }
}

public abstract class MapTestBase : IDisposable
{
    internal readonly FakeTransport T = new();
    internal readonly FakeOfferTransport OT = new();  // kiln:map.offers (0.2.0-dev.32.17)
    internal List<MapMarkerRow> Markers = new();
    internal MapViewData? ViewData;
    internal readonly List<string> Logs = new();

    // the world (10 240 m) at 0.25 UI units per metre = 2560 units, panned to (-400, -1200); the map shows in
    // (100, 60, 1720, 960); the UI drawn at 2560 x 1440, 1.3333 px per unit; the client is the same size
    internal static MapViewData Data(uint flags = MapNative.FlagOpen | MapNative.FlagClip | MapNative.FlagPixels | MapNative.FlagCursor,
        ulong age = 10) =>
        new(flags, 41, 3, age, new MapRect(-400, -1200, 2560, 2560), new MapRect(100, 60, 1720, 960), 10240, 10240, 0.25f,
            3000, 3240, new MapRect(0, 0, 2560, 1440), 2560f / 1920f, 5);

    protected MapTestBase()
    {
        ViewData = Data();
        MapNative.ViewOverride = () => ViewData;
        MapNative.MarkersOverride = () => Markers;
        ClientArea.SizeOverride = () => new Vector2(2560, 1440);
        ClientArea.CursorOverride = () => null;
        MapRuntime.Transport = T;
        MapOfferRuntime.Transport = OT;
        MapOfferServer.ResetForTests();
        MapOfferClient.ResetForTests();
        MapRuntime.IsClientOverride = () => false;
        MapCalls.TestLog = (_, s) => Logs.Add(s);
        MapMenuModel.ResetForTests();
        MapActionServer.ResetForTests();
        MapActionClient.ResetForTests();
        MapRuntime.ResetForTests();
        MapPopup.ResetForTests();
        MapIdentity.SteamLookup = null;
        MapActionsLab.LabOverride = null;
        MapMenuModel.TestCaller = ("modA", "Mod A");
        MapRuntime.EnsureStarted();
    }

    public void Dispose()
    {
        MapNative.ViewOverride = null;
        MapNative.MarkersOverride = null;
        ClientArea.SizeOverride = null;
        ClientArea.CursorOverride = null;
        MapRuntime.IsClientOverride = null;
        MapCalls.TestLog = null;
        MapIdentity.SteamLookup = null;
        MapMenuModel.ResetForTests();
        MapRuntime.ResetForTests();
        MapPopup.ResetForTests();
        MapOfferServer.ResetForTests();
        MapOfferClient.ResetForTests();
    }

    internal static MapView ViewOf(MapViewData d, float w = 2560, float h = 1440) => new(d, new Vector2(w, h));

    internal MapClick Click(MapMarkerRef? marker = null, MapButton button = MapButton.Right) =>
        new(button, KeyMods.None, new Vector2(500, 500), new WorldPosition(1000, 0, 2000), marker, ViewOf(Data()));

    internal static MapMarkerRef Marker(string id, string owner, uint icon = 7) =>
        new(id, owner, MarkerSource.Local, new MarkerIcon(icon), new WorldPosition(5000, 30, 5000));
}

public sealed class ViewTests : MapTestBase
{
    [Fact]
    public void TheWorldRectAndTheVisibleFrameInPixels()
    {
        var v = ViewOf(Data());
        var k = 2560f / 1920f;
        Assert.Equal(-400 * k, v.WorldRect.X, 3);
        Assert.Equal(-1200 * k, v.WorldRect.Y, 3);
        Assert.Equal(2560 * k, v.WorldRect.Width, 3);
        Assert.Equal(new MapRect(100 * k, 60 * k, 1720 * k, 960 * k), v.Visible);
        Assert.True(v.HasVisibleFrame);
        Assert.Equal(10240, v.WorldWidth);
        Assert.Equal(0.25, v.Zoom);
        Assert.Equal(2560 * k / 10240, v.PixelsPerMetre, 6);
        Assert.Equal(1 / v.PixelsPerMetre, v.MetresPerPixel, 9);
        Assert.False(v.InMenuTab);
        Assert.Equal(new WorldPosition(3000, 0, 3240), v.GameCursor!.Value);
    }

    [Fact]
    public void ScreenToWorldAndBackAreInverse()
    {
        var v = ViewOf(Data());
        // the world's corners: its top-left pixel is (0, depth), its bottom-right (width, 0)
        var tl = v.ScreenToWorld(new Vector2(v.WorldRect.X, v.WorldRect.Y));
        Assert.Equal(0, tl.X, 6);
        Assert.Equal(10240, tl.Z, 6);
        var br = v.ScreenToWorld(new Vector2(v.WorldRect.Right, v.WorldRect.Bottom));
        Assert.Equal(10240, br.X, 3);
        Assert.Equal(0, br.Z, 3);
        foreach (var w in new[] { new WorldPosition(4592.7, 0, 3153.4), new WorldPosition(10, 0, 10200), new WorldPosition(5120, 0, 5120) })
        {
            var p = v.WorldToScreen(w);
            var back = v.ScreenToWorld(p);
            Assert.Equal(w.X, back.X, 1);
            Assert.Equal(w.Z, back.Z, 1);
        }
        // north is up: a larger z is a smaller y
        Assert.True(v.WorldToScreen(new WorldPosition(100, 0, 9000)).Y < v.WorldToScreen(new WorldPosition(100, 0, 1000)).Y);
    }

    [Fact]
    public void OnlyTheVisibleFrameAndTheWorldAreOnTheMap()
    {
        var v = ViewOf(Data());
        Assert.True(v.TryScreenToWorld(v.Visible.Center, out var c));
        Assert.Equal(v.Center, c);
        Assert.False(v.TryScreenToWorld(new Vector2(v.Visible.X - 1, v.Visible.Y + 10), out _));  // beside the frame
        Assert.False(v.IsOnMap(new Vector2(v.Visible.Right, v.Visible.Y + 10)));                 // the right edge is outside
        // a frame larger than the world (zoomed out): the space around the world is not the map
        var wide = Data() with { Map = new MapRect(500, 200, 400, 400), Clip = new MapRect(0, 0, 1920, 1080) };
        var vw = ViewOf(wide);
        Assert.False(vw.TryScreenToWorld(new Vector2(10, 10), out _));
        Assert.True(vw.TryScreenToWorld(vw.WorldRect.Center, out var mid));
        Assert.Equal(5120, mid.X, 1);
        Assert.True(vw.IsVisible(new WorldPosition(5120, 0, 5120)));
        Assert.False(vw.IsVisible(new WorldPosition(-5, 0, 5120)));
    }

    [Fact]
    public void AnotherClientSizeScalesThePicture()
    {
        // the game draws its UI at 2560 x 1440 but the window is 1280 x 720: everything is half
        var v = ViewOf(Data(), 1280, 720);
        var full = ViewOf(Data());
        Assert.Equal(full.WorldRect.Width / 2, v.WorldRect.Width, 3);
        Assert.Equal(full.Visible.X / 2, v.Visible.X, 3);
        var w = new WorldPosition(4000, 0, 6000);
        Assert.Equal(full.WorldToScreen(w) / 2, v.WorldToScreen(w));
        // a letterboxed viewport (origin 0, 90): the picture is h + 2y tall
        var boxed = Data() with { Viewport = new MapRect(0, 90, 2560, 1260) };
        var vb = ViewOf(boxed, 2560, 1440);
        Assert.Equal(90 + -1200 * (2560f / 1920f), vb.WorldRect.Y, 2);
    }

    [Fact]
    public void WithoutAFrameTheWholeWorldRectIsVisible()
    {
        var v = ViewOf(Data(MapNative.FlagOpen | MapNative.FlagPixels));
        Assert.False(v.HasVisibleFrame);
        Assert.Equal(v.WorldRect, v.Visible);
        Assert.Null(v.GameCursor);
    }

    [Fact]
    public void MapViewNowFollowsTheNativeFrame()
    {
        Assert.True(Map.IsOpen);
        Assert.NotNull(Map.View);
        ViewData = Data(age: 400);  // stale: the UI stopped drawing the map
        Assert.False(Map.IsOpen);
        ViewData = Data(MapNative.FlagOpen);  // no pixels
        Assert.Null(Map.View);
        ViewData = Data(0);  // closed
        Assert.False(Map.IsOpen);
        ViewData = null;  // no kiln.map
        Assert.Null(Map.View);
    }
}

public sealed class PressTests : MapTestBase
{
    private static Vector2 At(MapView v, double x, double z) => v.WorldToScreen(new WorldPosition(x, 0, z));

    [Fact]
    public void TheHitTestFindsTheNearestKiltMarkerWithinHalfAnIcon()
    {
        var v = ViewOf(Data());
        Markers = [new MapMarkerRow(MarkerSource.Local, 7, new WorldPosition(5000, 12, 5000), "modA", "base:1"),
                   new MapMarkerRow(MarkerSource.Received, 9, new WorldPosition(5030, 0, 5000), "srv", "altar:2")];
        // 14 UI units = 14 * 1.333 px; a metre is 0.333 px: 20 m is 6.7 px, 60 m is 20 px
        var hit = MapRuntime.HitTest(v, At(v, 5004, 5000));
        Assert.NotNull(hit);
        Assert.Equal("base:1", hit!.Id);
        Assert.Equal("modA", hit.Owner);
        Assert.Equal(MarkerSource.Local, hit.Source);
        Assert.Equal(7u, hit.Icon.Id);
        Assert.Equal(12, hit.Position.Y);
        Assert.Equal("altar:2", MapRuntime.HitTest(v, At(v, 5028, 5000))!.Id);
        Assert.Null(MapRuntime.HitTest(v, At(v, 5000, 5200)));  // 200 m away
    }

    [Fact]
    public void APressOnTheMapIsQueuedAndDispatchedOnTheMainThread()
    {
        var v = ViewOf(Data());
        var got = new List<MapClick>();
        Action<MapClick> h = got.Add;
        Map.Clicked += h;
        var p = At(v, 3000, 3000);
        Assert.False(MapRuntime.Press(MapButton.Left, KeyMods.Shift, p));  // observed, not taken
        Assert.Empty(got);                                                  // nothing on the window thread
        T.RunAll();
        var c = Assert.Single(got);
        Assert.Equal(MapButton.Left, c.Button);
        Assert.Equal(KeyMods.Shift, c.Mods);
        Assert.Equal(3000, c.Position.X, 1);
        Assert.Equal(3000, c.Position.Z, 1);
        Assert.True(c.OnGround);
        Assert.False(c.OpenedMenu);
        Assert.Null(c.Height);
        Map.Clicked -= h;
    }

    [Fact]
    public void PressesOffTheMapOrWithTheMapClosedAreNotClicks()
    {
        var got = new List<MapClick>();
        Action<MapClick> h = got.Add;
        Map.Clicked += h;
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.None, new Vector2(5, 5)));  // beside the frame
        ViewData = Data(0);
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.None, new Vector2(800, 600)));
        T.RunAll();
        Assert.Empty(got);
        Map.Clicked -= h;
    }

    [Fact]
    public void OnceTheGamesMenuMovedKilnsMenuOpensOnlyWhereAnEntryApplies()
    {
        var v = ViewOf(Data());
        Markers = [new MapMarkerRow(MarkerSource.Local, 7, new WorldPosition(5000, 0, 5000), "modA", "base:1")];
        var onMarker = At(v, 5000, 5000);
        var ground = At(v, 3000, 2000);
        var clicks = new List<MapClick>();
        Action<MapClick> h = clicks.Add;
        Map.Clicked += h;
        MapGameMenu.Rebind(MapTrigger.RightClickWith(KeyMods.Shift));  // the opt-in: the game's menu on Shift+right-click
        MapMenu.Add(new MapMenuEntry("Remove base") { Scope = MapScope.OwnMarkers("base:") });
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.None, onMarker));
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.None, ground));      // kept from the game; no entry there
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.Shift, onMarker));  // the game's trigger
        Assert.False(MapRuntime.Press(MapButton.Left, KeyMods.None, onMarker));    // only the right button
        MapMenu.Add(new MapMenuEntry("Teleport here") { Scope = MapScope.Ground });
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.None, ground));
        T.RunAll();
        Assert.Equal(new[] { true, false, false, false, true }, clicks.Select(c => c.OpenedMenu));
        Assert.Equal(new[] { false, false, true, true, false }, clicks.Select(c => c.ReachedGame));
        Map.Clicked -= h;
        MapMenu.Close();
    }

    [Fact]
    public void ATakenRightClickOpensTheMenuWithItsEntries()
    {
        var v = ViewOf(Data());
        Markers = [new MapMarkerRow(MarkerSource.Local, 7, new WorldPosition(5000, 0, 5000), "modA", "base:1")];
        MapMenu.Add(new MapMenuEntry("Remove base") { Scope = MapScope.OwnMarkers("base:") });
        MapMenu.Add(new MapMenuEntry("Teleport here") { Scope = MapScope.Ground });
        MapGameMenu.Opening += Cancel;  // the opt-in: this mod cancels the game's menu
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.None, At(v, 5000, 5000)));
        MapGameMenu.Opening -= Cancel;
        Assert.False(MapPopup.IsOpen);
        T.RunAll();
        Assert.True(MapPopup.IsOpen);
        var items = MapPopup.Items!;
        Assert.Equal(new[] { "Mod A", "Remove base" }, items.Select(i => i.Label));
        Assert.True(items[0].IsHeading);
        Assert.True(MapPopup.OpenClick!.OpenedMenu);
        Assert.Equal("base:1", MapPopup.OpenClick.Marker!.Id);
        // while the menu is open, presses are not the map's
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.None, At(v, 2000, 2000)));
        MapMenu.Close();
        Assert.False(MapPopup.IsOpen);

        static void Cancel(MapGameMenuOpening e) => e.Cancel();
    }

    [Fact]
    public void AThrowingClickHandlerDoesNotStopTheOthers()
    {
        var v = ViewOf(Data());
        var seen = 0;
        Action<MapClick> bad = _ => throw new InvalidOperationException("boom");
        Action<MapClick> good = _ => seen++;
        Map.Clicked += bad;
        Map.Clicked += good;
        MapRuntime.Press(MapButton.Middle, KeyMods.None, At(v, 3000, 2000));
        T.RunAll();
        Assert.Equal(1, seen);
        Assert.Contains(Logs, l => l.Contains("boom"));
        Map.Clicked -= bad;
        Map.Clicked -= good;
    }
}

public sealed class MenuTests : MapTestBase
{
    [Fact]
    public void ScopesMatchWhatIsUnderTheCursor()
    {
        var own = Marker("base:1", "modA", 7);
        var other = Marker("pin", "modB", 9);
        Assert.True(MapScope.Anywhere.Matches(Click(), "modA"));
        Assert.True(MapScope.Anywhere.Matches(Click(own), "modA"));
        Assert.True(MapScope.Ground.Matches(Click(), "modA"));
        Assert.False(MapScope.Ground.Matches(Click(own), "modA"));
        Assert.True(MapScope.AnyMarker.Matches(Click(other), "modA"));
        Assert.False(MapScope.AnyMarker.Matches(Click(), "modA"));
        Assert.True(MapScope.OwnMarkers().Matches(Click(own), "modA"));
        Assert.False(MapScope.OwnMarkers().Matches(Click(other), "modA"));
        Assert.True(MapScope.OwnMarkers("base:").Matches(Click(own), "modA"));
        Assert.False(MapScope.OwnMarkers("altar:").Matches(Click(own), "modA"));
        Assert.True(MapScope.MarkersOf("modB").Matches(Click(other), "modA"));
        Assert.False(MapScope.MarkersOf("modB", "x").Matches(Click(other), "modA"));
        Assert.True(MapScope.MarkerIcon(new MarkerIcon(9)).Matches(Click(other), "modA"));
        Assert.False(MapScope.MarkerIcon(new MarkerIcon(9)).Matches(Click(own), "modA"));
    }

    [Fact]
    public void EntriesOfSeveralModsAreGroupedInAStableOrder()
    {
        MapMenuModel.TestCaller = ("modA", "Mod A");
        MapMenu.Add(new MapMenuEntry("A second") { Order = 2 });
        MapMenu.Add(new MapMenuEntry("A first") { Order = 1 });
        MapMenuModel.TestCaller = ("modB", "Mod B");
        MapMenu.Add(new MapMenuEntry("B only"));
        MapMenu.Add(new MapMenuEntry("Shared row") { Group = "Travel" });
        MapMenuModel.TestCaller = ("modA", "Mod A");
        MapMenu.Add(new MapMenuEntry("A travel") { Group = "Travel", Order = -1 });
        var items = MapMenuModel.Build(Click());
        Assert.Equal(new[] { "Mod A", "A first", "A second", "Mod B", "B only", "Travel", "A travel", "Shared row" }, items.Select(i => i.Label));
        // the same again: the order is stable
        Assert.Equal(items.Select(i => i.Label), MapMenuModel.Build(Click()).Select(i => i.Label));
    }

    [Fact]
    public void ProvidersAreCalledPerClickAndTheirEntriesFiltered()
    {
        MapClick? seen = null;
        MapMenu.AddProvider(MapScope.AnyMarker, c =>
        {
            seen = c;
            return [new MapMenuEntry("Inspect " + c.Marker!.Id), new MapMenuEntry("Ground only") { Scope = MapScope.Ground }];
        });
        Assert.Empty(MapMenuModel.Build(Click()));              // not called off a marker
        Assert.Null(seen);
        var items = MapMenuModel.Build(Click(Marker("m1", "modB")));
        Assert.Equal(new[] { "Mod A", "Inspect m1" }, items.Select(i => i.Label));
        Assert.Equal("m1", seen!.Marker!.Id);
    }

    [Fact]
    public void StatesHideOrDisableWithAReason()
    {
        MapMenu.Add(new MapMenuEntry("Hidden") { State = _ => MapEntryState.Hidden });
        MapMenu.Add(new MapMenuEntry("Greyed") { State = _ => MapEntryState.Disabled("not your base") });
        MapMenu.Add(new MapMenuEntry("Plain"));
        var items = MapMenuModel.Build(Click()).Where(i => !i.IsHeading).ToList();
        Assert.Equal(new[] { "Greyed", "Plain" }, items.Select(i => i.Label));
        Assert.False(items[0].Enabled);
        Assert.Equal("not your base", items[0].Reason);
        Assert.True(items[1].Enabled);
    }

    [Fact]
    public void SubmenusNestAndEmptyOnesGo()
    {
        MapMenu.Add(new MapMenuEntry("Travel")
        {
            Children = [new MapMenuEntry("Here"), new MapMenuEntry("Gone") { State = _ => MapEntryState.Hidden }],
        });
        MapMenu.Add(new MapMenuEntry("Empty") { Children = [new MapMenuEntry("x") { State = _ => MapEntryState.Hidden }] });
        var items = MapMenuModel.Build(Click()).Where(i => !i.IsHeading).ToList();
        var travel = Assert.Single(items);
        Assert.Equal("Travel", travel.Label);
        Assert.Equal(new[] { "Here" }, travel.Children.Select(c => c.Label));
        // four levels (three was Kiln's limit before 0.2.0-dev.32.17): taken and built
        MapMenuModel.ResetForTests();
        MapMenuModel.TestCaller = ("modA", "Mod A");
        Assert.True(MapMenu.Add(new MapMenuEntry("1")
        {
            Children = [new MapMenuEntry("2") { Children = [new MapMenuEntry("3") { Children = [new MapMenuEntry("4")] }] }],
        }).Ok);
        var one = MapMenuModel.Build(Click()).Single(i => !i.IsHeading);
        Assert.Equal("4", one.Children[0].Children[0].Children[0].Label);
    }

    [Fact]
    public void AFailingProviderBreaksNothingElseAndGoesAfterFiveFaults()
    {
        MapMenuModel.TestCaller = ("modA", "Mod A");
        MapMenu.AddProvider(MapScope.Anywhere, _ => throw new InvalidOperationException("provider boom"));
        MapMenuModel.TestCaller = ("modB", "Mod B");
        MapMenu.Add(new MapMenuEntry("Still here"));
        for (var i = 0; i < 5; i++)
            Assert.Equal(new[] { "Mod B", "Still here" }, MapMenuModel.Build(Click()).Select(x => x.Label));
        Assert.Contains(Logs, l => l.Contains("provider boom"));
        Assert.Contains(Logs, l => l.Contains("removed"));
        Assert.Single(MapMenuModel.All);
    }

    [Fact]
    public void BadEntriesAreRefusedAndKilnHasNoLimitsOnCountsLabelsOrDepth()
    {
        Assert.Throws<ArgumentException>(() => MapMenu.Add(new MapMenuEntry("")));
        Assert.Throws<ArgumentException>(() => MapMenu.Add(new MapMenuEntry("x") { Action = "bad id!" }));
        // kiln:map v1's request carries at most 512 bytes of an argument (a wire limit)
        Assert.Throws<ArgumentException>(() => MapMenu.Add(new MapMenuEntry("x") { Action = "a", Argument = new string('a', 513) }));
        // no cap on labels (0.2.0-dev.32.17): shown whole
        var longLabel = new string('x', 10_000);
        Assert.True(MapMenu.Add(new MapMenuEntry(longLabel)).Ok);
        Assert.Contains(MapMenuModel.Build(Click()), i => i.Label == longLabel);
        // no cap on registrations (was 64 a mod)
        MapMenuModel.ResetForTests();
        MapMenuModel.TestCaller = ("modA", "Mod A");
        for (var i = 0; i < 500; i++) Assert.True(MapMenu.Add(new MapMenuEntry("e" + i)).Ok);
        Assert.Equal(500, MapMenuModel.Build(Click()).Count(i => !i.IsHeading));
        // no cap on a provider's entries (was 32 a mod in one menu, 128 in all)
        MapMenuModel.TestCaller = ("modC", "Mod C");
        MapMenu.AddProvider(MapScope.Anywhere, _ => Enumerable.Range(0, 300).Select(i => new MapMenuEntry("p" + i)));
        Assert.Equal(800, MapMenuModel.Build(Click()).Count(i => !i.IsHeading));
        // no cap on depth (was three levels): built without recursion
        MapMenuModel.ResetForTests();
        MapMenuModel.TestCaller = ("modD", "Mod D");
        var deep = new MapMenuEntry("leaf") { Action = "a" };
        for (var i = 0; i < 20_000; i++) deep = new MapMenuEntry($"level {i}") { Children = [deep] };
        Assert.True(MapMenu.Add(deep).Ok);
        var depth = 0;
        for (var r = MapMenuModel.Build(Click()).Single(i => !i.IsHeading); r.Children.Count > 0; r = r.Children[0]) depth++;
        Assert.Equal(20_000, depth);
        // a submenu that holds its own entry has no end: refused (a shared entry in two places is fine)
        var shared = new MapMenuEntry("shared") { Action = "a" };
        Assert.True(MapMenu.Add(new MapMenuEntry("two") { Children = [new MapMenuEntry("A") { Children = [shared] }, new MapMenuEntry("B") { Children = [shared] }] }).Ok);
        var kids = new List<MapMenuEntry>();
        var loop = new MapMenuEntry("loop") { Children = kids };
        kids.Add(new MapMenuEntry("inner") { Children = [loop] });
        Assert.Throws<ArgumentException>(() => MapMenu.Add(loop));
    }

    [Fact]
    public void AnEntryListChangedIntoACycleAfterItWasAddedIsCutWhereItLoops()
    {
        var kids = new List<MapMenuEntry> { new("leaf") { Action = "a" } };
        var top = new MapMenuEntry("top") { Children = kids };
        Assert.True(MapMenu.Add(top).Ok);
        kids.Add(top);  // the mod's own list, changed later
        var row = MapMenuModel.Build(Click()).Single(i => !i.IsHeading);
        Assert.Equal(new[] { "leaf" }, row.Children.Select(c => c.Label));
        Assert.Contains(Logs, l => l.Contains("its own submenu"));
        // a provider's entry with a cycle is a bad entry: left out with a line, the others shown
        MapMenuModel.TestCaller = ("modB", "Mod B");
        var pk = new List<MapMenuEntry>();
        var bad = new MapMenuEntry("bad") { Children = pk };
        pk.Add(bad);
        MapMenu.AddProvider(MapScope.Anywhere, _ => [bad, new MapMenuEntry("good")]);
        Assert.Contains(MapMenuModel.Build(Click()), i => i.Label == "good");
        Assert.DoesNotContain(MapMenuModel.Build(Click()), i => i.Label == "bad");
    }

    [Fact]
    public void DisposingARegistrationRemovesIt()
    {
        var r = MapMenu.Add(new MapMenuEntry("Gone soon") { Scope = MapScope.Ground });
        Assert.True(MapMenuModel.Applies(null));
        r.Dispose();
        Assert.False(MapMenuModel.Applies(null));
        Assert.Empty(MapMenuModel.Build(Click()));
    }

    [Fact]
    public void ChoosingAnEntryRunsItsCallbackThenItsAction()
    {
        var order = new List<string>();
        MapActions.Handle("act", MapPermission.AnyPlayer, r =>
        {
            order.Add("server " + r.Argument);
            return MapActionResult.Done("moved");
        });
        MapActionResult? answer = null;
        var entry = new MapMenuEntry("Go", _ => order.Add("select")) { Action = "act", Argument = "arg", OnResult = r => answer = r };
        MapMenu.Add(entry);
        T.IsHosting = true;
        var item = MapMenuModel.Build(Click()).Single(i => !i.IsHeading);
        MapPopup.Select(Click(), item);
        T.RunAll();
        Assert.Equal(new[] { "select", "server arg" }, order);
        Assert.NotNull(answer);
        Assert.True(answer!.Ok);
        Assert.Equal("moved", answer.Message);
    }
}

public sealed class ActionTests : MapTestBase
{
    private static MapActionWire Wire(string mod = "modA", string action = "act", MapMarkerRef? marker = null, string? arg = null) =>
        new(7, mod, action, 1200.5, 3400.25, null, (byte)MapButton.Right, 0, marker, arg);

    private static MapSender From(uint player = 42, string name = "Hero") => new(new EntityId(player), name, 99, null, false);

    [Fact]
    public async Task TheServerServesWithTheConnectionsIdentityAndThePermission()
    {
        MapActionRequest? seen = null;
        MapActions.Handle("act", MapPermission.Custom(r => r.PlayerName == "Hero" ? null : "heroes only"), r =>
        {
            seen = r;
            return MapActionResult.Done();
        });
        var ok = await MapActionServer.Serve(Wire(arg: "x"), From(), 1000);
        Assert.True(ok.Ok);
        Assert.Equal(new EntityId(42), seen!.Player);
        Assert.Equal("Hero", seen.PlayerName);
        Assert.Equal(99ul, seen.AccountId);
        Assert.Equal(1200.5, seen.Position.X);
        Assert.Equal(3400.25, seen.Position.Z);
        Assert.Equal("x", seen.Argument);
        Assert.Equal("modA", seen.Mod);
        var no = await MapActionServer.Serve(Wire(), From(name: "Villain"), 1001);
        Assert.Equal(MapActionStatus.Refused, no.Status);
        Assert.Equal("heroes only", no.Reason);
    }

    // MapActionRequest.SteamId: the asker's SteamID64, read when the request is built from the connection's player (kiln.players
    // says it for a live player), 0 when unknown. A mod needs no Players.Find(r.Player) of its own, which fails for a player
    // who left while its handler waited.
    private const ulong HeroSteam = 76561198000000042UL;

    [Fact]
    public async Task TheRequestCarriesTheAskersSteamIdForALivePlayerAndZeroForAnUnknownOne()
    {
        MapIdentity.SteamLookup = e => e.Value == 42 ? HeroSteam : 0;
        var seen = new List<MapActionRequest>();
        MapActions.Handle("act", MapPermission.AnyPlayer, r =>
        {
            seen.Add(r);
            return MapActionResult.Done();
        });
        Assert.True((await MapActionServer.Serve(Wire(), From(), 1000)).Ok);
        Assert.True((await MapActionServer.Serve(Wire(), From(7, "Stranger"), 1001)).Ok);
        Assert.Equal(HeroSteam, seen[0].SteamId);
        Assert.Equal(99ul, seen[0].AccountId);  // the game's account id is still its own field
        Assert.Equal(0ul, seen[1].SteamId);
        Assert.Equal("Stranger", seen[1].PlayerName);
        // the permission check sees it too
        MapActions.Handle("only", MapPermission.Custom(r => r.SteamId == HeroSteam ? null : "linked players only"), _ => MapActionResult.Done());
        Assert.True((await MapActionServer.Serve(Wire(action: "only"), From(), 1002)).Ok);
        Assert.Equal("linked players only", (await MapActionServer.Serve(Wire(action: "only"), From(7), 1003)).Reason);
    }

    [Fact]
    public async Task TheSteamIdIsReadWhenTheRequestIsBuiltNotWhenTheHandlerLooksLater()
    {
        var present = true;
        MapIdentity.SteamLookup = e => present && e.Value == 42 ? HeroSteam : 0;
        var gate = new TaskCompletionSource();
        ulong before = 1, after = 1;
        MapActions.Handle("act", MapPermission.AnyPlayer, async r =>
        {
            before = r.SteamId;
            await gate.Task;  // the player leaves while the handler waits (a load, a teleport)
            after = r.SteamId;
            Assert.Equal(0ul, MapIdentity.Steam(r.Player));  // what a mod's own Players.Find(r.Player) would say now
            return MapActionResult.Done();
        });
        var run = MapActionServer.Serve(Wire(), From(), 1000);
        present = false;
        gate.SetResult();
        Assert.True((await run).Ok);
        Assert.Equal((HeroSteam, HeroSteam), (before, after));
    }

    [Fact]
    public async Task AServiceThatCannotSayGivesZeroNotAFailedAction()
    {
        MapIdentity.SteamLookup = _ => throw new NotSupportedException("kiln.players is not on this build");
        ulong steam = 1;
        MapActions.Handle("act", MapPermission.AnyPlayer, r =>
        {
            steam = r.SteamId;
            return MapActionResult.Done();
        });
        Assert.True((await MapActionServer.Serve(Wire(), From(), 1000)).Ok);
        Assert.Equal(0ul, steam);
        // nobody (no character yet) is refused before any lookup, as before
        var asked = false;
        MapIdentity.SteamLookup = _ => { asked = true; return HeroSteam; };
        Assert.Equal(MapActionStatus.Refused, (await MapActionServer.Serve(Wire(), new MapSender(EntityId.None, "", 0, null, false), 1001)).Status);
        Assert.False(asked);
    }

    [Fact]
    public async Task MarkerOwnerAnyOfAndAllOfAreHelpersNotDefaults()
    {
        var base1 = Marker("base:1", "modA");
        EntityId? Owner(MapActionRequest r) => r.Marker?.Id == "base:1" ? new EntityId(42) : null;
        var owner = MapPermission.MarkerOwner(Owner);
        var req = new MapActionRequest("a", "modA", new EntityId(42), "Hero", 0, default, base1, null);
        Assert.Null(owner.Check(req));
        Assert.Equal("only its owner may do this", owner.Check(req with { Player = new EntityId(43) }));
        Assert.Equal("this needs a marker", owner.Check(req with { Marker = null }));
        Assert.Null(MapPermission.AnyPlayer.Check(req));
        var deny = MapPermission.Custom(_ => "no");
        Assert.Null(MapPermission.AnyOf(deny, MapPermission.AnyPlayer).Check(req));
        Assert.Equal("no", MapPermission.AllOf(MapPermission.AnyPlayer, deny).Check(req));
        Assert.Equal("no", MapPermission.AnyOf(deny, deny).Check(req));
        await Task.CompletedTask;
    }

    [Fact]
    public async Task UnknownActionsThrowingHandlersAndTheRateAreAnswers()
    {
        var none = await MapActionServer.Serve(Wire(action: "nope"), From(), 1000);
        Assert.Equal(MapActionStatus.Failed, none.Status);
        Assert.Contains("no map action modA:nope", none.Reason);
        MapActions.Handle("boom", MapPermission.AnyPlayer, (Func<MapActionRequest, MapActionResult>)(_ => throw new InvalidOperationException("kaboom")));
        var b = await MapActionServer.Serve(Wire(action: "boom"), From(), 1000);
        Assert.Equal(MapActionStatus.Failed, b.Status);
        Assert.Contains(Logs, l => l.Contains("kaboom"));
        MapActions.Handle("act", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        // 20 a player per 10 s (the two above counted), then refused; another player is not limited by it
        MapActionResult last = MapActionResult.Done();
        for (var i = 0; i < 18; i++) last = await MapActionServer.Serve(Wire(), From(), 2000);
        Assert.True(last.Ok);
        var over = await MapActionServer.Serve(Wire(), From(), 2001);
        Assert.Equal(MapActionStatus.Refused, over.Status);
        Assert.True((await MapActionServer.Serve(Wire(), From(7), 2001)).Ok);
        Assert.True((await MapActionServer.Serve(Wire(), From(), 13_000)).Ok);  // 10 s later
        var nobody = await MapActionServer.Serve(Wire(), new MapSender(EntityId.None, "", 0, null, false), 2001);
        Assert.Equal(MapActionStatus.Refused, nobody.Status);
    }

    [Fact]
    public void DeclaringTwiceOrABadIdIsAnArgumentError()
    {
        MapActions.Handle("act", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        Assert.Throws<ArgumentException>(() => MapActions.Handle("act", MapPermission.AnyPlayer, _ => MapActionResult.Done()));
        Assert.Throws<ArgumentException>(() => MapActions.Handle("", MapPermission.AnyPlayer, _ => MapActionResult.Done()));
        Assert.Throws<ArgumentException>(() => MapActions.Handle(new string('a', 49), MapPermission.AnyPlayer, _ => MapActionResult.Done()));
        Assert.Throws<ArgumentNullException>(() => MapActions.Handle("x", null!, _ => MapActionResult.Done()));
        var h = MapActions.Handle("other", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        h.Dispose();
        Assert.Null(MapActionServer.Find("modA", "other"));
        // no cap on how many actions a mod declares (was 64 a mod; 0.2.0-dev.32.17)
        for (var i = 0; i < 300; i++) MapActions.Handle($"many.{i}", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        Assert.NotNull(MapActionServer.Find("modA", "many.299"));
    }

    [Fact]
    public async Task AReasonReachesTheClientWholeUpToTheAnswersWireField()
    {
        // was cut to 128 characters; now only kiln:map v1's answer field (512 UTF-8 bytes, what the client reads) cuts it
        var reason = new string('r', 500);
        MapActions.Handle("act", MapPermission.Custom(_ => reason), _ => MapActionResult.Done());
        T.OnRequest!(new MapActionWire(3, "modA", "act", 1, 2, null, 2, 0, null, null), From());
        T.RunAll();
        await Task.Yield();
        var (_, a) = Assert.Single(T.Answers);
        Assert.Equal(reason, a.Reason);
    }

    [Fact]
    public async Task AJoinedClientSendsAndTheAnswerCompletesTheTask()
    {
        var task = MapActions.Run("act", Click(Marker("base:1", "modA")), "arg");
        var sent = Assert.Single(T.Sent);
        Assert.Equal("modA", sent.Mod);
        Assert.Equal("act", sent.Action);
        Assert.Equal("base:1", sent.Marker!.Id);
        Assert.Equal("arg", sent.Argument);
        Assert.False(task.IsCompleted);
        // the server's side of the same wire
        MapActions.Handle("act", MapPermission.AnyPlayer, r => MapActionResult.Refuse("not yours " + r.Marker!.Id));
        T.OnRequest!(sent, From());
        T.RunAll();
        var (to, answer) = Assert.Single(T.Answers);
        Assert.Equal(sent.Request, answer.Request);
        T.OnAnswer!(answer);
        var r = await task;
        Assert.Equal(MapActionStatus.Refused, r.Status);
        Assert.Equal("not yours base:1", r.Reason);
    }

    [Fact]
    public async Task NoKilnOnTheServerASendFailureAndNoAnswerFail()
    {
        T.ServerHasKiln = false;
        Assert.Equal(MapActionStatus.Failed, (await MapActions.Run("act", Click())).Status);
        T.ServerHasKiln = true;
        T.SendOk = false;
        Assert.Equal(MapActionStatus.Failed, (await MapActions.Run("act", Click())).Status);
        T.SendOk = true;
        var t = MapActions.Run("act", Click());
        MapActionClient.Expire(T.NowMs + MapActionClient.TimeoutMs - 1);
        Assert.False(t.IsCompleted);
        MapActionClient.Expire(T.NowMs + MapActionClient.TimeoutMs);
        var r = await t;
        Assert.Equal("no answer from the server", r.Reason);
        Assert.Equal(0, MapActionClient.PendingCount);
    }

    [Fact]
    public async Task AHostedGameServesInProcessAsTheHostsPlayer()
    {
        MapActionRequest? seen = null;
        MapActions.Handle("act", MapPermission.AnyPlayer, r =>
        {
            seen = r;
            return MapActionResult.Done();
        });
        T.IsHosting = true;
        T.LocalPlayer = new EntityId(5);
        var task = MapActions.Run("act", Click());
        Assert.Empty(T.Sent);  // no network
        T.RunAll();
        Assert.True((await task).Ok);
        Assert.Equal(new EntityId(5), seen!.Player);
        Assert.True(seen.Hosted);
    }

    [Fact]
    public async Task AHostedActionThatNeverRunsFailsAfterTheTimeout()
    {
        T.IsHosting = true;
        var none = MapActions.Run("nope", Click());  // no such action: served at once, failed
        T.RunAll();
        Assert.Equal(MapActionStatus.Failed, (await none).Status);
        MapActions.Handle("act", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        var stuck = MapActions.Run("act", Click());   // its server step never comes (nothing runs the queue)
        Assert.Equal(1, MapActionClient.PendingCount);
        MapActionClient.Expire(T.NowMs + MapActionClient.TimeoutMs);
        Assert.Equal("no answer from the server", (await stuck).Reason);
        T.Server.Clear();
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task AHostedActionDoesNotStartAfterItsClientDeadline(bool clientTicked)
    {
        T.IsHosting = true;
        var calls = 0;
        MapActions.Handle("act", MapPermission.AnyPlayer, _ =>
        {
            calls++;
            return MapActionResult.Done();
        });
        var task = MapActions.Run("act", Click());
        T.NowMs += MapActionClient.TimeoutMs;
        if (clientTicked) MapActionClient.Expire(T.NowMs);
        T.RunAll();
        Assert.Equal(0, calls);
        Assert.True(task.IsCompleted);
        Assert.Equal("no answer from the server", (await task).Reason);
    }

    [Fact]
    public void TheWireRoundTrips()
    {
        var m = new MapMarkerRef("base:1", "modA", MarkerSource.Received, new MarkerIcon(0x8e313547), new WorldPosition(1, 2, 3));
        var w = new MapActionWire(9, "modA", "act", 4592.7, 3153.4, 12.5, 2, 3, m, "ü-arg");
        var bytes = new NetWriter();
        w.Encode(bytes);
        var r = new NetReader(bytes.ToArray());
        var back = MapActionWire.Decode(ref r);
        Assert.Equal(w, back);
        var none = new MapActionWire(1, "m", "a", 0, 0, null, 1, 0, null, null);
        var b2 = new NetWriter();
        none.Encode(b2);
        var r2 = new NetReader(b2.ToArray());
        Assert.Equal(none, MapActionWire.Decode(ref r2));
        var a = new MapAnswerWire(9, 1, "no", "");
        var b3 = new NetWriter();
        a.Encode(b3);
        var r3 = new NetReader(b3.ToArray());
        Assert.Equal(a, MapAnswerWire.Decode(ref r3));
        Assert.Equal(MapActionStatus.Refused, a.Result.Status);
        // a NaN position is refused
        var bad = new MapActionWire(1, "m", "a", double.NaN, 0, null, 1, 0, null, null);
        var b4 = new NetWriter();
        bad.Encode(b4);
        Assert.Throws<NetFormatException>(() =>
        {
            var r4 = new NetReader(b4.ToArray());
            MapActionWire.Decode(ref r4);
        });
    }

    [Fact]
    public async Task TheLabEntryIsOffWithoutItsSwitch()
    {
        MapActionsLab.LabOverride = false;
        Assert.Equal(MapActionStatus.Failed, (await MapActionsLab.Submit(new EntityId(1), "modA", "act", default)).Status);
    }
}

public sealed class AbiTests
{
    [Fact]
    public unsafe void TheMirrorsMatchTheHeaders()
    {
        Assert.Equal(168, sizeof(MapNative.View));  // KILN_MAP_VIEW_HOVER_SIZE (v1: 128, MapNative.ViewV1Size)
        Assert.Equal(MapNative.ViewV1Size, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.HoverX)));
        Assert.Equal(152, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.HoverType)));
        Assert.Equal(156, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.HoverMarker)));
        Assert.Equal(160, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.HoverName)));
        Assert.Equal(40, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.MapX)));
        Assert.Equal(72, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.WorldWidth)));
        Assert.Equal(92, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.ViewportX)));
        Assert.Equal(120, (int)Marshal.OffsetOf<MapNative.View>(nameof(MapNative.View.HudScreen)));
        Assert.Equal(8, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.ReadView)));  // v1's view slot stays
        Assert.Equal(176, sizeof(MapNative.MarkerRow));
        Assert.Equal(16, (int)Marshal.OffsetOf<MapNative.MarkerRow>(nameof(MapNative.MarkerRow.X)));
        Assert.Equal(40, (int)Marshal.OffsetOf<MapNative.MarkerRow>("Owner"));
        Assert.Equal(105, (int)Marshal.OffsetOf<MapNative.MarkerRow>("Key"));
        Assert.Equal(40, sizeof(MapNative.MarkersTable));  // v3 tail; v2 prefix remains 32 bytes (MapRowDetailsTests)
    }
}
