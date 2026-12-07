// SPDX-License-Identifier: MIT
// Map offers' runtime (MapActions.Offer, OfferProvider, SetMenuTrigger; 0.2.0-dev.32.17): the wire of kiln:map.offers v1,
// the server's registrations and its per-player send (MapOfferServer, on Kiln's service tick), and the client's offers in
// Kiln's map menu (MapOfferClient). The channel is its own, not a message of kiln:map v1, so a game with an older Kiln
// (kiln:map v1 only) never gets a message it does not know: the server sends offers only to games that opened
// kiln:map.offers. Choosing an offer sends kiln:map v1's request, unchanged.
//
// No caps on what a mod offers (owner 12-04): any number of offers, entries, depth and provider time. The limits here are
// wire limits only, each cited where it applies: a map action's id (48) and argument (512 bytes) are kiln:map v1's request
// fields; one message is at most the channel's size (network.json's maxMessageBytes), so a player's list goes in parts;
// a provider's request is a remote player's, so it counts against an anti-abuse rate like kiln:map's requests.
using System.Text;

namespace Kiln;

/// <summary>A server's offer as both sides name it: the offering mod and its action, and whether a provider adds to its
/// submenu.</summary>
internal sealed record MapOfferKey(string Mod, string Id, bool HasProvider);

/// <summary>One entry of an offer as kiln:map.offers carries it. An offer's entries travel as a flat list: the offer
/// first (<see cref="Parent"/> -1), then its submenu's, each after its parent, so no side recurses over a mod's depth.
/// <see cref="Labels"/>: the entry's text in the languages the mod's locale files have (language tag, text).</summary>
internal sealed record MapOfferNode(int Parent, string Label, IReadOnlyList<(string Language, string Text)> Labels, int Order,
    string? Argument);

/// <summary>One offer on the wire: the mod (id and name), the action, the scope, the heading, and its entries (node 0 is
/// the offer itself).</summary>
internal sealed record MapOfferEntry(string Mod, string ModName, string Id, MapScope Scope, string? Group, bool HasProvider,
    IReadOnlyList<MapOfferNode> Nodes)
{
    internal void Encode(NetWriter w)
    {
        w.String(Mod).String(ModName).String(Id).Byte(Scope.WireKind).String(Scope.WireMod ?? "").Bool(Scope.IdPrefix is not null)
            .String(Scope.IdPrefix ?? "").UInt32(Scope.Icon.Id).Bool(Group is not null).String(Group ?? "").Bool(HasProvider);
        MapOfferWire.EncodeNodes(w, Nodes);
    }

    /// <summary>Null for an offer this Kiln cannot show (a scope kind it does not know): it is left out.</summary>
    internal static MapOfferEntry? Decode(ref NetReader r)
    {
        var mod = r.String(64);       // kiln:map v1's request carries a mod id of at most 64 bytes
        var modName = r.String();
        var id = r.String(48);        // and an action id of at most 48
        var kind = r.Byte();
        var scopeMod = r.String(64);
        var hasPrefix = r.Bool();
        var prefix = r.String();
        var icon = r.UInt32();
        var hasGroup = r.Bool();
        var group = r.String();
        var provider = r.Bool();
        var nodes = MapOfferWire.DecodeNodes(ref r, root: true);
        var scope = MapScope.FromWire(kind, scopeMod, hasPrefix ? prefix : null, icon);
        return scope is null ? null : new MapOfferEntry(mod, modName, id, scope, hasGroup ? group : null, provider, nodes);
    }
}

/// <summary>kiln:map.offers v1, message 1 (server to client): one part of a player's offers. A player's list is one sync,
/// in <see cref="Parts"/> parts when it does not fit one message; the client shows it once every part came. Each part
/// carries the server's trigger for Kiln's menu.</summary>
internal sealed record MapOffersWire(uint Sync, ushort Part, ushort Parts, MapTrigger? Trigger, IReadOnlyList<MapOfferEntry> Entries)
{
    public const ushort Id = 1;

    public void Encode(NetWriter w)
    {
        w.UInt32(Sync).UInt16(Part).UInt16(Parts);
        MapOfferWire.EncodeTrigger(w, Trigger);
        w.VarUInt((ulong)Entries.Count);
        foreach (var e in Entries) e.Encode(w);
    }

    public static MapOffersWire Decode(ref NetReader r)
    {
        var sync = r.UInt32();
        var part = r.UInt16();
        var parts = r.UInt16();
        var trigger = MapOfferWire.DecodeTrigger(ref r);
        var n = MapOfferWire.Count(ref r);
        var list = new List<MapOfferEntry>(n);
        for (var i = 0; i < n; i++)
            if (MapOfferEntry.Decode(ref r) is { } e) list.Add(e);
        return new MapOffersWire(sync, part, parts, trigger, list);
    }
}

/// <summary>kiln:map.offers v1, message 2 (client to server): a menu opened where offers with a provider apply; the
/// click's context and those offers.</summary>
internal sealed record MapProvideWire(uint Request, double X, double Z, double? Height, byte Button, byte Mods, MapMarkerRef? Marker,
    IReadOnlyList<(string Mod, string Id)> Offers)
{
    public const ushort Id = 2;

    public void Encode(NetWriter w)
    {
        w.UInt32(Request).Double(X).Double(Z).Bool(Height.HasValue).Double(Height ?? 0).Byte(Button).Byte(Mods);
        MapActionWire.EncodeMarker(w, Marker);
        w.VarUInt((ulong)Offers.Count);
        foreach (var (mod, id) in Offers) w.String(mod).String(id);
    }

    public static MapProvideWire Decode(ref NetReader r)
    {
        var req = r.UInt32();
        var x = r.Double();
        var z = r.Double();
        var hasH = r.Bool();
        var h = r.Double();
        var button = r.Byte();
        var mods = r.Byte();
        var marker = MapActionWire.DecodeMarker(ref r);
        var n = MapOfferWire.Count(ref r);
        var offers = new List<(string, string)>(n);
        for (var i = 0; i < n; i++) offers.Add((r.String(64), r.String(48)));  // kiln:map v1's mod and action id fields
        if (!MapActionWire.Finite(x) || !MapActionWire.Finite(z) || (hasH && !MapActionWire.Finite(h)))
            throw new NetFormatException("kiln:map.offers: a position is not finite");
        return new MapProvideWire(req, x, z, hasH ? h : null, button, mods, marker, offers);
    }
}

