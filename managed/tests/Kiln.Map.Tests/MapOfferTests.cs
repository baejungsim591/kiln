// SPDX-License-Identifier: MIT
// Map offers (MapActions.Offer, OfferProvider, SetMenuTrigger, RefreshOffers; KILN-ASK item 1 from Kilnwarden,
// 0.2.0-dev.32.17): who is sent what and when, the wire of kiln:map.offers, the offers in Kiln's map menu without the mod,
// the run and its toast, the server's trigger at the press, a provider's submenu (joined and hosted), and no Kiln caps.
using System.Numerics;
using System.Text;
using Kiln;
using Xunit;

namespace MapTests;

/// <summary>kiln:map.offers in tests: every message goes through its encoding and back, as on the wire.</summary>
internal sealed class FakeOfferTransport : IMapOfferTransport
{
    public bool IsServer { get; set; } = true;
    public bool ServerHasOffers { get; set; } = true;
    public int MaxMessageBytes { get; set; } = 256 * 1024;
    public List<MapSender> Joined = new();
    public readonly List<(MapSender To, MapOffersWire Part)> Offers = new();
    public readonly List<MapProvideWire> Provides = new();
    public readonly List<(MapSender To, MapProvidedWire Answer)> Answers = new();
    public Action<MapOffersWire>? OnOffers;
    public Action<MapProvideWire, MapSender>? OnProvide;
    public Action<MapProvidedWire>? OnProvided;
    public Action? OnLost;

    public void Open(Action<MapOffersWire> onOffers, Action<MapProvideWire, MapSender> onProvide, Action<MapProvidedWire> onProvided,
        Action onServerLost) => (OnOffers, OnProvide, OnProvided, OnLost) = (onOffers, onProvide, onProvided, onServerLost);

    public IReadOnlyList<MapSender> Peers() => Joined.ToArray();

    public bool SendOffers(MapSender to, MapOffersWire part)
    {
        Offers.Add((to, Wire(part, static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r))));
        return true;
    }

    public bool SendProvide(MapProvideWire request)
    {
        Provides.Add(Wire(request, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvideWire.Decode(ref r)));
        return true;
    }

    public bool AnswerProvide(MapSender to, MapProvidedWire answer)
    {
        Answers.Add((to, Wire(answer, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvidedWire.Decode(ref r))));
        return true;
    }

    private delegate T Decoder<T>(ref NetReader r);

    private T Wire<T>(T m, Action<T, NetWriter> encode, Decoder<T> decode)
    {
        var w = new NetWriter();
        encode(m, w);
        Assert.True(w.Length <= MaxMessageBytes, $"a {typeof(T).Name} of {w.Length} bytes is over the channel's {MaxMessageBytes}");
        var r = new NetReader(w.ToArray());
        var back = decode(ref r);
        Assert.True(r.End, "the whole message was read");
        return back;
    }

    /// <summary>The offers <paramref name="to"/> was last sent (its last sync, all parts).</summary>
    public List<MapOfferEntry> Last(MapSender to)
    {
        var mine = Offers.Where(o => ReferenceEquals(o.To.Peer, to.Peer)).ToList();
        Assert.NotEmpty(mine);
        var sync = mine[^1].Part.Sync;
        return mine.Where(o => o.Part.Sync == sync).OrderBy(o => o.Part.Part).SelectMany(o => o.Part.Entries).ToList();
    }

    public int SyncsTo(MapSender to) => Offers.Where(o => ReferenceEquals(o.To.Peer, to.Peer)).Select(o => o.Part.Sync).Distinct().Count();
}

public sealed class OfferServerTests : MapTestBase
{
    private static MapSender Joined(uint player, string name, ulong account) => new(new EntityId(player), name, account, new object(), false);

    [Fact]
    public void AnOfferGoesOnlyToThePlayersItsActionsPermissionLetsThrough()
    {
        var seen = new List<MapActionRequest>();
        MapActions.Handle("place", MapPermission.Custom(r =>
        {
            seen.Add(r);
            return r.AccountId == 7 ? null : "linked panel accounts only";
        }), _ => MapActionResult.Done());
        MapActions.Offer("place", new MapOffer("Place a Flame Altar here") { Scope = MapScope.Ground, Argument = "small", Order = 3 });
        var linked = Joined(1, "Ana", 7);
        var other = Joined(2, "Bo", 8);
        OT.Joined = [linked, other];
        MapOfferServer.Tick();
        var e = Assert.Single(OT.Last(linked));
        Assert.Equal(("modA", "Mod A", "place"), (e.Mod, e.ModName, e.Id));
        Assert.Equal(1, e.Scope.WireKind);  // ground
        var node = Assert.Single(e.Nodes);
        Assert.Equal(("Place a Flame Altar here", "small", 3, -1), (node.Label, node.Argument, node.Order, node.Parent));
        Assert.Empty(OT.Last(other));  // its list is sent, empty
        // the check is the run's permission, with no click: OfferCheck, the origin, no marker, the offer's argument
        Assert.All(seen, r =>
        {
            Assert.True(r.OfferCheck);
            Assert.Null(r.Marker);
            Assert.Equal(default, r.Position);
            Assert.Equal("small", r.Argument);
        });
        Assert.Equal(new[] { 1u, 2u }, seen.Select(r => r.Player.Value));
    }

