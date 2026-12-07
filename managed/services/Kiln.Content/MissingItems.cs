// SPDX-License-Identifier: MIT
// What each connected Kiln client says it lacks (kiln:content message 3, MissingItemsMsg): the items its game shows as Kiln's
// "Missing mod item". The server keeps the real items (it never creates the null item); this store only tells the item remap
// (Kiln.Replication Peers.RemapByDefault) that such a client needs no empty slots, and the gate (Kiln.Gameplay MissingItemsGate)
// which of the client's items it cannot use. Written and read on the server's tick thread.
namespace Kiln;

internal static class MissingItems
{
    private sealed class Entry
    {
        public required NetPeer Peer;
        public bool Answering, Overflow;
        public uint[] Ids = [];
    }

    private static readonly object Lock = new();
    private static readonly Dictionary<uint, Entry> Peers = new();  // peer id -> what it said (its connection is checked)
    private static ulong _generation;

    /// <summary>The server's registry has this item (tests set it): the ids a client lacks that the server does not know are
    /// not kept (the client may lack an item of another loader).</summary>
    internal static Func<uint, bool> ServerHas = static id => Items.Get(new ItemId(id)) is not null;
    /// <summary>The id is a game item (the game's own, never a mod's): a client cannot lack one (tests set it).</summary>
    internal static Func<uint, bool> IsGameItem = static id => ItemCatalog.Ships(id);

    /// <summary>Moves whenever what any peer lacks changed (a message that changed an entry, a peer that left).</summary>
    internal static ulong Generation
    {
        get { lock (Lock) return _generation; }
    }

    /// <summary>Some connected client shows items it lacks (so a gate that costs a step for everyone is worth subscribing).</summary>
    internal static bool Any
    {
        get
        {
            lock (Lock) return Peers.Values.Any(static e => e.Answering && !e.Overflow && e.Ids.Length > 0);
        }
    }

    /// <summary>The client said it shows what it lacks as the null item (and not more than the report holds): the item remap
    /// leaves it alone by default.</summary>
    internal static bool ShowsMissingItems(NetPeer p)
    {
        lock (Lock) return Peers.TryGetValue(p.Id, out var e) && ReferenceEquals(e.Peer, p) && e.Answering && !e.Overflow;
    }

    /// <summary>This connection's client shows this item as "Missing mod item" (it said so, and the server has the item).</summary>
    internal static bool Lacks(NetPeer p, uint id)
    {
        lock (Lock)
            return Peers.TryGetValue(p.Id, out var e) && ReferenceEquals(e.Peer, p) && e.Answering && !e.Overflow &&
                   Array.BinarySearch(e.Ids, id) >= 0;
    }

    /// <summary>The ids this connection's client shows as the null item (sorted; empty when it shows none).</summary>
    internal static IReadOnlyList<uint> LackedBy(NetPeer p)
    {
        lock (Lock) return Peers.TryGetValue(p.Id, out var e) && ReferenceEquals(e.Peer, p) && e.Answering && !e.Overflow ? e.Ids : [];
    }

    /// <summary>The client's report. Its ids are kept when the server's registry has the item and it is no game item (a client
    /// cannot lack a game item, and a report must not make the server block one), at most <see cref="ContentSync.MissingItemsMsg.MaxMissing"/>.</summary>
    internal static void OnMissing(ContentSync.MissingItemsMsg m, NetContext ctx) => Set(ctx.Sender, m);

    /// <summary>Keeps <paramref name="p"/>'s report (tests call it without a channel).</summary>
    internal static void Set(NetPeer p, ContentSync.MissingItemsMsg m)
    {
        var ids = m.Ids.Where(id => !IsGameItem(id) && ServerHas(id)).Take(ContentSync.MissingItemsMsg.MaxMissing).ToArray();
        var answering = (m.Flags & ContentSync.MissingItemsMsg.FlagAnswering) != 0;
        var overflow = (m.Flags & ContentSync.MissingItemsMsg.FlagOverflow) != 0;
        bool changed;
        lock (Lock)
        {
            Peers.TryGetValue(p.Id, out var old);
            var same = old is not null && ReferenceEquals(old.Peer, p) && old.Answering == answering && old.Overflow == overflow &&
                       old.Ids.AsSpan().SequenceEqual(ids);
            changed = !same;
            if (changed)
            {
                Peers[p.Id] = new Entry { Peer = p, Answering = answering, Overflow = overflow, Ids = ids };
                _generation++;
            }
        }
        if (!changed) return;
        Backend.Current.Log(0, LogLevel.Info, answering && !overflow
            ? $"sync: {p.Name} (0x{p.Id:x}): shows {ids.Length} Kiln item(s) it lacks as \"Missing mod item\" (the item remap no longer covers it)"
            : $"sync: {p.Name} (0x{p.Id:x}): {(overflow ? "lacks more items than it can report" : "answers no unknown ids")}: the item remap covers it");
    }

    /// <summary>Entries of connections that are gone (a new connection under the same id starts clean, as ReferenceEquals shows).</summary>
    internal static void Prune(IReadOnlyCollection<NetPeer> live)
    {
        lock (Lock)
        {
            var gone = Peers.Where(kv => !live.Any(p => ReferenceEquals(p, kv.Value.Peer))).Select(kv => kv.Key).ToList();
            foreach (var id in gone) Peers.Remove(id);
            if (gone.Count > 0) _generation++;
        }
    }

    internal static void Clear()
    {
        lock (Lock)
        {
            if (Peers.Count > 0) _generation++;
            Peers.Clear();
        }
    }

    /// <summary>Subscriptions that exist only while some client shows items it lacks (<see cref="Any"/>): subscribing to some events
    /// (a toss, a container transfer) holds the game's action one step for every player, which a server where nobody lacks anything
    /// has no reason to pay. Checked at each service tick, and only when <see cref="Generation"/> moved; the handlers run on the tick
    /// thread as Kiln (no current mod).</summary>
    internal sealed class WhileAny : IDisposable
    {
        private readonly Func<IReadOnlyList<IDisposable>> _subscribe;
        private readonly IDisposable _tick;
        private IReadOnlyList<IDisposable>? _subs;
        private ulong _seen = ulong.MaxValue;

        /// <param name="name">The service tick's name.</param>
        /// <param name="subscribe">Makes the subscriptions (each <c>Events.On</c> in its own try: one a build lacks is skipped).</param>
        internal WhileAny(string name, Func<IReadOnlyList<IDisposable>> subscribe)
        {
            _subscribe = subscribe;
            _tick = ServiceTick.Add(name, (in TickInfo _) => Step());
        }

        /// <summary>The subscriptions exist now.</summary>
        internal bool Subscribed => _subs != null;

        /// <summary>One look (a service tick does it; tests call it).</summary>
        internal void Step()
        {
            var generation = Generation;
            if (generation == _seen) return;
            _seen = generation;
            var any = Any;
            if (any && _subs == null) _subs = _subscribe();
            else if (!any && _subs != null) Drop();
        }

        private void Drop()
        {
            foreach (var s in _subs!) s.Dispose();
            _subs = null;
        }

        public void Dispose()
        {
            _tick.Dispose();
            if (_subs != null) Drop();
        }
    }
}