/// <summary>kiln:map.offers v1, message 3 (server to client): the providers' submenus for one request (nodes with parent
/// -1 are the offer's own children).</summary>
internal sealed record MapProvidedWire(uint Request, IReadOnlyList<(string Mod, string Id, IReadOnlyList<MapOfferNode> Nodes)> Results)
{
    public const ushort Id = 3;

    public void Encode(NetWriter w)
    {
        w.UInt32(Request).VarUInt((ulong)Results.Count);
        foreach (var (mod, id, nodes) in Results)
        {
            w.String(mod).String(id);
            MapOfferWire.EncodeNodes(w, nodes);
        }
    }

    public static MapProvidedWire Decode(ref NetReader r)
    {
        var req = r.UInt32();
        var n = MapOfferWire.Count(ref r);
        var list = new List<(string, string, IReadOnlyList<MapOfferNode>)>(n);
        for (var i = 0; i < n; i++)
        {
            var mod = r.String(64);
            var id = r.String(48);
            list.Add((mod, id, MapOfferWire.DecodeNodes(ref r, root: false)));
        }
        return new MapProvidedWire(req, list);
    }
}

internal static class MapOfferWire
{
    /// <summary>A count read from the wire: each item takes at least a byte, so a count over what is left is a bad message
    /// (not an allocation of what it claims).</summary>
    internal static int Count(ref NetReader r)
    {
        var n = r.VarUInt();
        if (n > (ulong)r.Remaining) throw new NetFormatException("kiln:map.offers: a count is larger than the message");
        return (int)n;
    }

    internal static void EncodeNodes(NetWriter w, IReadOnlyList<MapOfferNode> nodes)
    {
        w.VarUInt((ulong)nodes.Count);
        foreach (var n in nodes)
        {
            w.VarInt(n.Parent).String(n.Label).VarUInt((ulong)n.Labels.Count);
            foreach (var (language, text) in n.Labels) w.String(language).String(text);
            w.VarInt(n.Order).Bool(n.Argument is not null).String(n.Argument ?? "");
        }
    }

    /// <summary>The nodes; each parent comes before its children (an offer's: node 0 is the offer, -1; a provider's: -1 is
    /// the offer). A node out of that order is a bad message.</summary>
    internal static IReadOnlyList<MapOfferNode> DecodeNodes(ref NetReader r, bool root)
    {
        var n = Count(ref r);
        if (root && n == 0) throw new NetFormatException("kiln:map.offers: an offer without its entry");
        var nodes = new MapOfferNode[n];
        for (var i = 0; i < n; i++)
        {
            var parent = r.VarInt();
            var label = r.String();
            var k = Count(ref r);
            var labels = new (string, string)[k];
            for (var j = 0; j < k; j++) labels[j] = (r.String(), r.String());  // a language is a locale file's name: as long as the mod made it
            var order = r.VarInt();
            var hasArg = r.Bool();
            var arg = r.String(MapActions.MaxArgumentBytes);  // kiln:map v1's request carries at most this much
            var ok = root && i == 0 ? parent == -1 : parent >= (root ? 0 : -1) && parent < i;
            if (!ok || order is < int.MinValue or > int.MaxValue)
                throw new NetFormatException("kiln:map.offers: an entry's parent or order is out of range");
            nodes[i] = new MapOfferNode((int)parent, label, labels, (int)order, hasArg ? arg : null);
        }
        return nodes;
    }

    // a trigger: 0 none, 1 never, 2 the right button with the modifiers in the next byte (Ctrl 1, Shift 2, Alt 4)
    internal static void EncodeTrigger(NetWriter w, MapTrigger? t)
    {
        if (t is null) w.Byte(0).Byte(0);
        else if (t.IsNever) w.Byte(1).Byte(0);
        else w.Byte(2).Byte((byte)t.Mods!.Value);
    }

    /// <summary>A kind or modifier this Kiln does not know reads as no trigger (Kiln's menu then opens where a mod here
    /// opened it).</summary>
    internal static MapTrigger? DecodeTrigger(ref NetReader r)
    {
        var kind = r.Byte();
        var mods = r.Byte();
        if (kind == 1) return MapTrigger.Never;
        if (kind != 2 || (mods & ~0x07) != 0) return null;
        return MapTrigger.RightClickWith((KeyMods)mods);
    }
}

/// <summary>kiln:map.offers' transport: Kiln.Network in the game, a fake in tests. The clock, the threads and whether this
/// game hosts are kiln:map's (<see cref="MapRuntime.Transport"/>).</summary>
internal interface IMapOfferTransport
{
    /// <summary>A server world runs in this process (a dedicated server, or a game that hosts).</summary>
    bool IsServer { get; }

    /// <summary>Client: the server this game is in opened kiln:map.offers.</summary>
    bool ServerHasOffers { get; }

    /// <summary>The most bytes of one message (the channel's; 0 while it is not open).</summary>
    int MaxMessageBytes { get; }

    /// <summary>Opens the channel. Offers and answers reach the client's main thread; requests the server's tick thread;
    /// <paramref name="onServerLost"/>: the client's link to its server went.</summary>
    void Open(Action<MapOffersWire> onOffers, Action<MapProvideWire, MapSender> onProvide, Action<MapProvidedWire> onProvided,
        Action onServerLost);

    /// <summary>Server: the joined games that opened kiln:map.offers and have a player, each with its connection.</summary>
    IReadOnlyList<MapSender> Peers();

    bool SendOffers(MapSender to, MapOffersWire part);
    bool SendProvide(MapProvideWire request);
    bool AnswerProvide(MapSender to, MapProvidedWire answer);
}

