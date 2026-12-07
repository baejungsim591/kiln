// SPDX-License-Identifier: MIT
// Kiln.Replication's item remap (the dossier's chapter 15 §4 M3 "Item-id remap", "What a vanilla peer can safely be
// sent"; DESIGN "Vanilla safety"; owner decision 2026-11-20: an item without a declared look-alike shows as an empty
// slot). Kiln runs it by itself on every server and hosted world: while Kiln-only items exist, every peer that lacks them
// (Peers.RemapByDefault: vanilla clients, and Kiln clients without the server's content that do not show what they lack as
// "Missing mod item") is sent each Kiln-only item id as its look-alike, or 0. The native step (remap.cpp) fails closed; this side builds its table: the item-id sites of every
// component that can travel (from the live registry and the game's reflected types), each with its slot's clear (an id
// that becomes 0 empties its whole slot: the 12-06 client crash), the game's own item ids, and each Kiln-only item's
// look-alike (its declared ItemDefinition.VanillaLook when that is a game item of the same kind, else none: the item it
// is based on is not used). While Kiln-only items exist and the remap is not working, clients without Kiln are refused at
// the door (NetAdmission), as letting them in could crash them.
namespace Kiln;

internal static unsafe class ItemRemap
{
    private static readonly object Gate = new();
    private static readonly List<Selection> Selectors = [];
    internal static Func<(int KilnOnly, int WithoutLook)>? OfflineItems;
    private static bool _started, _required;
    private static IDisposable? _admission;
    private static int _tick;
    private static ulong _tableKey;          // what the installed table was built from
    private static bool _active;
    private static int _sites, _kilnOnly, _withoutLook;
    private static ReplNetNative.ItemSite[]? _siteCache;

    /// <summary>A selector's peers as ids (review should 8): [] (every peer) becomes every machine's peer; [0] (none) becomes none.</summary>
    internal static uint[] ExpandAll(uint[] picked, uint[] machinePeers)
    {
        if (picked.Length == 1 && picked[0] == 0) return [];
        if (picked.Length > 0) return picked;
        return machinePeers.Where(p => p != 0).ToArray();
    }

    private static uint[] MachinePeers()
    {
        Span<uint> ids = stackalloc uint[FilterHost.Machines];
        Span<byte> flags = stackalloc byte[FilterHost.Machines];
        return ReplNetNative.MachinePeers(ids, flags) == ReplNative.Ok ? Remappable(ids, flags) : [];
    }

    /// <summary>Kiln's own rule plus the mods' (RemapItems).</summary>
    internal static IDisposable AddSelector(PeerSelector peers)
    {
        var selection = new Selection(peers);
        lock (Gate) Selectors.Add(selection);
        if (ModContext.CurrentMod is { } mod) mod.Retiring += selection.Dispose;
        return selection;
    }

    private sealed class Selection(PeerSelector peers) : IDisposable
    {
        public PeerSelector Peers { get; } = peers;

        public void Dispose()
        {
            lock (Gate) Selectors.Remove(this);
        }
    }

    internal static void EndOfflineSession()
    {
        OfflineItems = null;
        lock (Gate) Selectors.Clear();
    }

    internal static ReplRemapStats Stats()
    {
        var s = new ReplNetNative.RemapStats { Size = (uint)sizeof(ReplNetNative.RemapStats) };
        var t = ReplNetNative.T;
        if (t != null) t->RemapStatsFn(&s);
        if (OfflineItems?.Invoke() is { } items)
            return new ReplRemapStats(s.Sites != 0 && s.Running != 0, (int)s.Sites, items.KilnOnly, items.WithoutLook,
                (long)s.Snapshots, (long)s.Remapped, (long)s.Zeroed, (long)s.Faults);
        return new ReplRemapStats(_active && s.Running != 0, _sites, _kilnOnly, _withoutLook, (long)s.Snapshots, (long)s.Remapped, (long)s.Zeroed,
            (long)s.Faults);
    }

    /// <summary>Started with the filters' service tick (ReplicationStartup starts it on servers and hosts).</summary>
    internal static void Start()
    {
        if (_started) return;
        _started = true;
        FilterHost.EnsureTick();
    }

    // The remap works: its table is in and kiln.repl.net says it runs (its hook in when needed, never faulted, every remapped
    // state placed or blanked). Read every step.
    private static bool _running = true;
    private static uint _reason;
    private static bool Working => _active && _running;
    private static readonly HashSet<uint> Kicked = [];

