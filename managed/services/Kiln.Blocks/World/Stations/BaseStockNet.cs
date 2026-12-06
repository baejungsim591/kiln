// SPDX-License-Identifier: MIT
// 0.2.0-dev.32.3 (cstock-live step 3): storage.craftingStock after the start on a joined Kiln client. The server's own crafts,
// fills and deposits follow its world's crafting stock overlay (kiln-items, kiln.internal.basestock: Kiln's edit of each base's
// crafting stock list after the game's rebuild); a joined client rebuilds its own lists from its own templates, so its crafting
// menu and its fill buttons would count the game's own stock:
//  - the server sends each Kiln client, on the channel kiln:craftstock (required: false), the templates its world's overlay
//    makes crafting stock and takes out (BaseStockLists, by template GUID), at the client's join and whenever they change (it
//    looks every 30 steps);
//  - the client hands them to its own kiln-items overlay (kiln.stations set_base_stock_lists), which applies them to its own
//    world's bases after each of its rebuilds, against its own templates (no entry twice where its own start already made a
//    template crafting stock);
//  - a hosting player's own world follows the server world in process: nothing is sent to it;
//  - not authority: the server's crafts and fills take from the server's lists.
// A vanilla client is sent nothing and counts the game's own stock (the server still decides every payment).
// docs/kiln/services/stations.md, "Crafting stock after the start".
using System.Text;

namespace Kiln;

/// <summary>Server to client: the templates the server world's crafting stock overlay makes crafting stock (Add) and takes out
/// (Remove). Both empty: the game's own lists.</summary>
internal sealed record BaseStockLists(Guid[] Add, Guid[] Remove)
{
    internal const ushort Id = 12;  // 1 to 11 are taken on kiln:craftstock (11: RespecStockRows, 31.18)

    internal static void Encode(BaseStockLists m, NetWriter w)
    {
        foreach (var list in new[] { m.Add, m.Remove })
        {
            var n = Math.Min(list.Length, BaseStockNet.MaxGuids);
            w.UInt16((ushort)n);
            for (var i = 0; i < n; i++) w.Guid(list[i]);
        }
    }

    internal static BaseStockLists Decode(ref NetReader r)
    {
        var lists = new Guid[2][];
        var seen = new HashSet<Guid>();
        for (var k = 0; k < 2; k++)
        {
            var n = r.UInt16();
            if (n > BaseStockNet.MaxGuids) throw new InvalidDataException("too many crafting stock templates");
            var list = new Guid[n];
            for (var i = 0; i < n; i++)
            {
                var g = r.Guid();
                if (g == Guid.Empty || !seen.Add(g)) throw new InvalidDataException("invalid crafting stock template");
                list[i] = g;
            }
            lists[k] = list;
        }
        return new(lists[0], lists[1]);
    }
}

internal static class BaseStockNet
{
    internal const int MaxGuids = StationsNative.MaxBaseStock;
    internal const ulong RefreshSteps = 30;  // ~1.2 s, as the other snapshots
    internal static readonly BaseStockLists None = new([], []);

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, string?> Sent = [];  // player -> the key of the last lists that went out
    private static readonly Dictionary<uint, (string Key, ulong Step)> Tried = [];  // throttle retries of the same lists
    private static NetChannel? _channel;
    private static IDisposable? _tick;
    private static bool _attached, _playersWatched;
    private static ulong _lastStep;
    private static bool _looked;
    private static BaseStockLists _current = None;
    private static readonly string NoneKey = Key(None);
    private static string _key = NoneKey;
    private static long _peerLookups;

    /// <summary>Tests: how many players were looked up for a Kiln client with the channel (only players whose client may
    /// still need the lists are).</summary>
    internal static long PeerLookups => Interlocked.Read(ref _peerLookups);