/// <summary>kiln:map.offers over Kiln.Network (the game).</summary>
internal sealed class NetworkMapOfferTransport : IMapOfferTransport
{
    internal const string ChannelName = "kiln:map.offers";
    private NetChannel? _channel;

    public bool IsServer
    {
        get
        {
            try { return Lifecycle.IsServerRunning; }
            catch (Exception e) when (e is InvalidOperationException or KilnUnavailableException) { return false; }
        }
    }

    public bool ServerHasOffers => Network.ServerHasKiln && Network.Server is { } s && s.HasChannel(ChannelName);

    public int MaxMessageBytes => _channel?.MaxMessageBytes ?? 0;

    public void Open(Action<MapOffersWire> onOffers, Action<MapProvideWire, MapSender> onProvide, Action<MapProvidedWire> onProvided,
        Action onServerLost)
    {
        if (_channel is not null || !Network.Available) return;
        _channel = Network.Channel(ChannelName, "1", required: false);
        _channel.Register<MapOffersWire>(MapOffersWire.Id, static (m, w) => m.Encode(w), static (ref NetReader r) => MapOffersWire.Decode(ref r),
            (m, _) => onOffers(m), NetDirection.ToClient);
        _channel.Register<MapProvideWire>(MapProvideWire.Id, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvideWire.Decode(ref r),
            (m, ctx) => onProvide(m, new MapSender(ctx.Player, ctx.Sender.Name, ctx.Sender.AccountId, ctx.Sender, false)), NetDirection.ToServer);
        _channel.Register<MapProvidedWire>(MapProvidedWire.Id, static (m, w) => m.Encode(w), static (ref NetReader r) => MapProvidedWire.Decode(ref r),
            (m, _) => onProvided(m), NetDirection.ToClient);
        Network.Disconnected += _ => onServerLost();
    }

    public IReadOnlyList<MapSender> Peers()
    {
        if (_channel is null) return [];
        var hosting = Client.Available && Client.IsHosting;
        var local = hosting ? Client.LocalPlayer : EntityId.None;
        var list = new List<MapSender>();
        foreach (var p in Network.Peers)
            if (p.State == NetPeerState.Ready && p.HasChannel(ChannelName) && !p.Player.IsNone)
                list.Add(new MapSender(p.Player, p.Name, p.AccountId, p, hosting && p.Player == local));
        return list;
    }

    public bool SendOffers(MapSender to, MapOffersWire part) => to.Peer is NetPeer p && _channel is { } c && c.SendTo(p, part);

    public bool SendProvide(MapProvideWire request) => _channel?.SendToServer(request) ?? false;

    public bool AnswerProvide(MapSender to, MapProvidedWire answer) => to.Peer is NetPeer p && _channel is { } c && c.SendTo(p, answer);
}

/// <summary>Started with kiln:map (MapRuntime.EnsureStarted, as Kiln): the channel, the server's send on Kiln's service
/// tick, and the changes that make the server check its offers again.</summary>
internal static class MapOfferRuntime
{
    internal static IMapOfferTransport Transport = new NetworkMapOfferTransport();
    private static bool _hooked;

    /// <summary>Called inside kiln:map's start (as Kiln, once per start).</summary>
    internal static void Start()
    {
        try
        {
            Transport.Open(MapOfferClient.OnOffers, MapOfferServer.OnProvide, MapOfferClient.OnProvided,
                () => MapOfferClient.Clear("the connection to the server is gone"));
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or KilnUnavailableException)
        {
            MapCalls.Log(LogLevel.Warn, $"{NetworkMapOfferTransport.ChannelName} could not be opened: {e.Message}");
        }
        if (_hooked) return;  // the tick and the events outlive a test's reset: they read the current state
        _hooked = true;
        try
        {
            ServiceTick.Add("kiln.map offers", static (in TickInfo _) => MapOfferServer.Tick());
            Events.On<PermissionsChangedEvent>(_ => MapOfferServer.Changed(), EventPriority.Monitor);
            Events.On<ServerStoppingEvent>(_ =>
            {
                MapOfferServer.WorldStopped();
                MapOfferClient.Clear("the world stopped");
            }, EventPriority.Lowest);
        }
        catch (Exception e) when (e is InvalidOperationException or KilnUnavailableException)
        {
            MapCalls.Log(LogLevel.Warn, $"map offers' server step could not start: {e.Message}");
        }
    }
}

/// <summary>The server's offers, providers and triggers, and what each player was sent (MapActions.Offer's internals).</summary>
internal static class MapOfferServer
{
    /// <summary>One entry of an offer as the mod gave it (flattened when offered; its label's key read at each send).</summary>
    internal sealed record Flat(int Parent, string Label, string? LabelKey, int Order, string? Argument);

    internal sealed class Offer_
    {
        public required string Mod, ModName, Id;
        public required MapScope Scope;
        public string? Group;
        public required IReadOnlyList<Flat> Nodes;
        public ModContext? Owner;
        public long Seq;
        public volatile bool Live = true;
        public bool ToldNoAction;
    }

    internal sealed class Provider_
    {
        public required string Mod, Id;
        public required Func<MapActionRequest, IReadOnlyList<MapOffer>?> Fn;
        public ModContext? Owner;
        public volatile bool Live = true;
    }

    internal sealed class Trigger_
    {
        public required MapTrigger Trigger;
        public required string Mod;
        public ModContext? Owner;
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<(string, string), Offer_> Offers = new();
    private static readonly Dictionary<(string, string), Provider_> Providers = new();
    private static Trigger_[] _triggers = [];
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);
    private static readonly HashSet<EntityId> Dirty = new();
    private static readonly Dictionary<EntityId, Queue<long>> Recent = new();
    private static int _gen;
    private static bool _ever;   // something was offered or a trigger set: from then on every player gets a list (maybe empty)
    private static long _seq;

    // the tick thread's own: what each connection was sent (the generation and its player), and the last sync's number
    private static readonly Dictionary<object, (int Gen, EntityId Player)> Sent = new(ReferenceEqualityComparer.Instance);
    private static uint _sync;

    internal static MapTrigger? Trigger
    {
        get
        {
            lock (Lock) return _triggers.Length > 0 ? _triggers[^1].Trigger : null;
        }
    }