    [Fact]
    public void TheOfferCheckAndTheProviderRunSeeTheSteamIdOfThePlayerTheyAreFor()
    {
        MapIdentity.SteamLookup = e => e.Value == 1 ? 76561198000000001UL : 0;
        var checks = new List<(uint Player, ulong Steam)>();
        MapActions.Handle("place", MapPermission.Custom(r =>
        {
            checks.Add((r.Player.Value, r.SteamId));
            return null;
        }), _ => MapActionResult.Done());
        MapActions.Offer("place", new MapOffer("Place"));
        var provided = new List<ulong>();
        MapActions.OfferProvider("place", r =>
        {
            provided.Add(r.SteamId);
            return [new MapOffer("ok")];
        });
        OT.Joined = [Joined(1, "Ana", 7), Joined(2, "Bo", 8)];
        MapOfferServer.Tick();
        Assert.Contains((1u, 76561198000000001UL), checks);
        Assert.Contains((2u, 0UL), checks);
        var w = new MapProvideWire(1, 0, 0, null, 2, 0, null, [("modA", "place")]);
        MapOfferServer.ServeProvide(w, Joined(1, "Ana", 7), 1000);
        MapOfferServer.ServeProvide(w, Joined(2, "Bo", 8), 1001);
        Assert.Equal([76561198000000001UL, 0UL], provided);
    }