    /// <summary>Test hooks: the server's lists (instead of kiln.stations base_stock_lists), the players whose Kiln client has
    /// the channel, a delivery, the client's native call, whether the server is a Kiln one, whether this game hosts.
    /// <see cref="PlayersHook"/> and <see cref="KilnPeerHook"/> stand in for kiln.players' players in game and the network's
    /// peer check of the real peer list (<see cref="PeersHook"/> replaces the whole list instead).</summary>
    internal static Func<(int Rc, Guid[] Add, Guid[] Remove)>? ListsHook;
    internal static Func<IReadOnlyList<EntityId>>? PeersHook;
    internal static Func<IReadOnlyList<EntityId>>? PlayersHook;
    internal static Func<EntityId, bool>? KilnPeerHook;
    internal static Func<EntityId, BaseStockLists, bool>? SendHook;
    internal static Func<Guid[], Guid[], int>? ApplyHook;
    internal static Func<bool>? ServerSideHook;
    internal static Func<bool>? HostingHook;

    internal static void Attach(NetChannel channel)
    {
        lock (Gate)
        {
            if (_attached) return;
            _attached = true;
            _channel = channel;
        }
        // An older peer has no such message id and drops it.
        channel.Register<BaseStockLists>(BaseStockLists.Id, BaseStockLists.Encode, static (ref NetReader r) => BaseStockLists.Decode(ref r),
            static (m, _) => ClientApply(m), NetDirection.ToClient);
        try
        {
            // Services start in the menu, before a client hosts. Register now so a later server world has its pump too;
            // without a server world (menu or joined client), kiln.stations answers empty lists and nothing is sent.
            if (CraftingCore.HasBaseStock) EnsureTick();
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or TypeInitializationException)
        {
            ModLog.Warn($"kiln.stations: Kiln clients do not follow the crafting stock overlay ({e.Message})");
        }
    }

    private static void EnsureTick()
    {
        lock (Gate) _tick ??= ServiceTick.Add("crafting stock lists", static (in TickInfo t) => Pump(t.Step));
        WatchPlayers();
    }

    private static void WatchPlayers()
    {
        lock (Gate)
        {
            if (_playersWatched) return;
            _playersWatched = true;
        }
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;  // Kiln's own subscription
        try
        {
            Events.On<PlayerLeftEvent>(static e => Gone(e.Player.Entity));
            Events.On<PlayerJoinedEvent>(static e => Joined(e.Player.Entity));
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or TypeInitializationException or FileNotFoundException)
        {
            ModLog.Warn($"kiln.stations: the crafting stock lists do not see players join ({e.Message})");
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
    }

    // ================================================================ server ====

    /// <summary>A player left: the next login in the slot is another client.</summary>
    internal static void Gone(EntityId player)
    {
        lock (Gate)
        {
            Sent.Remove(player.Value);
            Tried.Remove(player.Value);
        }
    }

    /// <summary>Someone joined into the slot: sent the lists as they are at the next tick.</summary>
    internal static void Joined(EntityId player)
    {
        lock (Gate)
        {
            Sent.Remove(player.Value);
            Tried.Remove(player.Value);
        }
    }

    internal static string Key(BaseStockLists m)
    {
        var b = new StringBuilder("+");
        foreach (var g in m.Add) b.Append(g).Append(';');
        b.Append('-');
        foreach (var g in m.Remove) b.Append(g).Append(';');
        return b.ToString();
    }

    /// <summary>The server's tick: the lists looked at every 30 steps; each Kiln client whose last lists differ is sent them.</summary>
    internal static void Pump(ulong step)
    {
        var refresh = !_looked || step >= _lastStep + RefreshSteps || step < _lastStep;
        if (refresh)
        {
            _looked = true;
            _lastStep = step;
            BaseStockLists now;
            try
            {
                var (rc, add, remove) = ListsHook?.Invoke() ?? Read();
                now = rc == StationsNative.Ok ? new BaseStockLists(add.Take(MaxGuids).ToArray(), remove.Take(MaxGuids).ToArray()) : None;
            }
            catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException)
            {
                now = None;
            }
            lock (Gate)
            {
                _current = now;
                _key = Key(now);
            }
        }
        BaseStockLists m;
        string key;
        lock (Gate) (m, key) = (_current, _key);
        IReadOnlyList<EntityId> peers;
        try
        {
            peers = PeersHook?.Invoke() ?? KilnPeers(key, step);
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            return;
        }
        foreach (var player in peers)
        {
            lock (Gate)
            {
                if (Settled(player, key, step)) continue;
                Tried[player.Value] = (key, step);
            }
            var ok = Deliver(player, m);
            lock (Gate) Sent[player.Value] = ok ? key : null;
        }
    }