    /// <summary>Something a player is offered may have changed: every player is checked again at the next step.</summary>
    internal static void Changed()
    {
        lock (Lock) _gen++;
    }

    internal static void Refresh(EntityId? player)
    {
        lock (Lock)
        {
            if (player is { } p) Dirty.Add(p);
            else _gen++;
        }
    }

    // ---- registration (any thread) ----

    internal static IDisposable AddOffer(string id, MapOffer offer)
    {
        var who = MapMenuModel.Caller("Offer", "MapActions");
        var nodes = Flatten(offer, null);
        var o = new Offer_
        {
            Mod = who.Id, ModName = who.Name, Id = id, Scope = offer.Scope, Group = offer.Group, Nodes = nodes, Owner = who.Mod,
        };
        lock (Lock)
        {
            if (Offers.ContainsKey((who.Id, id))) throw new ArgumentException($"{who.Id} already offers the map action {id}", nameof(id));
            o.Seq = ++_seq;
            Offers[(who.Id, id)] = o;
            _ever = true;
            _gen++;
        }
        Watch(who.Mod);
        MapRuntime.EnsureStarted();
        return new Handle(() =>
        {
            o.Live = false;
            lock (Lock)
            {
                if (Offers.TryGetValue((o.Mod, o.Id), out var cur) && ReferenceEquals(cur, o)) Offers.Remove((o.Mod, o.Id));
                _gen++;
            }
        });
    }

    internal static IDisposable AddProvider(string id, Func<MapActionRequest, IReadOnlyList<MapOffer>?> fn)
    {
        var who = MapMenuModel.Caller("OfferProvider", "MapActions");
        var p = new Provider_ { Mod = who.Id, Id = id, Fn = fn, Owner = who.Mod };
        lock (Lock)
        {
            if (Providers.ContainsKey((who.Id, id))) throw new ArgumentException($"{who.Id} already has a provider for its offer {id}", nameof(id));
            Providers[(who.Id, id)] = p;
            _gen++;  // the offer's entry says it has a provider
        }
        Watch(who.Mod);
        MapRuntime.EnsureStarted();
        return new Handle(() =>
        {
            p.Live = false;
            lock (Lock)
            {
                if (Providers.TryGetValue((p.Mod, p.Id), out var cur) && ReferenceEquals(cur, p)) Providers.Remove((p.Mod, p.Id));
                _gen++;
            }
        });
    }

    internal static IDisposable AddTrigger(MapTrigger trigger)
    {
        var who = MapMenuModel.Caller("SetMenuTrigger", "MapActions");
        var t = new Trigger_ { Trigger = trigger, Mod = who.Id, Owner = who.Mod };
        MapTrigger? before;
        lock (Lock)
        {
            before = _triggers.Length > 0 ? _triggers[^1].Trigger : null;
            _triggers = [.. _triggers, t];
            _ever = true;
            _gen++;
        }
        TriggerChanged(before, who.Id);
        Watch(who.Mod);
        MapRuntime.EnsureStarted();
        return new Handle(() =>
        {
            MapTrigger? was;
            string? by;
            lock (Lock)
            {
                was = _triggers.Length > 0 ? _triggers[^1].Trigger : null;
                _triggers = _triggers.Where(x => !ReferenceEquals(x, t)).ToArray();
                by = _triggers.Length > 0 ? _triggers[^1].Mod : null;
                _gen++;
            }
            TriggerChanged(was, by);
        });
    }

    private static void TriggerChanged(MapTrigger? before, string? by)
    {
        var now = Trigger;
        if (Equals(before, now)) return;
        MapCalls.Log(LogLevel.Info, now is null
            ? "players' games open Kiln's map menu only where a mod of theirs opens it (no server trigger now)"
            : $"players' games open Kiln's map menu on {now} where an entry applies, while no mod of theirs moved the game's own menu ({by}; later wins)");
    }

    private sealed class Handle(Action dispose) : IDisposable
    {
        private int _done;

        public void Dispose()
        {
            if (Interlocked.Exchange(ref _done, 1) == 0) dispose();
        }
    }

    private static void Watch(ModContext? mod)
    {
        if (mod is null) return;
        bool watch;
        lock (Lock) watch = Watched.Add(mod);
        if (watch) mod.Retiring += () => RemoveOwnedBy(mod);
        if (!mod.Alive) RemoveOwnedBy(mod);
    }

    private static void RemoveOwnedBy(ModContext mod)
    {
        lock (Lock)
        {
            foreach (var k in Offers.Where(kv => ReferenceEquals(kv.Value.Owner, mod)).Select(kv => kv.Key).ToList())
            {
                Offers[k].Live = false;
                Offers.Remove(k);
            }
            foreach (var k in Providers.Where(kv => ReferenceEquals(kv.Value.Owner, mod)).Select(kv => kv.Key).ToList())
            {
                Providers[k].Live = false;
                Providers.Remove(k);
            }
            _triggers = _triggers.Where(t => !ReferenceEquals(t.Owner, mod)).ToArray();
            Watched.Remove(mod);
            _gen++;
        }
    }

