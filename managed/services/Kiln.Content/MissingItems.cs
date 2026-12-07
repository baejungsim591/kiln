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
        public DateTime Window;                         // when the connection's current rate window began
        public int Reports;                             // reports taken in that window
        public ContentSync.MissingItemsMsg? Waiting;    // the newest report over the rate: taken when the window ends (Prune)
        public bool Said;                               // the rate line was logged for this connection
    }

    /// <summary>Reports a connection may make in <see cref="RateWindow"/>: a Kiln client sends one a second at most, and only when
    /// what it lacks changed, so only a client that floods reaches it. A report over the rate is not lost: the newest waits and
    /// is taken when the window ends, so the server's view is never older than a window.</summary>
    internal const int MaxReports = 10;
    internal static readonly TimeSpan RateWindow = TimeSpan.FromSeconds(10);
    /// <summary>The rate's clock (tests set it).</summary>
    internal static Func<DateTime> Clock = static () => DateTime.UtcNow;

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

    /// <summary>Keeps <paramref name="p"/>'s report (tests call it without a channel). A client's report is untrusted input: it only
    /// changes what that client itself is sent and may do, and a connection's reports are taken at most <see cref="MaxReports"/>
    /// times in <see cref="RateWindow"/> (each one costs the server a filter of its ids, a log line and a new look of the remap and the
    /// gates at that connection); a report over the rate waits, the newest replacing the one before it.</summary>
    internal static void Set(NetPeer p, ContentSync.MissingItemsMsg m)
    {
        var now = Clock();
        lock (Lock)
        {
            if (Peers.TryGetValue(p.Id, out var e) && ReferenceEquals(e.Peer, p))
            {
                if (now - e.Window >= RateWindow) (e.Window, e.Reports) = (now, 0);
                if (e.Reports >= MaxReports)
                {
                    e.Waiting = m;  // the newest waits for the window's end (Prune)
                    if (!e.Said)
                    {
                        e.Said = true;
                        Backend.Current.Log(0, LogLevel.Warn, $"sync: {p.Name} (0x{p.Id:x}) reports the items it lacks more than {MaxReports} times in " +
                                                             $"{RateWindow.TotalSeconds:0} s: its newest report is taken when that time is over (logged once)");
                    }
                    return;
                }
            }
        }
        Take(p, m, now);
    }

    private static void Take(NetPeer p, ContentSync.MissingItemsMsg m, DateTime now)
    {
        var ids = m.Ids.Where(id => !IsGameItem(id) && ServerHas(id)).Take(ContentSync.MissingItemsMsg.MaxMissing).ToArray();
        var answering = (m.Flags & ContentSync.MissingItemsMsg.FlagAnswering) != 0;
        var overflow = (m.Flags & ContentSync.MissingItemsMsg.FlagOverflow) != 0;
        bool changed;
        lock (Lock)
        {
            var fresh = !Peers.TryGetValue(p.Id, out var e) || !ReferenceEquals(e.Peer, p);
            if (fresh) Peers[p.Id] = e = new Entry { Peer = p, Window = now };
            e!.Reports++;
            e.Waiting = null;
            changed = fresh || e.Answering != answering || e.Overflow != overflow || !e.Ids.AsSpan().SequenceEqual(ids);
            if (changed)
            {
                (e.Answering, e.Overflow, e.Ids) = (answering, overflow, ids);
                _generation++;
            }
        }
        if (!changed) return;
        Backend.Current.Log(0, LogLevel.Info, answering && !overflow
            ? $"sync: {p.Name} (0x{p.Id:x}): shows {ids.Length} Kiln item(s) it lacks as \"Missing mod item\" (the item remap no longer covers it)"
            : $"sync: {p.Name} (0x{p.Id:x}): {(overflow ? "lacks more items than it can report" : "answers no unknown ids")}: the item remap covers it");
    }

    /// <summary>Entries of connections that are gone (a new connection under the same id starts clean, as ReferenceEquals shows), and
    /// the waiting report of a connection whose rate window is over (the server tick calls it every 25 steps).</summary>
    internal static void Prune(IReadOnlyCollection<NetPeer> live)
    {
        var now = Clock();
        List<(NetPeer Peer, ContentSync.MissingItemsMsg Report)> due = [];
        lock (Lock)
        {
            var gone = Peers.Where(kv => !live.Any(p => ReferenceEquals(p, kv.Value.Peer))).Select(kv => kv.Key).ToList();
            foreach (var id in gone) Peers.Remove(id);
            if (gone.Count > 0) _generation++;
            foreach (var e in Peers.Values)
                if (e.Waiting is { } w && now - e.Window >= RateWindow)
                {
                    (e.Window, e.Reports, e.Waiting) = (now, 0, null);
                    due.Add((e.Peer, w));
                }
        }
        foreach (var (p, m) in due) Take(p, m, now);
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