    private static (int Rc, Guid[] Add, Guid[] Remove) Read()
    {
        var (rc, add, remove) = CraftingCore.BaseStockLists();
        return (rc, Guids(add, add.Length / 16), Guids(remove, remove.Length / 16));
    }

    // Nothing to send to this player now: their client has these lists (a client never sent anything holds the game's own
    // lists: empty lists need no message), or a send of them failed less than RefreshSteps ago. Under Gate.
    private static bool Settled(EntityId player, string key, ulong step) =>
        (Sent.TryGetValue(player.Value, out var last) ? last == key : key == NoneKey) ||
        (Tried.TryGetValue(player.Value, out var tried) && tried.Key == key && step >= tried.Step && step - tried.Step < RefreshSteps);

    // The players whose Kiln client has the channel (a hosting player's own world follows in process: not listed), among the
    // players not settled with these lists: Pump skips a settled player whether or not their client has the channel, so only
    // the others are looked up (an idle server looks up nobody). Same order as Players.All. The look-ups never throw per
    // player (the hosting and peer reads answer for the whole process), so leaving the settled ones out changes no outcome.
    private static IReadOnlyList<EntityId> KilnPeers(string key, ulong step)
    {
        List<EntityId>? out_ = null;
        foreach (var p in PlayersHook?.Invoke() ?? InGame())
        {
            lock (Gate)
                if (Settled(p, key, step)) continue;
            Interlocked.Increment(ref _peerLookups);
            if (KilnPeerHook is { } hook ? hook(p) : IsKilnPeer(p)) (out_ ??= []).Add(p);
        }
        return out_ ?? (IReadOnlyList<EntityId>)[];
    }

    private static IEnumerable<EntityId> InGame()
    {
        foreach (var p in Players.All) yield return p.Entity;
    }

    private static bool IsKilnPeer(EntityId player) =>
        !(Client.IsHosting && Client.HasLocalPlayer && Client.LocalPlayer == player) &&
        Network.PeerOf(player) is { } peer && peer.HasChannel(CraftStock.ChannelName);

    private static bool Deliver(EntityId player, BaseStockLists m)
    {
        if (SendHook is { } hook) return hook(player, m);
        return _channel is not null && _channel.SendTo(player, m);
    }

    /// <summary>The 16-byte template GUIDs kiln-items takes and gives (the game's byte order) from and to Guids.</summary>
    internal static byte[] Bytes(Guid[] list)
    {
        var b = new byte[16 * list.Length];
        for (var i = 0; i < list.Length; i++) list[i].TryWriteBytes(b.AsSpan(16 * i, 16));
        return b;
    }

    internal static Guid[] Guids(byte[] bytes, int n)
    {
        var list = new Guid[n];
        for (var i = 0; i < n; i++) list[i] = new Guid(bytes.AsSpan(16 * i, 16));
        return list;
    }

    // ================================================================ client ====

    private static bool ServerSide() => ServerSideHook?.Invoke() ?? Network.ServerHasKiln;
    private static bool Hosting() => HostingHook?.Invoke() ?? Client.IsHosting;

    /// <summary>Hands the server's lists to kiln-items: a joined client's own overlay follows them; from a vanilla or older server
    /// the client's lists are cleared; a hosting player's game follows its server world in process (nothing to do).</summary>
    internal static bool ClientApply(BaseStockLists m)
    {
        if (Hosting()) return true;
        var lists = ServerSide() ? m : None;
        var rc = ApplyHook?.Invoke(lists.Add, lists.Remove) ?? CraftingCore.SetBaseStockLists(Bytes(lists.Add), Bytes(lists.Remove));
        return rc == StationsNative.Ok;
    }

    /// <summary>Tests: everything back to the start.</summary>
    internal static void ResetForTests()
    {
        lock (Gate)
        {
            Sent.Clear();
            Tried.Clear();
            _tick?.Dispose();
            _tick = null;
            _lastStep = 0;
            _looked = false;
            _current = None;
            _key = NoneKey;
        }
        ListsHook = null;
        PeersHook = null;
        PlayersHook = null;
        KilnPeerHook = null;
        SendHook = null;
        ApplyHook = null;
        ServerSideHook = null;
        HostingHook = null;
    }
}