    /// <summary>An offer's entries in a flat list, each after its parent (no recursion over the mod's depth). The mod's own
    /// offer (<paramref name="bad"/> null) throws on a bad entry; a provider's entries (a <paramref name="bad"/> to tell)
    /// leave a bad entry and its submenu out. An entry inside its own submenu (the mod's lists form a loop) is a bad entry:
    /// that menu has no end. One entry in several places is fine.</summary>
    internal static List<Flat> Flatten(MapOffer root, Action<string>? bad, int rootParent = -1, List<Flat>? into = null)
    {
        var nodes = into ?? new List<Flat>();
        var stack = new Stack<(MapOffer? Offer, int Parent, bool Leave)>();
        var path = new HashSet<MapOffer>(ReferenceEqualityComparer.Instance);  // the entries above the one at hand
        stack.Push((root, rootParent, false));
        var first = true;
        while (stack.Count > 0)
        {
            var (o, parent, leave) = stack.Pop();
            if (leave)
            {
                path.Remove(o!);
                continue;
            }
            var missing = o is null ? "an entry is null"
                : o.Label is null ? "an entry's label is null"
                : first && o.Scope is null ? "the offer's scope is null"
                : null;
            var why = missing
                ?? (o!.Label!.Length == 0 && string.IsNullOrEmpty(o.LabelKey) ? "an entry has neither a label nor a label key"
                // kiln:map v1's request carries at most this many bytes of an argument (MapActionWire.Decode)
                : o.Argument is { } a && Encoding.UTF8.GetByteCount(a) > MapActions.MaxArgumentBytes
                    ? $"an entry's argument is longer than {MapActions.MaxArgumentBytes} UTF-8 bytes (kiln:map's request field)"
                : path.Contains(o) ? $"the entry '{MapMenuModel.Quote(o.Label)}' is inside its own submenu: a menu with no end"
                : null);
            first = false;
            if (why is not null)
            {
                if (bad is null)
                {
                    if (missing is not null) throw new ArgumentNullException(nameof(root), $"a map offer: {why}");
                    throw new ArgumentException($"a map offer: {why}", nameof(root));
                }
                bad(why);
                continue;
            }
            var i = nodes.Count;
            nodes.Add(new Flat(parent, o!.Label!.Length > 0 ? o.Label : o.LabelKey!, o.LabelKey, o.Order, o.Argument));
            if (o.Children is { Count: > 0 } kids)
            {
                path.Add(o);
                stack.Push((o, i, true));
                for (var k = kids.Count - 1; k >= 0; k--) stack.Push((kids[k], i, false));
            }
        }
        return nodes;
    }

    // ---- the send (tick thread) ----

    /// <summary>Kiln's service tick: every joined game with kiln:map.offers that was not sent the current list (a new
    /// player, a change, a refresh) gets its offers. Nothing happens on a server where nothing was ever offered.</summary>
    internal static void Tick()
    {
        int gen;
        MapTrigger? trigger;
        EntityId[] dirty;
        lock (Lock)
        {
            if (!_ever) return;
            gen = _gen;
            trigger = _triggers.Length > 0 ? _triggers[^1].Trigger : null;
            dirty = Dirty.Count == 0 ? [] : Dirty.ToArray();
            Dirty.Clear();
        }
        var t = MapOfferRuntime.Transport;
        if (!t.IsServer || t.MaxMessageBytes <= 0)
        {
            Sent.Clear();
            return;
        }
        var peers = t.Peers();
        List<(Offer_ Offer, MapOfferEntry Entry)>? offers = null;
        foreach (var p in peers)
        {
            if (p.Peer is null || p.Player.IsNone) continue;
            if (Sent.TryGetValue(p.Peer, out var s) && s.Gen == gen && s.Player == p.Player && Array.IndexOf(dirty, p.Player) < 0) continue;
            offers ??= Snapshot();
            SendTo(t, p, offers, trigger);
            Sent[p.Peer] = (gen, p.Player);
        }
        if (Sent.Count > peers.Count)
        {
            var here = new HashSet<object>(peers.Where(p => p.Peer is not null).Select(p => p.Peer!), ReferenceEqualityComparer.Instance);
            foreach (var k in Sent.Keys.Where(k => !here.Contains(k)).ToList()) Sent.Remove(k);
        }
    }

    internal static void WorldStopped() => Sent.Clear();

    /// <summary>The live offers in the order they were made, each as the wire carries it (its labels' languages read now).</summary>
    private static List<(Offer_, MapOfferEntry)> Snapshot()
    {
        List<Offer_> live;
        HashSet<(string, string)> providers;
        lock (Lock)
        {
            live = Offers.Values.Where(o => o.Live).OrderBy(o => o.Seq).ToList();
            providers = Providers.Where(kv => kv.Value.Live).Select(kv => kv.Key).ToHashSet();
        }
        return live.Select(o => (o, new MapOfferEntry(o.Mod, o.ModName, o.Id, o.Scope, o.Group, providers.Contains((o.Mod, o.Id)),
            Nodes(o.Owner, o.Mod, o.Nodes)))).ToList();
    }

    /// <summary>Entries with their labels' texts: for an entry with a label key, the text in each language the mod's locale
    /// files have it in.</summary>
    internal static List<MapOfferNode> Nodes(ModContext? owner, string mod, IReadOnlyList<Flat> flat)
    {
        var languages = owner is not null && flat.Any(f => f.LabelKey is not null) ? Languages(owner, mod) : null;
        var list = new List<MapOfferNode>(flat.Count);
        foreach (var f in flat)
        {
            var labels = new List<(string, string)>();
            if (f.LabelKey is { } key && languages is not null)
                foreach (var (language, table) in languages)
                    if (table.TryGetValue(key, out var text)) labels.Add((language, text));
            list.Add(new MapOfferNode(f.Parent, f.Label, labels, f.Order, f.Argument));
        }
        return list;
    }

    private static List<(string, IReadOnlyDictionary<string, string>)> Languages(ModContext owner, string mod)
    {
        var list = new List<(string, IReadOnlyDictionary<string, string>)>();
        try
        {
            foreach (var language in owner.Locale.Languages)
                if (owner.Locale.TableOf(language) is { } table) list.Add((language, table));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidOperationException or ArgumentException)
        {
            MapCalls.Log(LogLevel.Warn, $"{mod}: its locale files could not be read for its map offers' labels: {e.Message}");
        }
        return list;
    }

    private static void SendTo(IMapOfferTransport t, MapSender p, List<(Offer_ Offer, MapOfferEntry Entry)> offers, MapTrigger? trigger)
    {
        var mine = new List<MapOfferEntry>();
        foreach (var (o, e) in offers)
            if (Allowed(o, p)) mine.Add(e);
        var parts = Pack(mine, t.MaxMessageBytes);
        var sync = ++_sync;
        for (var i = 0; i < parts.Count; i++)
            if (!t.SendOffers(p, new MapOffersWire(sync, (ushort)i, (ushort)parts.Count, trigger, parts[i]))) return;
    }