    [Fact]
    public void SentAtJoinAndAgainOnlyWhenSomethingChanged()
    {
        var a = Joined(1, "Ana", 7);
        var b = Joined(2, "Bo", 8);
        OT.Joined = [a];
        MapOfferServer.Tick();
        Assert.Empty(OT.Offers);  // nothing was ever offered here: no traffic
        MapActions.Handle("place", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        var offer = MapActions.Offer("place", new MapOffer("Place"));
        MapOfferServer.Tick();
        MapOfferServer.Tick();
        Assert.Equal(1, OT.SyncsTo(a));
        OT.Joined = [a, b];  // b joins: only b is sent
        MapOfferServer.Tick();
        Assert.Equal((1, 1), (OT.SyncsTo(a), OT.SyncsTo(b)));
        MapActions.RefreshOffers(b.Player);  // one player
        MapOfferServer.Tick();
        Assert.Equal((1, 2), (OT.SyncsTo(a), OT.SyncsTo(b)));
        MapOfferServer.Changed();  // Kiln.Permissions' rules changed (PermissionsChangedEvent), or an action came or went
        MapOfferServer.Tick();
        Assert.Equal((2, 3), (OT.SyncsTo(a), OT.SyncsTo(b)));
        MapActions.RefreshOffers();  // everyone
        MapOfferServer.Tick();
        Assert.Equal((3, 4), (OT.SyncsTo(a), OT.SyncsTo(b)));
        offer.Dispose();  // gone: everyone gets an empty list
        MapOfferServer.Tick();
        Assert.Empty(OT.Last(a));
        Assert.Empty(OT.Last(b));
        // a player whose character changed (another entity) is sent again; one who left is forgotten
        OT.Joined = [a with { Player = new EntityId(11) }];
        MapOfferServer.Tick();
        Assert.Equal(5, OT.SyncsTo(a));
        Assert.Equal(1, MapOfferServer.SentCount);
        // a joined game (no server world here) sends nothing
        OT.IsServer = false;
        MapActions.RefreshOffers();
        var before = OT.Offers.Count;
        MapOfferServer.Tick();
        Assert.Equal(before, OT.Offers.Count);
    }

    [Fact]
    public void AnOfferWithoutItsActionGoesToNobodyUntilTheActionIsDeclared()
    {
        var a = Joined(1, "Ana", 7);
        OT.Joined = [a];
        MapActions.Offer("place", new MapOffer("Place"));
        MapOfferServer.Tick();
        Assert.Empty(OT.Last(a));
        Assert.Contains(Logs, l => l.Contains("has no map action of that id"));
        var h = MapActions.Handle("place", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        MapOfferServer.Tick();
        Assert.Single(OT.Last(a));
        h.Dispose();
        MapOfferServer.Tick();
        Assert.Empty(OT.Last(a));
    }

    [Fact]
    public void MarkerOwnerLetsTheOfferCheckThroughAndTheRunChecksTheMarker()
    {
        var owner = MapPermission.MarkerOwner(r => r.Marker?.Id == "base:1" ? new EntityId(42) : null);
        var probe = new MapActionRequest("a", "modA", new EntityId(43), "Bo", 0, default, null, null) { OfferCheck = true };
        Assert.Null(owner.Check(probe));
        Assert.Equal("this needs a marker", owner.Check(probe with { OfferCheck = false }));
        Assert.Equal("only its owner may do this", owner.Check(probe with { Marker = Marker("base:1", "modA") }));
        Assert.Equal("only an admin may do this", MapPermission.AllOf(owner, MapPermission.Custom(_ => "only an admin may do this")).Check(probe));
    }

    [Fact]
    public void BadOffersAreArgumentErrorsAndThereIsNoCapOnSize()
    {
        MapActions.Offer("ok", new MapOffer("") { LabelKey = "offer.place" });  // a key alone is a label
        Assert.Throws<ArgumentException>(() => MapActions.Offer("ok", new MapOffer("again")));  // already offered
        Assert.Throws<ArgumentException>(() => MapActions.Offer("", new MapOffer("x")));
        Assert.Throws<ArgumentException>(() => MapActions.Offer(new string('a', 49), new MapOffer("x")));  // kiln:map's id field
        Assert.Throws<ArgumentNullException>(() => MapActions.Offer("n1", null!));
        Assert.Throws<ArgumentNullException>(() => MapActions.Offer("n2", new MapOffer(null!)));
        Assert.Throws<ArgumentNullException>(() => MapActions.Offer("n3", new MapOffer("x") { Scope = null! }));
        Assert.Throws<ArgumentNullException>(() => MapActions.Offer("n4", new MapOffer("x") { Children = [null!] }));
        Assert.Throws<ArgumentException>(() => MapActions.Offer("e1", new MapOffer("")));
        Assert.Throws<ArgumentException>(() => MapActions.Offer("e2", new MapOffer("x") { Children = [new MapOffer("y") { Argument = new string('é', 257) }] }));
        MapActions.Offer("arg", new MapOffer("x") { Argument = new string('a', MapActions.MaxArgumentBytes) });
        // no cap: a thousand children, and a submenu 20 000 deep (flattened without recursion)
        MapActions.Offer("wide", new MapOffer("Pick") { Children = Enumerable.Range(0, 1000).Select(i => new MapOffer($"#{i}") { Argument = $"{i}" }).ToArray() });
        var deep = new MapOffer("leaf") { Argument = "bottom" };
        for (var i = 0; i < 20_000; i++) deep = new MapOffer($"level {i}") { Children = [deep] };
        MapActions.Offer("deep", deep);
        // a submenu holding its own entry has no end: refused; one entry shared by two submenus is fine
        var shared = new MapOffer("shared") { Argument = "s" };
        var twice = new MapOffer("Two") { Children = [new MapOffer("A") { Children = [shared] }, new MapOffer("B") { Children = [shared] }] };
        MapActions.Offer("twice", twice);
        Assert.Equal(new[] { "Two", "A", "shared", "B", "shared" }, MapOfferServer.Flatten(twice, null).Select(f => f.Label));
        var kids = new List<MapOffer>();
        var loop = new MapOffer("loop") { Children = kids };
        kids.Add(new MapOffer("inner") { Children = [loop] });
        Assert.Throws<ArgumentException>(() => MapActions.Offer("loop", loop));
        Assert.Throws<ArgumentNullException>(() => MapActions.OfferProvider("p", null!));
        MapActions.OfferProvider("p", _ => []);
        Assert.Throws<ArgumentException>(() => MapActions.OfferProvider("p", _ => []));
    }

    [Fact]
    public void TheMenuTriggerIsSentWithTheOffersAndLaterWins()
    {
        var a = Joined(1, "Ana", 7);
        OT.Joined = [a];
        Assert.Null(MapActions.MenuTrigger);
        var shift = MapActions.SetMenuTrigger(MapTrigger.RightClickWith(KeyMods.Shift));
        MapOfferServer.Tick();
        Assert.Equal(KeyMods.Shift, OT.Offers[^1].Part.Trigger!.Mods);  // a trigger alone is sent too, with no offer
        var ctrl = MapActions.SetMenuTrigger(MapTrigger.RightClickWith(KeyMods.Ctrl));
        Assert.Equal(KeyMods.Ctrl, MapActions.MenuTrigger!.Mods);
        MapOfferServer.Tick();
        Assert.Equal(KeyMods.Ctrl, OT.Offers[^1].Part.Trigger!.Mods);
        ctrl.Dispose();
        MapOfferServer.Tick();
        Assert.Equal(KeyMods.Shift, OT.Offers[^1].Part.Trigger!.Mods);
        Assert.Contains(Logs, l => l.Contains("Shift+right-click") && l.Contains("later wins"));
        shift.Dispose();
        MapOfferServer.Tick();
        Assert.Null(OT.Offers[^1].Part.Trigger);
        Assert.Null(MapActions.MenuTrigger);
        MapActions.SetMenuTrigger(MapTrigger.Never);
        MapOfferServer.Tick();
        Assert.True(OT.Offers[^1].Part.Trigger!.IsNever);
    }

    [Fact]
    public void ALongListGoesInPartsAndAnOfferLargerThanAMessageIsLeftOutWithALine()
    {
        MapActions.Handle("place", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        for (var i = 0; i < 40; i++) MapActions.Handle($"a{i}", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        MapActions.Offer("place", new MapOffer(new string('x', 3000)));  // larger than one message below
        for (var i = 0; i < 40; i++) MapActions.Offer($"a{i}", new MapOffer($"Entry {i}") { Argument = new string('a', 100) });
        OT.MaxMessageBytes = 1024;
        var a = Joined(1, "Ana", 7);
        OT.Joined = [a];
        MapOfferServer.Tick();
        var parts = OT.Offers.Select(o => o.Part).ToList();
        Assert.True(parts.Count > 3);
        Assert.All(parts, p => Assert.Equal(parts.Count, p.Parts));
        Assert.Equal(Enumerable.Range(0, parts.Count).Select(i => (ushort)i), parts.Select(p => p.Part));
        Assert.Equal(Enumerable.Range(0, 40).Select(i => $"a{i}"), OT.Last(a).Select(e => e.Id));
        Assert.Contains(Logs, l => l.Contains("its map offer place is") && l.Contains("maxMessageBytes"));
    }

    [Fact]
    public void AProvidersSubmenuIsServedWithTheClickAfterThePermission()
    {
        var calls = new List<MapActionRequest>();
        MapActions.Handle("give", MapPermission.Custom(r => r.PlayerName == "Ana" ? null : "no"), _ => MapActionResult.Done());
        MapActions.Offer("give", new MapOffer("Give to") { Children = [new MapOffer("Myself") { Argument = "self" }] });
        MapActions.OfferProvider("give", r =>
        {
            calls.Add(r);
            return [new MapOffer("Bo") { Argument = "bo", Order = 2 }, new MapOffer("Cy") { Argument = "cy", Order = 1, Children = [new MapOffer("Cy's base") { Argument = "cy:base" }] }];
        });
        var m = Marker("altar:1", "modA");
        var w = new MapProvideWire(5, 1200, 3400, 12, (byte)MapButton.Right, (byte)KeyMods.Shift, m, [("modA", "give"), ("modA", "give"), ("modA", "nope")]);
        var ana = Joined(1, "Ana", 7);
        OT.OnProvide!(w, ana);
        var (to, answer) = Assert.Single(OT.Answers);
        Assert.Same(ana.Peer, to.Peer);
        Assert.Equal(5u, answer.Request);
        var (mod, id, nodes) = Assert.Single(answer.Results);  // asked twice, served once; an unknown offer is left out
        Assert.Equal(("modA", "give"), (mod, id));
        Assert.Equal(new (string, int, string?)[] { ("Bo", -1, "bo"), ("Cy", -1, "cy"), ("Cy's base", 1, "cy:base") }, nodes.Select(n => (n.Label, n.Parent, n.Argument)));
        var r = Assert.Single(calls);
        Assert.False(r.OfferCheck);
        Assert.Equal((1200.0, 3400.0, 12.0), (r.Position.X, r.Position.Z, r.Height!.Value));
        Assert.Equal("altar:1", r.Marker!.Id);
        Assert.True(r.TimeLeft > TimeSpan.Zero);
        // refused by the permission: nothing (and the provider does not run); a throwing provider adds nothing
        OT.OnProvide!(w, Joined(2, "Bo", 8));
        Assert.Empty(OT.Answers[^1].Answer.Results);
        Assert.Single(calls);
        MapActions.Handle("boom", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        MapActions.Offer("boom", new MapOffer("Boom"));
        MapActions.OfferProvider("boom", _ => throw new InvalidOperationException("provider kaboom"));
        OT.OnProvide!(w with { Offers = [("modA", "boom")] }, ana);
        Assert.Empty(OT.Answers[^1].Answer.Results);
        Assert.Contains(Logs, l => l.Contains("provider kaboom"));
    }

    [Fact]
    public void AProvidersBadEntriesAreLeftOutAndAPlayersRequestsAreRateLimited()
    {
        MapActions.Handle("give", MapPermission.AnyPlayer, _ => MapActionResult.Done());
        MapActions.Offer("give", new MapOffer("Give to"));
        var kids = new List<MapOffer>();
        var loop = new MapOffer("loop") { Children = kids };
        kids.Add(new MapOffer("again") { Children = [loop] });
        MapActions.OfferProvider("give", _ => [new MapOffer("ok"), new MapOffer("") , new MapOffer("long") { Argument = new string('a', 600) }, null!, loop]);
        var w = new MapProvideWire(1, 0, 0, null, 2, 0, null, [("modA", "give")]);
        var from = Joined(1, "Ana", 7);
        var a = MapOfferServer.ServeProvide(w, from, 1000);
        // the cycle's entries up to where it loops stay; the entry that loops back is left out with a line
        Assert.Equal(new[] { "ok", "loop", "again" }, a.Results.Single().Nodes.Select(n => n.Label));
        Assert.Equal(4, Logs.Count(l => l.Contains("gave a bad entry")));
        // anti-abuse, as kiln:map's requests: 20 a player per 10 s (the one above counted)
        for (var i = 0; i < 19; i++) Assert.Single(MapOfferServer.ServeProvide(w, from, 2000).Results);
        Assert.Empty(MapOfferServer.ServeProvide(w, from, 2001).Results);
        Assert.Single(MapOfferServer.ServeProvide(w, Joined(2, "Bo", 8), 2001).Results);
        Assert.Single(MapOfferServer.ServeProvide(w, from, 13_000).Results);
    }
}

public sealed class OfferClientTests : MapTestBase
{
    private static MapOfferNode N(string label, int parent = -1, string? arg = null, int order = 0, params (string, string)[] labels) =>
        new(parent, label, labels, order, arg);

    private static MapOfferEntry E(string id, MapScope scope, bool provider = false, string? group = null, params MapOfferNode[] nodes) =>
        new("srv", "Kilnwarden", id, scope, group, provider, nodes);

    private static Vector2 At(MapView v, double x, double z) => v.WorldToScreen(new WorldPosition(x, 0, z));

    [Fact]
    public void OffersShowInKilnsMenuWithoutTheModAndRunItsActionOnTheServer()
    {
        MapOfferClient.Apply([
            E("place", MapScope.Ground, nodes: N("Place a Flame Altar here", arg: "small")),
            E("owner", MapScope.OwnMarkers("altar:"), nodes: [N("Set owner"), N("Me", 0, "me", 2), N("My team", 0, "team", 1)]),
        ], null);
        Assert.Equal(2, MapOfferClient.Count);
        var ground = MapMenuModel.Build(Click());
        Assert.Equal(new[] { "Kilnwarden", "Place a Flame Altar here" }, ground.Select(i => i.Label));
        Assert.True(ground[0].IsHeading);
        var onAltar = MapMenuModel.Build(Click(Marker("altar:3", "srv")));  // "own" markers: the offering mod's
        var owner = onAltar[1];
        Assert.Equal("Set owner", owner.Label);
        Assert.Equal(new[] { "My team", "Me" }, owner.Children.Select(c => c.Label));  // by order
        Assert.Empty(MapMenuModel.Build(Click(Marker("altar:3", "other-mod"))));  // another mod's marker: neither applies
        // choosing it runs the offering mod's action on the server, with the entry's argument (kiln:map v1, unchanged)
        var click = Click(Marker("altar:3", "srv"));
        MapPopup.Select(click, owner.Children[1]);
        var sent = Assert.Single(T.Sent);
        Assert.Equal(("srv", "owner", "me", "altar:3"), (sent.Mod, sent.Action, sent.Argument, sent.Marker!.Id));
        // the answer is Kiln's toast: an ok's message too (no mod here shows it), a refusal or failure with the label
        var item = ground[1];
        Assert.Equal(("Placed: base 12", ToastKind.Success), MapPopup.Toast(item, MapActionResult.Done("Placed: base 12")));
        Assert.Null(MapPopup.Toast(item, MapActionResult.Done()));
        Assert.Equal(("Place a Flame Altar here: too steep", ToastKind.Warning), MapPopup.Toast(item, MapActionResult.Refuse("too steep")));
        Assert.Equal(ToastKind.Error, MapPopup.Toast(item, MapActionResult.Fail("x"))!.Value.Kind);
        // a mod's own entry keeps showing nothing for an ok
        MapMenu.Add(new MapMenuEntry("Mine") { Action = "act" });
        var mine = MapMenuModel.Build(Click()).Single(i => i.Label == "Mine");
        Assert.Null(MapPopup.Toast(mine, MapActionResult.Done("hi")));
    }

    [Fact]
    public void LabelsFollowTheGamesLanguage()
    {
        var node = N("Place here", labels: [("de", "Hier platzieren"), ("en", "Place a Flame Altar here"), ("pt-br", "Colocar aqui")]);
        Assert.Equal("Hier platzieren", MapOfferClient.Label(node, ModLocale.LookupOrder("de-de")));
        Assert.Equal("Colocar aqui", MapOfferClient.Label(node, ModLocale.LookupOrder("pt-br")));
        Assert.Equal("Place a Flame Altar here", MapOfferClient.Label(node, ModLocale.LookupOrder("fr-fr")));  // English, as a mod's own texts
        Assert.Equal("Place here", MapOfferClient.Label(N("Place here"), ModLocale.LookupOrder("de-de")));
    }

    [Fact]
    public void TheServersTriggerOpensKilnsMenuWhereAnOfferAppliesWhileNoModHereMovedTheGamesMenu()
    {
        var v = ViewOf(Data());
        Markers = [new MapMarkerRow(MarkerSource.Received, 7, new WorldPosition(5000, 0, 5000), "srv", "altar:1")];
        var clicks = new List<MapClick>();
        Action<MapClick> h = clicks.Add;
        Map.Clicked += h;
        MapOfferClient.Apply([E("place", MapScope.Ground, nodes: N("Place"))], MapTrigger.RightClickWith(KeyMods.Shift));
        Assert.Equal(KeyMods.Shift, MapMenu.ServerTrigger!.Mods);
        var ground = At(v, 3000, 2000);
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.Shift, ground));                 // Kiln's menu, kept from the game
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.None, ground));                 // the plain right-click stays the game's
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.Shift, At(v, 5000, 5000)));     // no offer applies on the marker
        Assert.False(MapRuntime.Press(MapButton.Left, KeyMods.Shift, ground));
        T.RunAll();
        Assert.Equal(new[] { true, false, false, false }, clicks.Select(c => c.OpenedMenu));
        Assert.Equal(new[] { false, true, true, true }, clicks.Select(c => c.ReachedGame));
        Assert.True(MapPopup.IsOpen);
        Assert.Equal("Place", MapPopup.Items!.Single(i => !i.IsHeading).Label);
        MapMenu.Close();
        // a mod here that moved the game's menu wins: its rules, the server's trigger does not apply
        clicks.Clear();
        var bind = MapGameMenu.Rebind(MapTrigger.RightClickWith(KeyMods.Ctrl));
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.Shift, ground));   // not the game's trigger: kept, no menu
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.None, ground));    // Kiln's menu, the client mod's way
        T.RunAll();
        Assert.Equal(new[] { false, true }, clicks.Select(c => c.OpenedMenu));
        bind.Dispose();
        MapMenu.Close();
        // the server's trigger alone, with no offer that applies, takes nothing
        MapOfferClient.Apply([], MapTrigger.RightClick);
        Assert.False(MapRuntime.Press(MapButton.Right, KeyMods.None, ground));
        MapOfferClient.Clear("test");
        Assert.Null(MapMenu.ServerTrigger);
        Map.Clicked -= h;
    }

    [Fact]
    public void PartsAreShownOnceAllCameAndAnOlderSyncIsNotShown()
    {
        var one = E("a", MapScope.Ground, nodes: N("A"));
        var two = E("b", MapScope.Ground, nodes: N("B"));
        OT.OnOffers!(new MapOffersWire(5, 1, 2, null, [two]));
        Assert.Equal(0, MapOfferClient.Count);
        OT.OnOffers!(new MapOffersWire(5, 1, 2, null, [two]));  // the same part again: ignored
        OT.OnOffers!(new MapOffersWire(5, 0, 2, null, [one]));
        Assert.Equal(new[] { "A", "B" }, MapMenuModel.Build(Click()).Where(i => !i.IsHeading).Select(i => i.Label));
        OT.OnOffers!(new MapOffersWire(4, 0, 1, null, []));  // older than what is shown
        Assert.Equal(2, MapOfferClient.Count);
        OT.OnOffers!(new MapOffersWire(6, 0, 1, null, [one]));
        Assert.Equal(1, MapOfferClient.Count);
        OT.OnLost!();  // the connection went: the offers go
        Assert.Equal(0, MapOfferClient.Count);
        Assert.Empty(MapMenuModel.Build(Click()));
        OT.OnOffers!(new MapOffersWire(1, 0, 1, null, [two]));  // another server's numbers start again
        Assert.Equal(1, MapOfferClient.Count);
    }

    [Fact]
    public void OffersAndTheModsOwnEntriesShowAllWithNoKilnLimits()
    {
        var longLabel = new string('o', 5_000);
        MapOfferClient.Apply(Enumerable.Range(0, 200).Select(i => E($"o{i}", MapScope.Ground, nodes: N(i == 0 ? longLabel : $"Offer {i}"))).ToArray(), null);
        for (var i = 0; i < 100; i++) MapMenu.Add(new MapMenuEntry($"Mine {i}"));
        var items = MapMenuModel.Build(Click()).Where(i => !i.IsHeading).ToList();
        Assert.Equal(200, items.Count(i => i.Offer is not null));
        Assert.Equal(100, items.Count(i => i.Offer is null));
        Assert.Contains(items, i => i.Label == longLabel);  // labels are not cut
        // and a submenu of any depth is built without recursion
        var nodes = new List<MapOfferNode> { N("top") };
        for (var i = 1; i < 30_000; i++) nodes.Add(N($"level {i}", i - 1, $"{i}"));
        MapOfferClient.Apply([E("deep", MapScope.Ground, nodes: nodes.ToArray())], null);
        var row = MapMenuModel.Build(Click()).Single(i => i.Offer is not null);
        var depth = 0;
        for (var r = row; r.Children.Count > 0; r = r.Children[0]) depth++;
        Assert.Equal(29_999, depth);
    }

    [Fact]
    public void AProvidersSubmenuComesAfterTheMenuOpensAndWithoutAnAnswerTheStaticEntriesStay()
    {
        MapOfferClient.Apply([
            E("give", MapScope.Ground, provider: true, nodes: [N("Give to"), N("Myself", 0, "self")]),
            E("only", MapScope.Ground, provider: true, group: "Admin", nodes: N("Players")),
            E("place", MapScope.Ground, nodes: N("Place")),
        ], null);
        var click = Click();
        var items = MapMenuModel.Build(click);
        var give = items.Single(i => i.Label == "Give to");
        Assert.Equal(new[] { "Myself", MapOfferClient.WaitingLabel }, give.Children.Select(c => c.Label));
        Assert.False(give.Children[1].Enabled);
        MapPopup.Open(click, items);
        MapOfferClient.Opened(click, items);
        var req = Assert.Single(OT.Provides);
        Assert.Equal(new[] { ("srv", "give"), ("srv", "only") }, req.Offers);
        Assert.Equal((click.Position.X, click.Position.Z), (req.X, req.Z));
        // the answer: "give" gets two players (the static entry first), "only" gets nothing and leaves with its heading
        OT.OnProvided!(new MapProvidedWire(req.Request, [("srv", "give", new[] { N("Bo", arg: "bo", order: 2), N("Cy", arg: "cy", order: 1) })]));
        var now = MapPopup.Items!;
        Assert.Equal(new[] { "Kilnwarden", "Give to", "Place" }, now.Select(i => i.Label));
        Assert.Equal(new[] { "Myself", "Cy", "Bo" }, now[1].Children.Select(c => c.Label));
        Assert.Equal("cy", now[1].Children[1].Entry!.Argument);
        Assert.Equal("give", now[1].Children[1].Entry!.Action);
        OT.OnProvided!(new MapProvidedWire(req.Request, []));  // a late or second answer changes nothing
        Assert.Same(now, MapPopup.Items);
        MapMenu.Close();
        // no answer within a map action's wait: the static entries stay, and a menu left with nothing closes
        MapOfferClient.Apply([E("only", MapScope.Ground, provider: true, nodes: N("Players"))], null);
        var c2 = Click();
        var i2 = MapMenuModel.Build(c2);
        MapPopup.Open(c2, i2);
        MapOfferClient.Opened(c2, i2);
        MapOfferClient.Expire(T.NowMs + MapActionClient.TimeoutMs - 1);
        Assert.True(MapPopup.IsOpen);
        MapOfferClient.Expire(T.NowMs + MapActionClient.TimeoutMs);
        Assert.False(MapPopup.IsOpen);
    }

    [Fact]
    public void FromTheServersSendToTheMenuAndAProvidersAnswerInAHostedGame()
    {
        // the server half: this process hosts (MapActions.Run's hosted path); the host's own game is a peer like any other
        MapActions.Handle("give", MapPermission.AnyPlayer, r => MapActionResult.Done($"given to {r.Argument}"));
        MapActions.Offer("give", new MapOffer("Give to") { Scope = MapScope.Ground });
        MapActions.OfferProvider("give", r => [new MapOffer($"Player near {r.Position.X:0}") { Argument = "p1" }]);
        MapActions.SetMenuTrigger(MapTrigger.RightClickWith(KeyMods.Shift));
        var host = new MapSender(new EntityId(42), "host", 0, new object(), true);
        OT.Joined = [host];
        MapOfferServer.Tick();
        foreach (var (_, part) in OT.Offers) OT.OnOffers!(part);  // the host's game gets them as a joined one would
        Assert.Equal(KeyMods.Shift, MapMenu.ServerTrigger!.Mods);
        T.IsHosting = true;
        var v = ViewOf(Data());
        Assert.True(MapRuntime.Press(MapButton.Right, KeyMods.Shift, At(v, 3000, 2000)));
        T.RunAll();  // the menu opens, the provider runs on the server's tick (in-process), the answer comes back
        Assert.Empty(OT.Provides);  // no network
        var give = MapPopup.Items!.Single(i => i.Label == "Give to");
        var child = Assert.Single(give.Children);
        Assert.Equal("Player near 3000", child.Label);
        MapPopup.Select(MapPopup.OpenClick!, child);
        T.RunAll();
        Assert.Equal("modA", child.ModId);
        MapMenu.Close();
    }

    [Fact]
    public void TheWireRoundTripsAndRefusesWhatIsNotWellFormed()
    {
        var all = new[] { MapScope.Anywhere, MapScope.Ground, MapScope.AnyMarker, MapScope.OwnMarkers("base:"), MapScope.MarkersOf("other", "x:"), MapScope.MarkerIcon(new MarkerIcon(0x8e313547)) };
        var entries = all.Select((s, i) => new MapOfferEntry("srv", "Kilnwarden", $"id{i}", s, i == 2 ? "Admin" : null, i == 3,
            [N("Top", arg: "ü-arg", order: -4, labels: [("de", "Oben")]), N("Child", 0, null, 7)])).ToArray();
        foreach (var trigger in new[] { null, MapTrigger.Never, MapTrigger.RightClick, MapTrigger.RightClickWith(KeyMods.Shift | KeyMods.Alt) })
        {
            var back = RoundTrip(new MapOffersWire(9, 1, 3, trigger, entries), static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r));
            Assert.Equal((9u, (ushort)1, (ushort)3), (back.Sync, back.Part, back.Parts));
            Assert.Equal(trigger?.ToString(), back.Trigger?.ToString());
            Assert.Equal(entries.Select(e => e.Scope.ToString()), back.Entries.Select(e => e.Scope.ToString()));
            Assert.Equal(entries.Select(e => (e.Id, e.Group, e.HasProvider)), back.Entries.Select(e => (e.Id, e.Group, e.HasProvider)));
            Assert.Equal(("Top", "ü-arg", -4, "Oben"), (back.Entries[0].Nodes[0].Label, back.Entries[0].Nodes[0].Argument, back.Entries[0].Nodes[0].Order, back.Entries[0].Nodes[0].Labels[0].Text));
            Assert.Equal((0, (string?)null, 7), (back.Entries[0].Nodes[1].Parent, back.Entries[0].Nodes[1].Argument, back.Entries[0].Nodes[1].Order));
        }
        // a language is a locale file's name: any length the mod gave it travels (no 64-byte read on the client)
        var tag = new string('l', 200);
        var lb = RoundTrip(new MapOffersWire(2, 0, 1, null, [E("lang", MapScope.Ground, nodes: N("Top", labels: [(tag, "text")]))]),
            static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r));
        Assert.Equal(tag, lb.Entries[0].Nodes[0].Labels[0].Language);
        var p = new MapProvideWire(3, 4592.7, 3153.4, null, 2, 2, Marker("a:1", "srv"), [("srv", "give")]);
        var pb = RoundTrip(p, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvideWire.Decode(ref r));
        Assert.Equal((p.Request, p.X, p.Z, p.Height, p.Marker), (pb.Request, pb.X, pb.Z, pb.Height, pb.Marker));
        Assert.Equal(p.Offers, pb.Offers);
        var a = new MapProvidedWire(3, [("srv", "give", new[] { N("Bo", arg: "bo"), N("Bo's base", 0) })]);
        var ab = RoundTrip(a, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvidedWire.Decode(ref r));
        Assert.Equal(new[] { -1, 0 }, ab.Results[0].Nodes.Select(n => n.Parent));
        // not well formed: a child before its parent, an offer without its entry, a count over the message, a NaN click
        Assert.Throws<NetFormatException>(() => RoundTrip(new MapOffersWire(1, 0, 1, null, [E("x", MapScope.Ground, nodes: [N("a"), N("b", 1)])]),
            static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r)));
        Assert.Throws<NetFormatException>(() => RoundTrip(new MapOffersWire(1, 0, 1, null, [E("x", MapScope.Ground, nodes: [N("a", 0)])]),
            static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r)));
        Assert.Throws<NetFormatException>(() => RoundTrip(new MapOffersWire(1, 0, 1, null, [E("x", MapScope.Ground, nodes: [])]),
            static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r)));
        Assert.Throws<NetFormatException>(() =>
        {
            var w = new NetWriter();
            w.UInt32(1).UInt16(0).UInt16(1).Byte(0).Byte(0).VarUInt(1_000_000);
            var r = new NetReader(w.ToArray());
            MapOffersWire.Decode(ref r);
        });
        Assert.Throws<NetFormatException>(() => RoundTrip(p with { X = double.NaN }, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvideWire.Decode(ref r)));
        // what a newer server may send and this Kiln does not know: a scope kind (the offer is left out), a trigger (none)
        var unknown = new NetWriter();
        unknown.UInt32(1).UInt16(0).UInt16(1).Byte(9).Byte(0).VarUInt(1);
        unknown.String("srv").String("K").String("x").Byte(77).String("").Bool(false).String("").UInt32(0).Bool(false).String("").Bool(false);
        MapOfferWire.EncodeNodes(unknown, [N("x")]);
        var ur = new NetReader(unknown.ToArray());
        var u = MapOffersWire.Decode(ref ur);
        Assert.Null(u.Trigger);
        Assert.Empty(u.Entries);
    }

    private delegate T Decoder<T>(ref NetReader r);

    private static T RoundTrip<T>(T m, Action<T, NetWriter> encode, Decoder<T> decode)
    {
        var w = new NetWriter();
        encode(m, w);
        var r = new NetReader(w.ToArray());
        return decode(ref r);
    }
}