    private static readonly string[] Reasons =
        ["", "the game refused Kiln's snapshot hook", "the snapshot step faulted", "a state could not be placed or blanked", "this game build has no remap"];

    // Review must 2 (fail closed): when the remap stops while Kiln-only items exist, players without Kiln never get them
    // raw. New joins follow vanillaWithoutRemap (the admission rule); under "refuse" connected vanilla players are
    // disconnected with a reason, under "allow" they stay (kiln.repl.net blanks what it cannot remap, or it stopped).
    private static void Watch(ReplNetNative.Table* t)
    {
        var s = new ReplNetNative.RemapStats { Size = (uint)sizeof(ReplNetNative.RemapStats) };
        if (t->RemapStatsFn(&s) != ReplNative.Ok) return;
        var running = s.Running != 0;
        if (running == _running && s.Reason == _reason) return;
        _running = running;
        _reason = s.Reason;
        if (running)
        {
            Kicked.Clear();
            ReplNetLog.Info("repl: item remap works again");
            return;
        }
        var why = s.Reason < Reasons.Length ? Reasons[s.Reason] : $"reason {s.Reason}";
        ReplNetLog.Warn($"repl: item remap stopped ({why}): clients without Kiln are {(AllowWithoutRemap() ? "kept (vanillaWithoutRemap allow)" : "refused and disconnected")}");
    }

    /// <summary>The peers to disconnect when Kiln-only items exist and the remap does not work, with or without its table
    /// (recheck B: also a server whose first Kiln-only item came after vanilla players joined): only peers kiln.net decided
    /// are vanilla, never a Kiln client still in its handshake.</summary>
    internal static IEnumerable<NetPeer> ToKick(IEnumerable<NetPeer> peers, int kilnOnly, bool working, bool active, bool allow) =>
        working || kilnOnly == 0 || allow ? [] : peers.Where(p => p.State == NetPeerState.Vanilla);

    /// <summary>The machines' peers RemapItems(Peers.All) covers (recheck E): never machine 0 (a dedicated server itself, a
    /// hosted world's own client, which has its content) nor the local client, as LackingContent.</summary>
    internal static uint[] Remappable(ReadOnlySpan<uint> ids, ReadOnlySpan<byte> flags)
    {
        var list = new List<uint>();
        for (var m = 1; m < ids.Length; m++)
            if (ids[m] != 0 && (flags[m] & ReplNative.PeerLocal) == 0) list.Add(ids[m]);
        return [.. list];
    }

    // The item registry's size, read every step (cheap): a hot-loaded item mod refreshes the table at once, not up to
    // 120 steps later (recheck B's window).
    private static int _items = -1;
    private static bool ItemsChanged()
    {
        try
        {
            var n = Content.Status()?.Items ?? -1;
            if (n == _items) return false;
            _items = n;
            return true;
        }
        catch (Exception)
        {
            return false;
        }
    }

    private static void KickVanilla()
    {
        if (Working || _kilnOnly == 0) return;
        IReadOnlyList<NetPeer> peers;
        try
        {
            peers = Network.Peers;
        }
        catch (Exception)
        {
            return;
        }
        foreach (var p in ToKick(peers, _kilnOnly, Working, _active, AllowWithoutRemap()))
        {
            if (!Kicked.Add(p.Id)) continue;
            ReplNetLog.Warn($"repl: disconnecting {p.Name} (0x{p.Id:x}): this server has items only Kiln has and cannot hide them from clients without Kiln right now");
            _ = Network.Kick(p, "This server has items only Kiln has and cannot hide them from your game right now. Join with Kiln.");
        }
    }

    /// <summary>Every step (tick thread): the table every 2 s (content can grow at any time), the peers every step (each
    /// publication classifies the peers that are behind a machine now: until it, kiln.repl.net remaps a new peer).</summary>
    internal static void Tick()
    {
        var t = ReplNetNative.T;
        if (OfflineItems is not null)
        {
            // The harness scripts the remap inputs. It still uses the mod selectors and the vanilla peer rule.
            if (t != null && (t->Capabilities() & ReplNetNative.CapRemap) != 0)
                PublishPeers(t, SelectedPeers());
            return;
        }
        if (!_required) Require();  // also when the remap cannot run: then it refuses (a no-op where nobody joins)
        if (_tick++ % 120 == 0 || ItemsChanged()) RefreshTable(t);
        if (t != null && _active) Watch(t);
        KickVanilla();
        if (!_active || t == null) return;
        // Every step, changed or not: kiln.repl.net remaps a peer that is new behind a machine (a vanilla client that just
        // joined, a slot another peer took) until a publication has seen it, so this call is what classifies it.
        PublishPeers(t, SelectedPeers());
    }