    /// <summary>The player may run the offer's action (its permission, as at a run, with no click: OfferCheck). An offer
    /// whose action is not declared goes to nobody.</summary>
    internal static bool Allowed(Offer_ o, MapSender p)
    {
        var a = MapActionServer.Find(o.Mod, o.Id);
        if (a is null)
        {
            if (!o.ToldNoAction)
            {
                o.ToldNoAction = true;
                MapCalls.Log(LogLevel.Warn, $"{o.Mod}: its map offer {o.Id} has no map action of that id (MapActions.Handle): nobody is offered it until there is one");
            }
            return false;
        }
        o.ToldNoAction = false;
        var req = new MapActionRequest(o.Id, o.Mod, p.Player, p.Name, p.AccountId, default, null, o.Nodes[0].Argument)
        {
            SteamId = MapIdentity.Steam(p.Player), Hosted = p.Hosted, OfferCheck = true,
        };
        string? why = "not checked";
        var ok = MapCalls.Invoke(a.Owner, () => why = a.Permission.Check(req), $"the map action {o.Id}'s permission (offer check)", o.Mod);
        return ok && why is null;
    }

    /// <summary>A player's offers in parts that each fit one message (the channel's size, network.json's
    /// maxMessageBytes: a wire limit). An offer larger than one message alone cannot travel: it is left out, with a line
    /// in kiln.log. At least one part (an empty list clears the player's offers).</summary>
    internal static List<List<MapOfferEntry>> Pack(IReadOnlyList<MapOfferEntry> entries, int maxBytes)
    {
        const int Header = 32;  // the part's own fields (sync, part, parts, trigger, count), with room to spare
        var parts = new List<List<MapOfferEntry>> { new() };
        var used = Header;
        var w = new NetWriter();
        foreach (var e in entries)
        {
            w.Clear();
            e.Encode(w);
            if (w.Length + Header > maxBytes)
            {
                MapCalls.Log(LogLevel.Warn, $"{e.Mod}: its map offer {e.Id} is {w.Length} bytes, more than one message of {NetworkMapOfferTransport.ChannelName} carries ({maxBytes}, network.json's maxMessageBytes): it is not sent");
                continue;
            }
            if (used + w.Length > maxBytes && parts[^1].Count > 0)
            {
                if (parts.Count == ushort.MaxValue) break;  // the part number is a 16-bit wire field
                parts.Add(new List<MapOfferEntry>());
                used = Header;
            }
            parts[^1].Add(e);
            used += w.Length;
        }
        return parts;
    }

    // ---- a provider's submenu (tick thread) ----

    /// <summary>A request from a joined game (kiln:map.offers): served now, answered to its sender in what one message
    /// carries.</summary>
    internal static void OnProvide(MapProvideWire w, MapSender from)
    {
        var t = MapOfferRuntime.Transport;
        MapProvidedWire answer;
        try { answer = ServeProvide(w, from, MapRuntime.Transport.NowMs); }
        catch (Exception e)
        {
            MapCalls.Log(LogLevel.Error, $"serving a map menu's offers failed: {e}");
            answer = new MapProvidedWire(w.Request, []);
        }
        t.AnswerProvide(from, Fit(answer, t.MaxMessageBytes));
    }

    /// <summary>Each offer of the request that has a provider and that the player may run (the action's permission with the
    /// click): its provider's entries. Nothing throws; what fails adds nothing.</summary>
    internal static MapProvidedWire ServeProvide(MapProvideWire w, MapSender from, long nowMs)
    {
        // anti-abuse (a remote player's requests), as kiln:map's: not a limit on the mod's provider
        if (from.Player.IsNone || !MapActionServer.Admit(Recent, from.Player, nowMs)) return new MapProvidedWire(w.Request, []);
        var results = new List<(string, string, IReadOnlyList<MapOfferNode>)>();
        foreach (var (mod, id) in w.Offers.Distinct())
        {
            Offer_? o;
            Provider_? pr;
            lock (Lock)
            {
                Offers.TryGetValue((mod, id), out o);
                Providers.TryGetValue((mod, id), out pr);
            }
            if (o is not { Live: true } || pr is not { Live: true } || MapActionServer.Find(mod, id) is not { } a) continue;
            var req = new MapActionRequest(id, mod, from.Player, from.Name, from.AccountId, new WorldPosition(w.X, w.Height ?? 0, w.Z),
                w.Marker, o.Nodes[0].Argument)
            {
                SteamId = MapIdentity.Steam(from.Player), Height = w.Height, Hosted = from.Hosted,
                DeadlineMs = nowMs + MapActionClient.TimeoutMs - MapActionServer.DeadlineMarginMs,
            };
            string? why = "not checked";
            IReadOnlyList<MapOffer>? kids = null;
            var ok = MapCalls.Invoke(pr.Owner, () =>
            {
                why = a.Permission.Check(req);
                if (why is null) kids = pr.Fn(req);
            }, $"the map offer {id}'s provider", mod);
            if (!ok || why is not null || kids is null) continue;
            var flat = new List<Flat>();
            foreach (var k in kids)
                Flatten(k, why => MapCalls.Log(LogLevel.Warn, $"{mod}: its map offer {id}'s provider gave a bad entry ({why}): it is left out"), -1, flat);
            results.Add((mod, id, Nodes(pr.Owner, mod, flat)));
        }
        return new MapProvidedWire(w.Request, results);
    }

    /// <summary>An answer cut to what one message carries (a wire limit): the results that fit, in order; the others are
    /// left out with a line in kiln.log (the player's menu keeps those offers' static entries).</summary>
    internal static MapProvidedWire Fit(MapProvidedWire a, int maxBytes)
    {
        var w = new NetWriter();
        a.Encode(w);
        if (maxBytes <= 0 || w.Length <= maxBytes) return a;
        var kept = new List<(string, string, IReadOnlyList<MapOfferNode>)>();
        var used = 16;
        foreach (var r in a.Results)
        {
            w.Clear();
            new MapProvidedWire(0, [r]).Encode(w);
            if (used + w.Length > maxBytes)
            {
                MapCalls.Log(LogLevel.Warn, $"{r.Mod}: its map offer {r.Id}'s provider answer does not fit one message of {NetworkMapOfferTransport.ChannelName} ({maxBytes} bytes, network.json's maxMessageBytes): it is not sent");
                continue;
            }
            kept.Add(r);
            used += w.Length;
        }
        return new MapProvidedWire(a.Request, kept);
    }

    /// <summary>The mod whose scheduler runs a hosted game's request for <paramref name="key"/> (its provider's).</summary>
    internal static ModContext? OwnerOf(MapOfferKey key)
    {
        lock (Lock) return Providers.TryGetValue((key.Mod, key.Id), out var p) ? p.Owner : null;
    }

    internal static int SentCount => Sent.Count;

    internal static void ResetForTests()
    {
        lock (Lock)
        {
            Offers.Clear();
            Providers.Clear();
            _triggers = [];
            Watched.Clear();
            Dirty.Clear();
            Recent.Clear();
            _gen = 0;
            _ever = false;
            _seq = 0;
        }
        Sent.Clear();
        _sync = 0;
    }
}

/// <summary>The server's offers in this game's map menu (MapActions.Offer's client half): built when they come, shown by
/// MapMenuModel and MapPopup with the mods' own entries, a provider's submenu asked for when a menu opens.</summary>
internal static class MapOfferClient
{
    /// <summary>The row in an offer's submenu while its provider's answer has not come.</summary>
    internal const string WaitingLabel = "…", WaitingReason = "waiting for the server";

    private static readonly object Lock = new();
    private static volatile MapTrigger? _trigger;
    private static MapMenuModel.Registration[] _regs = [];
    private static readonly List<MapOffersWire> Parts = new();
    private static uint? _applied;   // the last sync shown (an older one that comes late is not shown)
    private static (uint Request, MapClick Click, IReadOnlyList<MapMenuItem> Items, long At)? _pending;
    private static uint _next;
    private static string? _said;

    /// <summary>The server's trigger for Kiln's menu (MapMenu.ServerTrigger); read at each press on the window thread.</summary>
    internal static MapTrigger? Trigger => _trigger;

    internal static int Count
    {
        get
        {
            lock (Lock) return _regs.Length;
        }
    }

    /// <summary>A part of the server's list (main thread): shown once every part of its sync came.</summary>
    internal static void OnOffers(MapOffersWire w)
    {
        List<MapOffersWire> all;
        lock (Lock)
        {
            if (w.Parts == 0 || w.Part >= w.Parts) return;
            if (_applied is { } done && (int)(w.Sync - done) <= 0) return;  // older than what is shown (the sync numbers only grow)
            if (Parts.Count > 0 && Parts[0].Sync != w.Sync)
            {
                if ((int)(w.Sync - Parts[0].Sync) < 0) return;  // a part of an older sync
                Parts.Clear();                                   // a newer sync replaces the one coming in
            }
            if (Parts.Any(p => p.Part == w.Part) || (Parts.Count > 0 && Parts[0].Parts != w.Parts)) return;
            Parts.Add(w);
            if (Parts.Count < w.Parts) return;
            all = Parts.OrderBy(p => p.Part).ToList();
            Parts.Clear();
            _applied = w.Sync;
        }
        Apply(all.SelectMany(p => p.Entries).ToList(), all[0].Trigger);
    }

    /// <summary>The server's offers replace the ones shown before, in one swap.</summary>
    internal static void Apply(IReadOnlyList<MapOfferEntry> entries, MapTrigger? trigger)
    {
        var languages = ModLocale.LookupOrder(Language());
        var regs = new List<MapMenuModel.Registration>();
        foreach (var e in entries)
        {
            var key = new MapOfferKey(e.Mod, e.Id, e.HasProvider);
            var items = Build(e.Nodes, key, languages);
            var root = items[0];
            if (e.HasProvider) root = root with { Children = [.. root.Children, Waiting(key)] };
            regs.Add(new MapMenuModel.Registration
            {
                Owner = null, ModId = e.Mod, ModName = e.ModName.Length > 0 ? e.ModName : e.Mod, Scope = e.Scope,
                Offered = root, OfferGroup = e.Group, OfferOrder = e.Nodes[0].Order,
            });
        }
        MapMenuModel.Registration[] old;
        lock (Lock)
        {
            old = _regs;
            _regs = regs.ToArray();
            _trigger = trigger;
        }
        MapMenuModel.SwapOffered(old, regs);
        if (regs.Count > 0 || trigger is not null) MapRuntime.EnsureClient();  // the presses, as a mod's first use of the map
        var said = $"the server offers {regs.Count} map menu entr{(regs.Count == 1 ? "y" : "ies")}; " + (trigger is null
            ? "Kiln's map menu opens where a mod of this game opens it"
            : $"Kiln's map menu opens on {trigger} where an entry applies, while no mod of this game moved the game's own menu");
        if (said != _said && (regs.Count > 0 || old.Length > 0 || trigger is not null)) MapCalls.Log(LogLevel.Info, said);
        _said = said;
    }

    /// <summary>The offers go (the connection or the world went).</summary>
    internal static void Clear(string why)
    {
        MapMenuModel.Registration[] old;
        lock (Lock)
        {
            old = _regs;
            _regs = [];
            _trigger = null;
            Parts.Clear();
            _applied = null;
            _pending = null;
        }
        if (old.Length > 0) MapMenuModel.SwapOffered(old, []);
        if (old.Length > 0 || _said is not null) MapCalls.Log(LogLevel.Info, $"the server's map menu entries are gone: {why}");
        _said = null;
    }

    private static string Language()
    {
        try { return Game.Language; }
        catch (Exception e) when (e is InvalidOperationException or KilnUnavailableException) { return ModLocale.Fallback; }
    }