    private static uint[] SelectedPeers()
    {
        List<PeerSelector> selectors;
        lock (Gate) selectors = [Peers.RemapByDefault, .. Selectors.Select(s => s.Peers)];
        var set = new SortedSet<uint>();
        var machines = MachinePeers();
        foreach (var sel in selectors)
            foreach (var id in ExpandAll(FilterHost.PeersOf(sel), machines))
                set.Add(id);
        return set.Count == 0 ? [0] : set.ToArray();
    }

    private static void PublishPeers(ReplNetNative.Table* t, uint[] peers)
    {
        fixed (uint* p = peers) t->RemapPeers(p, (uint)peers.Length);
    }

    /// <summary>A client without Kiln is let in only while no Kiln-only item exists or the remap works.</summary>
    private static void Require()
    {
        _required = true;
        try
        {
            _admission = NetAdmission.Require("repl.itemremap", static () => _kilnOnly == 0 || Working || AllowWithoutRemap(),
                "this server has items only Kiln has and cannot hide them from clients without Kiln");
        }
        catch (Exception e)
        {
            ReplNetLog.Warn($"repl: the item remap could not register its admission rule: {e.Message}");
        }
    }

    private static bool ReadInstalled(ReplNetNative.Table* t)
    {
        var s = new ReplNetNative.RemapStats { Size = (uint)sizeof(ReplNetNative.RemapStats) };
        return t->RemapStatsFn(&s) == ReplNative.Ok && s.Sites > 0;
    }