    /// <summary>The rows of an offer's (or a provider's) entries, built from the last to the first so each row's submenu is
    /// there before it (a node's parent comes before it): no recursion, whatever the depth. Each submenu in its entries'
    /// order, then the order they came in. Every row runs the offer's action with its own argument.</summary>
    internal static MapMenuItem[] Build(IReadOnlyList<MapOfferNode> nodes, MapOfferKey key, IReadOnlyList<string> languages)
    {
        var n = nodes.Count;
        var kids = new List<int>?[n];
        for (var i = 0; i < n; i++)
            if (nodes[i].Parent >= 0) (kids[nodes[i].Parent] ??= new List<int>()).Add(i);
        var items = new MapMenuItem[n];
        for (var i = n - 1; i >= 0; i--)
        {
            var node = nodes[i];
            var children = kids[i] is { } ks ? ks.OrderBy(k => nodes[k].Order).ThenBy(k => k).Select(k => items[k]).ToArray() : [];
            var label = Label(node, languages);
            var entry = new MapMenuEntry(label) { Action = key.Id, Argument = node.Argument, Order = node.Order };
            items[i] = new MapMenuItem(label, true, null, entry, null, key.Mod, children, Offer: key);
        }
        return items;
    }

    /// <summary>The entry's text in this game's language (its lookup order, as a mod's own locale files), else its label.</summary>
    internal static string Label(MapOfferNode node, IReadOnlyList<string> languages)
    {
        foreach (var tag in languages)
            foreach (var (language, text) in node.Labels)
                if (string.Equals(ModLocale.Normalize(language), tag, StringComparison.Ordinal)) return text;
        return node.Label;
    }

    private static MapMenuItem Waiting(MapOfferKey key) => new(WaitingLabel, false, WaitingReason, null, null, key.Mod, [], Offer: key);

    private static bool IsWaiting(MapMenuItem i) => i.Entry is null && !i.Enabled && i.Reason == WaitingReason;

    // ---- a provider's submenu (main thread) ----

    /// <summary>A menu opened with <paramref name="items"/>: the offers among them whose provider has not answered are asked
    /// for, once, with the click.</summary>
    internal static void Opened(MapClick click, IReadOnlyList<MapMenuItem> items)
    {
        var keys = items.Where(i => !i.IsHeading && i.Offer is { HasProvider: true } && i.Children.Any(IsWaiting))
            .Select(i => i.Offer!).Distinct().ToList();
        if (keys.Count == 0) return;
        var t = MapRuntime.Transport;
        uint req;
        lock (Lock)
        {
            req = ++_next;
            _pending = (req, click, items, t.NowMs);
        }
        var w = new MapProvideWire(req, click.Position.X, click.Position.Z, click.Height, (byte)click.Button, (byte)click.Mods, click.Marker,
            keys.Select(k => (k.Mod, k.Id)).ToArray());
        if (t.IsHosting)
        {
            // a hosted game: the server world is this process (as MapActions.Run's hosted path), the asker the host's player
            var from = new MapSender(t.LocalPlayer, "host", 0, null, true);
            var sentAt = t.NowMs;
            t.PostServer(MapOfferServer.OwnerOf(keys[0]), () =>
            {
                MapProvidedWire a;
                try { a = MapOfferServer.ServeProvide(w, from, sentAt); }
                catch (Exception e)
                {
                    MapCalls.Log(LogLevel.Error, $"serving a map menu's offers failed: {e}");
                    a = new MapProvidedWire(req, []);
                }
                t.PostClient(() => OnProvided(a));
            });
            return;
        }
        var ot = MapOfferRuntime.Transport;
        if (!ot.ServerHasOffers || !ot.SendProvide(w)) Resolve(req, []);
    }

    internal static void OnProvided(MapProvidedWire a) => Resolve(a.Request, a.Results);

    /// <summary>The client step: a provider's answer that has not come within the wait of a map action
    /// (<see cref="MapActionClient.TimeoutMs"/>) is given up on here (the UI stops waiting; the server never cut the mod's
    /// provider short): the static entries stay.</summary>
    internal static void Expire(long now)
    {
        uint? req = null;
        lock (Lock)
            if (_pending is { } p && now - p.At >= MapActionClient.TimeoutMs) req = p.Request;
        if (req is { } r) Resolve(r, []);
    }

    private static void Resolve(uint request, IReadOnlyList<(string Mod, string Id, IReadOnlyList<MapOfferNode> Nodes)> results)
    {
        (uint Request, MapClick Click, IReadOnlyList<MapMenuItem> Items, long At) p;
        lock (Lock)
        {
            if (_pending is not { } q || q.Request != request) return;
            p = q;
            _pending = null;
        }
        var languages = ModLocale.LookupOrder(Language());
        var byKey = new Dictionary<(string, string), IReadOnlyList<MapOfferNode>>();
        foreach (var (mod, id, nodes) in results) byKey[(mod, id)] = nodes;
        var next = new List<MapMenuItem>();
        foreach (var item in p.Items)
        {
            if (item.IsHeading || item.Offer is not { HasProvider: true } key || !item.Children.Any(IsWaiting))
            {
                next.Add(item);
                continue;
            }
            var children = item.Children.Where(c => !IsWaiting(c)).ToList();
            if (byKey.TryGetValue((key.Mod, key.Id), out var nodes) && nodes.Count > 0)
            {
                var built = Build(nodes, key, languages);
                children.AddRange(Enumerable.Range(0, nodes.Count).Where(i => nodes[i].Parent < 0)
                    .OrderBy(i => nodes[i].Order).ThenBy(i => i).Select(i => built[i]));
            }
            if (children.Count > 0) next.Add(item with { Children = children });  // an empty submenu leaves the menu
        }
        // a heading with no entry left under it goes too
        var rows = new List<MapMenuItem>();
        for (var i = 0; i < next.Count; i++)
            if (!next[i].IsHeading || (i + 1 < next.Count && !next[i + 1].IsHeading)) rows.Add(next[i]);
        MapPopup.Update(p.Click, rows);
    }

    internal static void ResetForTests()
    {
        lock (Lock)
        {
            _regs = [];
            _trigger = null;
            Parts.Clear();
            _applied = null;
            _pending = null;
            _next = 0;
        }
        _said = null;
    }
}