    // kiln/config/replication.json {"vanillaWithoutRemap": "refuse" | "allow"}: what happens to a client without Kiln while
    // Kiln-only items exist and the remap cannot run on this game build. Default "refuse" (it could crash on an id it does
    // not know); "allow" lets it in anyway, at the server owner's risk. Read again when the file changes.
    private static DateTime _cfgStamp;
    private static bool _allow;
    internal static bool AllowWithoutRemap()
    {
        try
        {
            var file = Path.Combine(KilnPaths.Config, "replication.json");
            var stamp = File.Exists(file) ? File.GetLastWriteTimeUtc(file) : DateTime.MinValue;
            if (stamp == _cfgStamp) return _allow;
            _cfgStamp = stamp;
            var was = _allow;
            _allow = stamp != DateTime.MinValue &&
                     System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(file))?["vanillaWithoutRemap"]?.GetValue<string>() is "allow";
            if (_allow != was)
                ReplNetLog.Warn(_allow
                    ? "repl: replication.json vanillaWithoutRemap \"allow\": clients without Kiln are let in even when Kiln-only items cannot be hidden from them"
                    : "repl: replication.json vanillaWithoutRemap \"refuse\" (the default)");
        }
        catch (Exception e)
        {
            ReplNetLog.WarnOnce($"repl: replication.json could not be read ({e.Message}); vanillaWithoutRemap stays \"refuse\"");
            _allow = false;
        }
        return _allow;
    }

    // kiln/config/replication.json {"kilnClientsMissingItems": "show" | "hide"} (null-item): "show" (the default) leaves a Kiln client that
    // reports it shows what it lacks as "Missing mod item" out of the remap (it gets the real ids, and the null item stands for what it
    // lacks); "hide" covers every Kiln client lacking the content as before, an empty slot for each Kiln item until its content is current.
    // Read again when the file changes.
    private static DateTime _showStamp;
    private static bool _show = true;
    internal static bool KilnClientsSeeMissingItems()
    {
        try
        {
            var file = Path.Combine(KilnPaths.Config, "replication.json");
            var stamp = File.Exists(file) ? File.GetLastWriteTimeUtc(file) : DateTime.MinValue;
            if (stamp == _showStamp) return _show;
            _showStamp = stamp;
            var was = _show;
            _show = stamp == DateTime.MinValue ||
                    System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(file))?["kilnClientsMissingItems"]?.GetValue<string>() is not "hide";
            if (_show != was)
                ReplNetLog.Warn(_show
                    ? "repl: replication.json kilnClientsMissingItems \"show\" (the default): a Kiln client that reports what it lacks shows it as \"Missing mod item\" and is not remapped"
                    : "repl: replication.json kilnClientsMissingItems \"hide\": every Kiln client lacking the server's content is remapped, as clients without Kiln are");
        }
        catch (Exception e)
        {
            ReplNetLog.WarnOnce($"repl: replication.json could not be read ({e.Message}); kilnClientsMissingItems stays \"show\"");
            _show = true;
        }
        return _show;
    }

    /// <summary>The ids a client without Kiln has: every item of the list that is not a Kiln-only item and not Kiln's null item
    /// (MissingItem.Id, in every registry and in no list: no game id, so a look-alike is never it and the remap's fail-closed
    /// path empties its slot).</summary>
    internal static uint[] GameIds(IEnumerable<ItemInfo> all, ISet<uint> kilnIds) =>
        all.Select(i => i.Id.Value).Where(id => id != 0 && id != MissingItem.Id && !kilnIds.Contains(id)).Distinct().OrderBy(x => x).ToArray();

    private static void RefreshTable(ReplNetNative.Table* t)
    {
        IReadOnlyList<ContentDefinition> defs;
        try
        {
            defs = NewContent.Definitions();
        }
        catch (Exception)
        {
            defs = [];
        }
        var kilnOnly = defs.Where(d => d.Kind == ContentKind.Items && d.State is "registered" or "orphaned").ToList();
        _kilnOnly = kilnOnly.Count;
        if (t == null || (t->Capabilities() & ReplNetNative.CapRemap) == 0)
        {
            if (kilnOnly.Count > 0) ReplNetLog.WarnOnce("repl: Kiln-only items exist and the item remap is not available on this build: clients without Kiln are refused");
            _active = false;
            return;
        }
        if (kilnOnly.Count == 0)
        {
            if (_active)
            {
                ReplNetNative.ItemSite none = default;
                t->RemapSet(&none, 0, null, 0, null, 0);
                _active = false;
                _tableKey = 0;
                ReplNetLog.Info("repl: item remap off (no Kiln-only items)");
            }
            return;
        }
        IReadOnlyList<ItemInfo> all;
        try
        {
            all = Items.All;
        }
        catch (Exception)
        {
            return;  // the item registry is not read yet
        }
        if (all.Count == 0) return;
        var kilnIds = new HashSet<uint>(kilnOnly.Select(d => d.Id));
        var key = (ulong)kilnIds.Count * 1000003UL ^ (ulong)all.Count;
        foreach (var id in kilnIds) key = key * 31 + id;
        foreach (var (g, look) in NewContent.VanillaLooks) key = key * 31 + (ulong)g.GetHashCode() + (ulong)look.Length;
        if (_active && key == _tableKey) return;
        var sites = _siteCache ?? BuildSites();
        if (sites.Length == 0)
        {
            ReplNetLog.WarnOnce("repl: item remap waits: no item-id site found yet (no world, or the game's reflected types are not here)");
            return;
        }
        _siteCache = sites;
        var gameIds = GameIds(all, kilnIds);
        var byId = all.ToDictionary(i => i.Id.Value, i => i);
        var gameSet = new HashSet<uint>(gameIds);
        var map = new List<ReplNetNative.ItemMap>();
        var without = 0;
        foreach (var d in kilnOnly)
        {
            var look = LookAlike(d, byId, gameSet, out var why);
            if (look == 0)
            {
                without++;
                ReplNetLog.InfoOnce($"repl: {d.Name} has no vanilla look-alike ({why}): players without it see an empty slot");
            }
            map.Add(new ReplNetNative.ItemMap { From = d.Id, To = look });
        }
        var mapArr = map.OrderBy(m => m.From).ToArray();
        int rc;
        fixed (ReplNetNative.ItemSite* s = sites)
        fixed (uint* g = gameIds)
        fixed (ReplNetNative.ItemMap* m = mapArr)
            rc = t->RemapSet(s, (uint)sites.Length, g, (uint)gameIds.Length, m, (uint)mapArr.Length);
        // the table is in (OK, or UNAVAILABLE = installed but the remap does not run now: Watch reads why); not refused
        _active = rc is ReplNative.Ok or ReplNative.Unavailable && t->RemapStatsFn != null && ReadInstalled(t);
        _tableKey = _active ? key : 0;
        if (!_active && rc == ReplNative.Unavailable) return;  // no server world here (a game client that does not host)
        _sites = sites.Length;
        _withoutLook = without;
        if (_active)
            ReplNetLog.Info($"repl: item remap on: {kilnOnly.Count} Kiln-only item(s), {without} without a look-alike, {sites.Length} sites, {gameIds.Length} game items");
        else
            ReplNetLog.Warn($"repl: the item remap table was refused ({rc}): clients without Kiln are refused while Kiln-only items exist");
    }

    /// <summary>A Kiln-only item's look-alike: its declared VanillaLook, a game item of the same kind (category and
    /// equipment slot). 0 when there is none (owner decision 2026-11-20: no declared look-alike = an empty slot; the item
    /// it is based on is not used, so a mod decides what players without it see).</summary>
    internal static uint LookAlike(ContentDefinition d, IReadOnlyDictionary<uint, ItemInfo> byId, IReadOnlySet<uint> game, out string why)
    {
        why = "";
        byId.TryGetValue(d.Id, out var self);
        uint Pick(string? text, string what, ref string reason)
        {
            if (string.IsNullOrWhiteSpace(text)) return 0;
            ItemInfo? info;
            try
            {
                info = Items.Lookup(text);
            }
            catch (Exception)
            {
                info = null;
            }
            if (info is null || !game.Contains(info.Id.Value))
            {
                reason = $"{what} {text} is not a game item";
                return 0;
            }
            if (self is not null && (info.Category != self.Category || info.EquipSlot != self.EquipSlot))
            {
                reason = $"{what} {text} is another kind of item";
                return 0;
            }
            return info.Id.Value;
        }
        var reason = "it declares no VanillaLook";
        NewContent.VanillaLooks.TryGetValue(d.Guid, out var declared);
        var look = Pick(declared, "its VanillaLook", ref reason);
        if (look == 0 && declared is not null) ReplNetLog.WarnOnce($"repl: {d.Name}: {reason}");
        why = reason;
        return look;
    }

    /// <summary>Every keen::ItemId inside a component that may travel (its registry usage has a client or prediction bit),
    /// through structs and fixed arrays, each with its slot's clear (<see cref="SitesOf"/>).</summary>
    internal static ReplNetNative.ItemSite[] BuildSites()
    {
        var list = new List<ReplNetNative.ItemSite>();
        IReadOnlyList<GameType> comps;
        try
        {
            comps = GameTypes.Components;
        }
        catch (Exception)
        {
            return [];
        }
        if (comps.Count > 0) WarnMissingSlotTypes(GameTypes.Find);  // (no types at all: they are not read yet, BuildSites waits for them)
        foreach (var c in comps)
        {
            var info = Replication.Component(c.QualifiedName);
            if (info is null || !(info.MayBeOnClientChannel || info.MayBeOnPredictionChannel)) continue;
            foreach (var (off, count, stride, clear) in SitesOf(c))
            {
                if (off < 0 || off > ushort.MaxValue || count < 1 || count > ushort.MaxValue || stride > ushort.MaxValue) continue;
                if (off + (count - 1) * stride + 4 > info.Size) continue;
                list.Add(new ReplNetNative.ItemSite
                {
                    ComponentHash = info.Hash, Offset = (ushort)off, Count = (ushort)count, Stride = (ushort)(count > 1 ? stride : 0),
                    Clear = SlotFits(off, count, stride, clear, info.Size) ? (ushort)clear : (ushort)0,
                });
            }
        }
        return [.. list];
    }

    /// <summary>One warning (a 32.25 review leftover) when the game's reflected types lack one of the <see cref="SlotTypes"/>
    /// (a build that renamed it): its item ids are then remapped alone, as before the 12-06 fix, and an id that becomes 0
    /// leaves the slot's count and item entity (the client crash). Without it nothing would say so.</summary>
    internal static void WarnMissingSlotTypes(Func<string, GameType?> find)
    {
        string[] missing;
        try
        {
            missing = [.. SlotTypes.Where(name => find(name) is null)];
        }
        catch (Exception)
        {
            return;  // the reflection is not readable now: the sites wait for it (BuildSites)
        }
        if (missing.Length > 0)
            ReplNetLog.WarnOnce($"repl: the game's reflected type {string.Join(" and ", missing)} was not found: the item remap clears only the item id of such " +
                "a slot, so an id that becomes 0 leaves the slot's count and item entity (a client without Kiln may crash on it)");
    }

    /// <summary>A slot's clear the native step takes (remap_set refuses the whole table otherwise): more than the id, inside
    /// the component, and in an array no longer than the stride. One that does not fit (never on a sound type) leaves the
    /// id alone, as before.</summary>
    internal static bool SlotFits(int offset, int count, int stride, int clear, int size) =>
        clear is > 4 and <= ushort.MaxValue && (count == 1 || clear <= stride) && offset + (long)(count - 1) * stride + clear <= size;

    /// <summary>The game's item slot structs (reflected types): an item id with that item's instance data. An id the remap
    /// turns into 0 takes the rest of its slot with it, so the peer reads an empty slot and never an item entity (pide)
    /// without its item: the 12-06 client crash, where a zeroed wand kept its count and item entity in the hotbar's
    /// keen::ItemStack and the game's armour step read the perks of a null ItemInfo. keen::ItemStack {id; data {count,
    /// pide}}; keen::ItemInstanceInfo {slotId; itemId; pide; stateMask}: the slot it names stays, as in the game's own
    /// instance of an empty slot.</summary>
    internal static readonly string[] SlotTypes = ["keen::ItemStack", "keen::ItemInstanceInfo"];

    /// <summary>One component type's item-id sites: (offset, count, stride, clear). clear: for the item id of an item slot
    /// (<see cref="SlotTypes"/>, its only one) the bytes from the id to the end of that struct, else 0.</summary>
    internal static List<(int Offset, int Count, int Stride, int Clear)> SitesOf(GameType component)
    {
        var found = new List<(int Offset, int Count, int Stride, int Clear)>();
        Walk(component, 0, found, 0, 0);
        return found;
    }

    internal static bool IsItemId(GameType t) =>
        t.QualifiedName == "keen::ItemId" || (t.Kind != GameTypeKind.Struct && t.Inner is { QualifiedName: "keen::ItemId" });

    private static void Walk(GameType t, int baseOffset, List<(int Offset, int Count, int Stride, int Clear)> found, int depth, int clear)
    {
        if (depth > 12) return;
        if (IsItemId(t))
        {
            found.Add((baseOffset, 1, 0, clear));
            return;
        }
        if (t.Kind == GameTypeKind.StaticArray && t.Inner is { Size: > 0 } inner)
        {
            var n = t.ArrayLength;
            var sub = new List<(int Offset, int Count, int Stride, int Clear)>();
            Walk(inner, 0, sub, depth + 1, 0);
            foreach (var (o, c, s, k) in sub)
                if (c == 1) found.Add((baseOffset + o, n, inner.Size, k));
                else for (var i = 0; i < n; i++) found.Add((baseOffset + i * inner.Size + o, c, s, k));
            return;
        }
        if (t.Kind != GameTypeKind.Struct) return;
        var fields = t.AllFields.ToArray();
        var slot = SlotTypes.Contains(t.QualifiedName) && fields.Count(f => IsItemId(f.Type)) == 1;
        foreach (var f in fields)
            Walk(f.Type, baseOffset + f.Offset, found, depth + 1, slot && IsItemId(f.Type) ? t.Size - f.Offset : 0);
    }
}

/// <summary>kiln.log lines of Kiln.Replication's network parts.</summary>
internal static class ReplNetLog
{
    private static readonly HashSet<string> Once = [];

    internal static void Info(string line) => Write(LogLevel.Info, line);
    internal static void Warn(string line) => Write(LogLevel.Warn, line);

    internal static void InfoOnce(string line)
    {
        lock (Once)
            if (!Once.Add(line)) return;
        Info(line);
    }

    internal static void WarnOnce(string line)
    {
        lock (Once)
            if (!Once.Add(line)) return;
        Warn(line);
    }

    private static void Write(LogLevel level, string line)
    {
        try
        {
            Backend.Current.Log(0, level, line);
        }
        catch
        {
            // a log that cannot be written changes nothing
        }
    }
}
