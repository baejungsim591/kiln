// SPDX-License-Identifier: MIT
// The sidecar server and client cores (SidecarServerCore, SidecarClientCore) on fake hosts and fake frames: who gets
// frames (never a vanilla peer, an unbound fake or a peer without the extension), UPDATE/CLEAR per peer and generation,
// the budget, DEFS changes, RESYNC, late registration from the state map, the hosted world's own client; on the client:
// stale generations, a value that waits for its create and then asks again, DEFS changes, destroys, CLEAR.
using System.Reflection;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace ReplicationTests;

[StructLayout(LayoutKind.Sequential, Pack = 1)]
public struct FakeFuel : IGameComponent<FakeFuel>
{
    public int Units;
    public static uint Hash => 0x1234;
    public static string Name => "FakeFuel";
    public static string QualifiedName => "keen::ecs::FakeFuel";
    public static int Size => 4;
    public static ulong Layout => 1;
}

[CollectionDefinition("sidecars", DisableParallelization = true)]
public sealed class SidecarCollection;

[Collection("sidecars")]
public sealed class SidecarTests : IDisposable
{
    private static int _n;
    private readonly string _name = $"test:water{Interlocked.Increment(ref _n)}";
    private readonly List<IDisposable> _dispose = [];

    public SidecarTests() => Sidecars.TestCaps = ReplNetNative.CapTrack;

    public void Dispose()
    {
        foreach (var d in _dispose) d.Dispose();
        Sidecars.TestCaps = null;
    }

    private sealed class Host : ISidecarHost
    {
        public readonly HashSet<uint> WithFuel = [];
        public readonly Dictionary<uint, (uint, uint)[]> Maps = new();
        public readonly List<(uint Peer, ushort Msg, byte[] Body)> Sent = [];  // attempts, including refused sends
        public readonly HashSet<ushort> Refused = [];
        public readonly Dictionary<uint, NetPeer> Net = new();
        public readonly List<string> Lines = [];
        public readonly Queue<Action> ClientPosts = [];
        public bool AutoPost = true;
        public int Posted, HasCalls;
        public bool Has(uint entity, string component)
        {
            HasCalls++;
            return component == FakeFuel.Name && WithFuel.Contains(entity);
        }
        public (uint Entity, uint CreateTick)[]? PeerEntities(uint peer) => Maps.TryGetValue(peer, out var m) ? m : null;
        public IReadOnlyCollection<uint>? Find(string component) => WithFuel;
        public bool Send(SidecarPeer peer, ushort message, byte[] body)
        {
            Sent.Add((peer.Id, message, body));
            return !Refused.Contains(message);
        }
        public PeerFacts Resolve(uint peer, byte flags) => PeerFacts.Of(peer, flags, Net);
        public void PostToClient(Action work)
        {
            Posted++;
            if (AutoPost) work();
            else ClientPosts.Enqueue(work);
        }
        public int MaxMessageBytes => 256 * 1024;
        public void Log(LogLevel level, string line) => Lines.Add(line);
        public List<(uint Peer, ushort Msg, byte[] Body)> Of(uint peer, ushort msg) => Sent.Where(s => s.Peer == peer && s.Msg == msg).ToList();
    }

    private static NetPeer Peer(uint id, NetPeerState state, string? ext, bool channel = true)
    {
        var p = (NetPeer)Activator.CreateInstance(typeof(NetPeer), BindingFlags.NonPublic | BindingFlags.Instance, null, [id], null)!;
        typeof(NetPeer).GetProperty(nameof(NetPeer.State))!.SetValue(p, state);
        var props = new Dictionary<string, string>();
        if (ext is not null) props["repl.ext"] = ext;
        typeof(NetPeer).GetProperty(nameof(NetPeer.Properties))!.SetValue(p, props);
        if (channel) ((Dictionary<string, ushort>)typeof(NetPeer).GetField("Channels", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(p)!)["kiln:repl"] = 7;
        return p;
    }

    private static ReplNetNative.TrackEvent Ev(uint peer, byte kind, uint entity, uint tick, byte machine = 3, byte flags = 0) =>
        new() { Peer = peer, Kind = kind, Entity = entity, Tick = tick, Machine = machine, PeerFlags = flags };

    private ReplicatedExtension<Water> Register(Func<uint, Water?> value)
    {
        var ext = Replication.Extension<Water>(_name, 1);
        _dispose.Add(ext);
        _dispose.Add(ext.On<FakeFuel>((EntityId e, ref Water v) =>
        {
            if (value(e.Value) is not { } w) return false;
            v = w;
            return true;
        }));
        return ext;
    }

    private string Advert(ReplicatedExtension ext) => ExtensionAdvert.Format(ext.Name, ext.Version, ext.Size, ext.LayoutHash);

    private static List<SidecarWire.Value> Updates(Host h, uint peer, Func<ushort, int> size)
    {
        var all = new List<SidecarWire.Value>();
        foreach (var (_, _, body) in h.Of(peer, SidecarWire.Update))
        {
            var r = new NetReader(body);
            all.AddRange(SidecarWire.ReadUpdate(ref r, size).Items);
        }
        return all;
    }

    private static List<SidecarWire.Key> Clears(Host h, uint peer)
    {
        var all = new List<SidecarWire.Key>();
        foreach (var (_, _, body) in h.Of(peer, SidecarWire.Clear))
        {
            var r = new NetReader(body);
            all.AddRange(SidecarWire.ReadClear(ref r).Keys);
        }
        return all;
    }

    private static uint Units(SidecarWire.Value v) => MemoryMarshal.Read<Water>(v.Bytes.Span).Charges;

    [Fact]
    public void Only_peers_with_the_extension_get_frames_and_values_follow_the_provider()
    {
        var charges = new Dictionary<uint, uint> { [5000] = 2000 };
        var ext = Register(e => charges.TryGetValue(e, out var c) && c > 1023 ? new Water { Charges = c * 64, Max = 128000 } : null);
        var h = new Host();
        h.WithFuel.Add(5000);
        const uint with = 0x0001_0003, without = 0x0002_0004, vanilla = 0x0003_0005, fake = 0x8000_0006;
        h.Net[with] = Peer(with, NetPeerState.Ready, Advert(ext));
        h.Net[without] = Peer(without, NetPeerState.Ready, null);
        h.Net[vanilla] = Peer(vanilla, NetPeerState.Vanilla, Advert(ext), channel: false);
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(with, ReplNetNative.TrackCreated, 5000, 100), Ev(without, ReplNetNative.TrackCreated, 5000, 101, 4),
            Ev(vanilla, ReplNetNative.TrackCreated, 5000, 102, 5), Ev(fake, ReplNetNative.TrackCreated, 5000, 103, 6, ReplNative.PeerFake)]);
        core.Step(10, 1);
        Assert.Single(h.Of(with, SidecarWire.Defs));
        var u = Updates(h, with, id => id == ext.Id ? 8 : -1);
        Assert.Equal((5000u, 100u, ext.Id, 128000u), (u[0].Entity, u[0].CreateTick, u[0].ExtId, Units(u[0])));
        Assert.Empty(h.Sent.Where(s => s.Peer != with));  // no frame at all to the others, not even DEFS
        Assert.True(core.PeerStates[with].FramesSent >= 2 && core.PeerStates[without].FramesSent == 0 && core.PeerStates[vanilla].FramesSent == 0);
        Assert.Contains(h.Lines, l => l == $"repl: peer 0x{with:x} has {ext}");

        // the same value: nothing new; a new value: an UPDATE; at 1,023 charges or less: a CLEAR
        h.Sent.Clear();
        core.Step(10.1, 2);
        Assert.Empty(h.Sent);
        charges[5000] = 1500;
        core.Step(10.2, 3);
        Assert.Equal(96000u, Units(Assert.Single(Updates(h, with, id => 8))));
        charges[5000] = 1023;
        core.Step(10.3, 4);
        Assert.Equal(new SidecarWire.Key(5000, 100, ext.Id), Assert.Single(Clears(h, with)));
        core.Step(10.4, 5);
        Assert.Single(Clears(h, with));  // said once
    }

    [Fact]
    public void Destroys_and_leaves_clear_and_a_new_generation_is_sent_again()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([1, 2, 3]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 1, 10), Ev(p, ReplNetNative.TrackCreated, 2, 11), Ev(p, ReplNetNative.TrackCreated, 3, 12)]);
        core.Step(1, 1);
        Assert.Equal(3, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 1, 20), Ev(p, ReplNetNative.TrackLeft, 2, 20), Ev(p, ReplNetNative.TrackCreated, 3, 21)]);
        core.Step(2, 2);
        Assert.Equal([new SidecarWire.Key(1, 10, ext.Id), new SidecarWire.Key(2, 11, ext.Id)], Clears(h, p).OrderBy(k => k.Entity).ToList());
        var again = Assert.Single(Updates(h, p, _ => 8));
        Assert.Equal((3u, 21u), (again.Entity, again.CreateTick));  // the id's new generation gets its value under its tick
    }

    [Fact]
    public void The_budget_holds_values_back_and_the_newest_one_goes()
    {
        var value = 1u;
        var ext = Register(_ => new Water { Charges = value, Max = 0 });
        var h = new Host();
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h) { Budget = 1024 };
        var events = new List<ReplNetNative.TrackEvent>();
        for (uint e = 1; e <= 200; e++)
        {
            h.WithFuel.Add(e);
            events.Add(Ev(p, ReplNetNative.TrackCreated, e, 5));
        }
        core.OnEvents(events.ToArray());
        core.Step(0, 1);
        var first = Updates(h, p, _ => 8).Count;
        Assert.Equal(1024 / 18, first);  // 18 bytes an item: 56 of 200 within the first second's 1,024 bytes
        h.Sent.Clear();
        value = 2;  // what waits is sent with its newest value
        core.Step(0.5, 2);
        var half = Updates(h, p, _ => 8);
        Assert.InRange(half.Count, 27, 29);
        Assert.All(half, v => Assert.Equal(2u, Units(v)));
        core.Step(1.5, 3);
        core.Step(2.5, 4);
        core.Step(3.5, 5);
        core.Step(4.5, 6);
        Assert.Equal(200, core.PeerStates[p].Sent.Count);
        Assert.Empty(core.PeerStates[p].Queue);
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Refused_data_sends_still_raise_Changed_and_are_not_retried(bool clear)
    {
        Water? value = new Water { Charges = 5, Max = 6 };
        var ext = Register(_ => value);
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var h = new Host();
        h.WithFuel.Add(4);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 4, 10)]);
        core.Step(1, 1);
        Assert.Equal(2L, core.PeerStates[p].FramesSent);
        h.Sent.Clear();
        changed.Clear();

        value = clear ? null : new Water { Charges = 7, Max = 8 };
        var message = clear ? SidecarWire.Clear : SidecarWire.Update;
        h.Refused.Add(message);
        var tokens = core.PeerStates[p].Tokens;
        core.Step(1, 2);  // no elapsed time: measure the charge without a refill
        Assert.Equal(tokens - (clear ? SidecarWire.ClearItemBytes : SidecarWire.UpdateItemBytes(8)), core.PeerStates[p].Tokens);
        Assert.Equal(message, Assert.Single(h.Sent).Msg);
        if (clear) Assert.Equal(new SidecarWire.Key(4, 10, ext.Id), Assert.Single(Clears(h, p)));
        else Assert.Equal(7u, Units(Assert.Single(Updates(h, p, _ => 8))));
        var c = Assert.Single(changed);
        Assert.Equal((4u, 10u), (c.Entity.Value, c.CreateTick));
        Assert.Equal(value, c.Value);
        Assert.Same(h.Net[p], c.Peer);
        Assert.Equal(2L, core.PeerStates[p].FramesSent);  // refused attempts do not count as frames
        Assert.Empty(core.PeerStates[p].Queue);
        if (clear) Assert.Empty(core.PeerStates[p].Sent);
        else Assert.Equal(7u, MemoryMarshal.Read<Water>(core.PeerStates[p].Sent[(4, ext.Id)]).Charges);

        h.Sent.Clear();
        core.Step(1.2, 3);
        h.Refused.Clear();
        core.Step(1.3, 4);  // transport recovery alone does not resend either kind of refused data
        Assert.Empty(h.Sent);
        Assert.Single(changed);
    }

    [Fact]
    public void Refused_DEFS_retry_and_hold_data_and_Changed_until_accepted()
    {
        var charges = 5u;
        var ext = Register(_ => new Water { Charges = charges, Max = 10 });
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var h = new Host();
        h.Refused.Add(SidecarWire.Defs);
        h.WithFuel.Add(4);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 4, 10)]);
        core.Step(1, 1);
        Assert.Equal(SidecarWire.Defs, Assert.Single(h.Sent).Msg);
        Assert.Empty(changed);
        Assert.Equal(0L, core.PeerStates[p].FramesSent);
        Assert.True(ext.TryGet(new EntityId(4), out var v));
        Assert.Equal(5u, v.Charges);  // provider publication is not blocked by DEFS refusal

        h.Sent.Clear();
        core.Step(1.1, 2);
        Assert.Equal(SidecarWire.Defs, Assert.Single(h.Sent).Msg);
        Assert.Empty(changed);
        Assert.Equal(0L, core.PeerStates[p].FramesSent);

        h.Sent.Clear();
        h.Refused.Clear();
        charges = 9;
        core.Step(1.2, 3);
        Assert.Equal([SidecarWire.Defs, SidecarWire.Update], h.Sent.Select(s => s.Msg).ToArray());
        var update = Assert.Single(Updates(h, p, _ => 8));
        Assert.Equal((4u, 10u, 9u), (update.Entity, update.CreateTick, Units(update)));
        var c = Assert.Single(changed);
        Assert.Same(h.Net[p], c.Peer);
        Assert.Equal(9u, c.Value!.Value.Charges);
        Assert.Equal(2L, core.PeerStates[p].FramesSent);
    }

    [Fact]
    public void A_definition_change_sends_DEFS_and_every_value_again()
    {
        var ext = Register(e => new Water { Charges = 7, Max = 7 });
        var h = new Host();
        h.WithFuel.Add(9);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 9, 40)]);
        core.Step(1, 1);
        h.Sent.Clear();
        using var other = Replication.Extension<WithUShort>(_name + ".b", 1);  // a hot reload elsewhere: the ids' table changes
        core.Step(1.1, 2);
        var defs = h.Of(p, SidecarWire.Defs);
        Assert.Single(defs);
        var r = new NetReader(defs[0].Body);
        Assert.Contains(SidecarWire.ReadDefs(ref r), d => d.Name == _name + ".b");
        Assert.Single(Updates(h, p, _ => 8));  // the value again, after the new DEFS
        Assert.True(h.Sent.FindIndex(s => s.Msg == SidecarWire.Defs) < h.Sent.FindIndex(s => s.Msg == SidecarWire.Update));
    }

    [Fact]
    public void Resync_sends_again_once_a_second_and_late_tracking_reads_the_state_map()
    {
        var ext = Register(e => new Water { Charges = e, Max = 0 });
        var h = new Host();
        h.WithFuel.UnionWith([70, 71]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 0), (71, 33)];  // 70 was created before the tracking began: createTick 0
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        var u = Updates(h, p, _ => 8).OrderBy(v => v.Entity).ToList();
        Assert.Equal([(70u, 0u), (71u, 33u)], u.Select(v => (v.Entity, v.CreateTick)).ToList());
        h.Sent.Clear();
        Assert.True(core.OnResync(p, [new SidecarWire.ResyncItem(71, 33)], 2));
        Assert.False(core.OnResync(p, [new SidecarWire.ResyncItem(70, 0)], 2.5));  // at most one a second
        core.Step(2.6, 2);
        Assert.Equal(71u, Assert.Single(Updates(h, p, _ => 8)).Entity);
        // a gap: the map is read again; what is no longer in it is cleared
        h.Sent.Clear();
        h.Maps[p] = [(71, 33)];
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(3, 3);
        Assert.Equal(new SidecarWire.Key(70, 0, ext.Id), Assert.Single(Clears(h, p)));
        // the peer goes: its state with it
        core.OnEvents([Ev(p, ReplNetNative.TrackPeerGone, 0, 0)]);
        Assert.False(core.PeerStates.ContainsKey(p));
    }

    [Fact]
    public void A_gap_that_hides_a_destroy_and_recreate_sends_every_value_again_under_createTick_0()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([70, 71, 72]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 40), (71, 41), (72, 0)];
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        Assert.Equal(3, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        // the gap hid 70's destroy and create: the replacement map has the same key under a new generation (or, when the
        // dropped records hid it, under the old one), and the provider still gives the same bytes. Which ids came back is
        // not known, so no generation is: each value goes again, the tick is 0, the client applies it to the one it has.
        h.Maps[p] = [(70, 55), (71, 41), (72, 0)];
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        var again = Updates(h, p, _ => 8).OrderBy(v => v.Entity).ToList();
        Assert.Equal([(70u, 0u, 70u), (71u, 0u, 71u), (72u, 0u, 72u)], again.Select(v => (v.Entity, v.CreateTick, Units(v))).ToList());
        Assert.Empty(Clears(h, p));
        Assert.All(core.PeerStates[p].Tracked.Values, ct => Assert.Equal(0u, ct));
        h.Sent.Clear();
        core.Step(3, 3);
        Assert.Empty(h.Sent);  // and once only
    }

    [Fact]
    public void A_destroy_or_leave_and_a_create_in_one_batch_sends_the_new_generation_its_value()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([90, 91]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 90, 10), Ev(p, ReplNetNative.TrackCreated, 91, 11)]);
        core.Step(1, 1);
        Assert.Equal(2, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        // both are gone and back before the step: the CLEARs have not gone out, and the provider gives the same bytes
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 90, 20), Ev(p, ReplNetNative.TrackCreated, 90, 21),
            Ev(p, ReplNetNative.TrackLeft, 91, 20), Ev(p, ReplNetNative.TrackCreated, 91, 22)]);
        core.Step(2, 2);
        Assert.Equal([(90u, 21u), (91u, 22u)], Updates(h, p, _ => 8).OrderBy(v => v.Entity).Select(v => (v.Entity, v.CreateTick)).ToList());
        Assert.Empty(Clears(h, p));  // the client dropped the old generations when it destroyed or created them
    }

    [Fact]
    public void A_gap_recreate_makes_the_component_test_again()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });  // would give a value whatever the entity has
        var h = new Host();
        h.WithFuel.Add(80);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(80, 40)];
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        Assert.Single(Updates(h, p, _ => 8));
        h.Sent.Clear();
        h.WithFuel.Remove(80);  // the new generation of 80 has no FakeFuel: the cached test says otherwise until it is made again
        h.Maps[p] = [(80, 60)];
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.Empty(h.Of(p, SidecarWire.Update));
        Assert.Empty(core.PeerStates[p].Sent);
    }

    [Fact]
    public void A_gap_that_hides_only_the_create_after_a_destroy_sends_the_new_generation_its_value()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });  // would give a value whatever the entity has
        var h = new Host();
        h.WithFuel.UnionWith([60, 61]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 60, 10), Ev(p, ReplNetNative.TrackCreated, 61, 11)]);
        core.Step(1, 1);
        Assert.Equal(2, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        // the destroys came (their CLEARs wait for the step), the creates were in the records the gap dropped: the map has
        // both under createTick 0 (the destroy took them out of the tracking's generations). 61's new generation has no FakeFuel.
        h.WithFuel.Remove(61);
        h.Maps[p] = [(60, 0), (61, 0)];
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 60, 20), Ev(p, ReplNetNative.TrackDestroyed, 61, 20), Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        var again = Assert.Single(Updates(h, p, _ => 8));  // the client dropped both on the destroy: 60 gets its value back
        Assert.Equal((60u, 0u, 60u), (again.Entity, again.CreateTick, Units(again)));
        // 61's component test was made again: no value. Its destroy's CLEAR still goes (under 0, as nothing is trusted after
        // a gap): the server cannot tell this from an id that kept its value through the gap; on this client it drops nothing.
        Assert.Equal([new SidecarWire.Key(61, 0, ext.Id)], Clears(h, p));
        Assert.Equal([(60u, ext.Id)], core.PeerStates[p].Sent.Keys.ToList());
        h.Sent.Clear();
        core.Step(3, 3);
        Assert.Empty(h.Sent);  // and once only
    }

    // A Kiln client of the peer, as it reads what the server sent it: the DEFS (once, from the first step) and then every
    // UPDATE and CLEAR since, in the order of the wire.
    private static SidecarClientCore ClientOf(Host h, uint peer, bool tracking)
    {
        var client = new SidecarClientCore { Tracking = tracking };
        var defs = new NetReader(Assert.Single(h.Of(peer, SidecarWire.Defs)).Body);
        client.OnDefs(SidecarWire.ReadDefs(ref defs));
        return client;
    }

    private static void Deliver(Host h, uint peer, SidecarClientCore client, double now)
    {
        client.OnUpdate(Updates(h, peer, _ => 8), now);
        client.OnClear(Clears(h, peer));
        h.Sent.Clear();
    }

    private static (uint Ct, uint Charges)? Held(SidecarClientCore client, ushort ext, uint entity) =>
        client.Get(ext, entity) is { } v ? (v.Ct, MemoryMarshal.Read<Water>(v.Value).Charges) : null;

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_gap_that_hides_a_destroy_and_create_the_native_map_does_not_show_gives_the_client_its_value_back(bool settled)
    {
        var charges = 100u;
        var ext = Register(e => new Water { Charges = charges, Max = 1 });
        var h = new Host();
        h.WithFuel.Add(70);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 10)];
        var core = new SidecarServerCore(h, settled);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        var client = ClientOf(h, p, tracking: true);
        client.OnTrack(ReplNetNative.TrackCreated, 70, 10);
        Deliver(h, p, client, 1);
        Assert.Equal<(uint, uint)?>((10u, 100u), Held(client, ext.Id, 70));
        // A full ring dropped the records that held 70's destroy and its create. The client's own receive track saw both
        // (generation 55; the old value went with the destroy). The server's core saw neither, and native's map still says 10.
        client.OnTrack(ReplNetNative.TrackDestroyed, 70, 0);
        client.OnTrack(ReplNetNative.TrackCreated, 70, 55);
        Assert.Null(Held(client, ext.Id, 70));
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Deliver(h, p, client, 2);
        Assert.Equal<(uint, uint)?>((55u, 100u), Held(client, ext.Id, 70));  // back, under the generation the client has
        // and what changes later goes on arriving
        charges = 150;
        core.Step(3, 3);
        Deliver(h, p, client, 3);
        Assert.Equal<(uint, uint)?>((55u, 150u), Held(client, ext.Id, 70));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_value_that_changes_after_a_gap_carries_createTick_0_so_a_client_with_a_newer_generation_keeps_it(bool settled)
    {
        var charges = 100u;
        var ext = Register(e => new Water { Charges = charges, Max = 1 });
        var h = new Host();
        h.WithFuel.Add(70);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 10)];
        var core = new SidecarServerCore(h, settled);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        var client = ClientOf(h, p, tracking: true);
        client.OnTrack(ReplNetNative.TrackCreated, 70, 10);
        Deliver(h, p, client, 1);
        client.OnTrack(ReplNetNative.TrackDestroyed, 70, 0);  // the destroy and create the full ring hid from the server
        client.OnTrack(ReplNetNative.TrackCreated, 70, 55);
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        charges = 150;  // the value moves in the same step: it must reach the client whatever the map says
        core.Step(2, 2);
        var sent = Updates(h, p, _ => 8);
        Deliver(h, p, client, 2);
        Assert.Equal<(uint, uint)?>((55u, 150u), Held(client, ext.Id, 70));  // with the old tick it is dropped as stale
        Assert.Equal(0u, Assert.Single(sent).CreateTick);
    }

    [Fact]
    public void After_a_gap_a_create_event_names_the_generation_again_and_a_destroy_clears_under_it()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([70, 71]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 10), (71, 11)];
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.All(core.PeerStates[p].Tracked.Values, ct => Assert.Equal(0u, ct));  // unknown after the gap
        h.Sent.Clear();
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 70, 30), Ev(p, ReplNetNative.TrackCreated, 70, 31)]);
        core.Step(3, 3);
        var again = Assert.Single(Updates(h, p, _ => 8));  // a real create: the value goes under its tick
        Assert.Equal((70u, 31u), (again.Entity, again.CreateTick));
        Assert.Equal((31u, 0u), (core.PeerStates[p].Tracked[70], core.PeerStates[p].Tracked[71]));
        h.Sent.Clear();
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 70, 40), Ev(p, ReplNetNative.TrackDestroyed, 71, 40)]);
        core.Step(4, 4);
        Assert.Equal([new SidecarWire.Key(70, 31, ext.Id), new SidecarWire.Key(71, 0, ext.Id)],
            Clears(h, p).OrderBy(k => k.Entity).ToList());
    }

    [Fact]
    public void A_gap_costs_one_resend_of_each_tracked_value_to_that_peer_and_nothing_to_the_others()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        const int n = 300;
        var ids = Enumerable.Range(1000, n).Select(i => (uint)i).ToArray();
        h.WithFuel.UnionWith(ids);
        const uint a = 0x0001_0003, b = 0x0002_0004;
        h.Net[a] = Peer(a, NetPeerState.Ready, Advert(ext));
        h.Net[b] = Peer(b, NetPeerState.Ready, Advert(ext));
        h.Maps[a] = h.Maps[b] = ids.Select(i => (i, 100 + i % 7)).ToArray();
        var core = new SidecarServerCore(h);
        core.Seen(a, 3, 0);
        core.Seen(b, 4, 0);
        core.Step(1, 1);
        Assert.Equal((n, n), (Updates(h, a, _ => 8).Count, Updates(h, b, _ => 8).Count));  // the join: one item each
        var joinBytes = h.Of(a, SidecarWire.Update).Sum(s => s.Body.Length);
        Assert.Equal(SidecarWire.Header + n * SidecarWire.UpdateItemBytes(8), joinBytes);
        for (var gap = 1; gap <= 2; gap++)  // every gap costs the same again
        {
            h.Sent.Clear();
            core.OnEvents([Ev(a, ReplNetNative.TrackGap, 0, 0)]);
            core.Step(1 + gap, (uint)(1 + gap));
            var resent = Updates(h, a, _ => 8);
            Assert.Equal(n, resent.Count);  // each tracked value (of each extension the peer has) once, no CLEAR
            Assert.All(resent, v => Assert.Equal(0u, v.CreateTick));
            Assert.Single(h.Of(a, SidecarWire.Update));  // in one message of the same size as the join's
            Assert.Equal(joinBytes, h.Of(a, SidecarWire.Update).Sum(s => s.Body.Length));
            Assert.Empty(Clears(h, a));
            Assert.DoesNotContain(h.Sent, s => s.Peer == b);  // the other peer is not touched
            h.Sent.Clear();
            core.Step(1.5 + gap, (uint)(1 + gap));
            Assert.Empty(h.Sent);  // and once only
        }
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_value_that_goes_in_the_step_of_a_gap_still_gets_its_CLEAR_under_createTick_0(bool settled)
    {
        var gone = new HashSet<uint>();
        var ext = Register(e => gone.Contains(e) ? null : new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([70, 71]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 10), (71, 11)];
        var core = new SidecarServerCore(h, settled);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        var client = ClientOf(h, p, tracking: true);
        client.OnTrack(ReplNetNative.TrackCreated, 70, 10);
        client.OnTrack(ReplNetNative.TrackCreated, 71, 11);
        Deliver(h, p, client, 1);
        Assert.NotNull(Held(client, ext.Id, 71));
        // nothing came back inside the gap: the client still holds 71's value under the generation it has, and the provider
        // stops giving one in the same step. The resend must not forget that the client has it.
        gone.Add(71);
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.Equal([new SidecarWire.Key(71, 0, ext.Id)], Clears(h, p));
        Deliver(h, p, client, 2);
        Assert.Null(Held(client, ext.Id, 71));
        Assert.Equal<(uint, uint)?>((10u, 70u), Held(client, ext.Id, 70));
        core.Step(3, 3);
        Assert.Empty(h.Sent);  // and once only
    }

    [Fact]
    public void A_CLEAR_that_waits_for_the_budget_when_a_gap_comes_still_goes_out()
    {
        var gone = new HashSet<uint>();
        var ext = Register(e => gone.Contains(e) ? null : new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([70, 71]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(70, 10), (71, 11)];
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        Assert.Equal(2, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        core.Budget = 0;  // nothing fits: 71's CLEAR waits in the queue
        gone.Add(71);
        core.Step(2, 2);
        Assert.Empty(h.Sent);
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(3, 3);
        Assert.Empty(h.Sent);
        core.Budget = SidecarServerCore.DefaultBudget;
        core.Step(4, 4);
        Assert.Equal([new SidecarWire.Key(71, 0, ext.Id)], Clears(h, p));
        Assert.Equal([(70u, 0u)], Updates(h, p, _ => 8).Select(v => (v.Entity, v.CreateTick)).ToList());
    }

    [Fact]
    public void A_gap_of_the_hosted_worlds_own_client_resends_nothing()
    {
        // it reads the server's values directly and drops nothing as stale: a gap cannot lose it a value, so it keeps its
        // generations and gets no Changed again
        var ext = Register(e => new Water { Charges = 42, Max = 43 });
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var h = new Host();
        h.WithFuel.Add(8);
        const uint local = 0x0001_0000;
        h.Maps[local] = [(8, 50)];
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(local, ReplNetNative.TrackCreated, 8, 50, 0, ReplNative.PeerLocal)]);
        core.Step(1, 1);
        Assert.Single(changed);
        core.OnEvents([Ev(local, ReplNetNative.TrackGap, 0, 0, 0, ReplNative.PeerLocal)]);
        core.Step(2, 2);
        Assert.Single(changed);
        Assert.Equal(50u, core.PeerStates[local].Tracked[8]);
        Assert.False(core.PeerStates[local].Reseed);
        Assert.Empty(h.Sent);
    }

    private static bool Stale(Host h) => h.Lines.Any(l => l.Contains("stale component test", StringComparison.Ordinal));

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_destroy_drops_the_cached_component_test_so_the_safety_net_finds_nothing_stale(bool settled)
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([1, 2, 3]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h, settled);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 1, 10), Ev(p, ReplNetNative.TrackCreated, 2, 11), Ev(p, ReplNetNative.TrackCreated, 3, 12)]);
        core.Step(1, 1);
        Assert.Equal(3, Updates(h, p, _ => 8).Count);
        // 1 is destroyed (the game no longer has it), 2 only leaves the view (it still has its FakeFuel), 3 stays
        h.WithFuel.Remove(1);
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 1, 20), Ev(p, ReplNetNative.TrackLeft, 2, 20)]);
        core.Step(2, 2);
        Assert.Equal(2, Clears(h, p).Count);
        core.Step(7, 3);  // five seconds on: the safety net runs against World.Find
        Assert.False(Stale(h), string.Join("\n", h.Lines));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_reseed_that_loses_an_entity_drops_its_cached_component_test(bool settled)
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([20, 21]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(20, 40), (21, 41)];
        var core = new SidecarServerCore(h, settled);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        Assert.Equal(2, Updates(h, p, _ => 8).Count);
        // a gap hid 20's destroy: the replacement map no longer has it, and the game has no such entity
        h.WithFuel.Remove(20);
        h.Maps[p] = [(21, 41)];
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.Equal([new SidecarWire.Key(20, 40, ext.Id)], Clears(h, p));
        core.Step(7, 3);
        Assert.False(Stale(h), string.Join("\n", h.Lines));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void A_reseed_that_loses_an_entity_another_peer_still_tracks_keeps_its_cached_component_test(bool settled)
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.Add(60);
        const uint a = 0x0001_0003, b = 0x0002_0004;
        h.Net[a] = Peer(a, NetPeerState.Ready, Advert(ext));
        h.Net[b] = Peer(b, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h, settled);
        core.OnEvents([Ev(a, ReplNetNative.TrackCreated, 60, 10), Ev(b, ReplNetNative.TrackCreated, 60, 10, 4)]);
        core.Step(1, 1);
        var tests = h.HasCalls;
        Assert.Equal(1, tests);
        // a gap on a: its new map no longer has 60 (it left a's view), b still sees the live entity
        h.Maps[a] = [];
        core.OnEvents([Ev(a, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.Single(Clears(h, a));
        Assert.Equal(tests, h.HasCalls);
        core.Step(7, 3);
        Assert.False(Stale(h), string.Join("\n", h.Lines));
        Assert.Equal(tests, h.HasCalls);
    }

    [Fact]
    public void The_cached_component_test_stays_while_another_peer_still_tracks_the_entity()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.Add(30);
        const uint a = 0x0001_0003, b = 0x0002_0004;
        h.Net[a] = Peer(a, NetPeerState.Ready, Advert(ext));
        h.Net[b] = Peer(b, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(a, ReplNetNative.TrackCreated, 30, 10), Ev(b, ReplNetNative.TrackCreated, 30, 10, 4)]);
        core.Step(1, 1);
        var tests = h.HasCalls;
        Assert.Equal(1, tests);  // one component test for both peers
        core.OnEvents([Ev(a, ReplNetNative.TrackLeft, 30, 20)]);  // it left a's view only: the entity lives, b still has it
        core.Step(2, 2);
        Assert.Equal(tests, h.HasCalls);
        h.WithFuel.Remove(30);
        core.OnEvents([Ev(b, ReplNetNative.TrackDestroyed, 30, 21, 4)]);  // now nobody has it
        core.Step(7, 3);
        Assert.False(Stale(h), string.Join("\n", h.Lines));
        Assert.Single(Clears(h, b));
    }

    [Fact]
    public void A_peer_that_goes_leaves_no_cached_component_test_for_entities_nobody_tracks()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([50, 51]);
        const uint a = 0x0001_0003, b = 0x0002_0004;
        h.Net[a] = Peer(a, NetPeerState.Ready, Advert(ext));
        h.Net[b] = Peer(b, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(a, ReplNetNative.TrackCreated, 50, 10), Ev(a, ReplNetNative.TrackCreated, 51, 11),
            Ev(b, ReplNetNative.TrackCreated, 51, 11, 4)]);
        core.Step(1, 1);
        var tests = h.HasCalls;
        core.OnEvents([Ev(a, ReplNetNative.TrackPeerGone, 0, 0)]);  // 50 has nobody now, 51 still has b
        h.WithFuel.Remove(50);  // destroyed with no peer to see it: no event ever reaches the core
        core.Step(7, 2);
        Assert.False(Stale(h), string.Join("\n", h.Lines));
        Assert.Equal(tests, h.HasCalls);  // b's 51 kept its cached test
        Assert.Equal([51u], core.PeerStates[b].Tracked.Keys.ToList());
    }

    [Fact]
    public void A_destroyed_id_back_as_an_entity_without_the_component_is_never_sent_a_value()
    {
        var ext = Register(e => new Water { Charges = e, Max = 1 });
        var h = new Host();
        h.WithFuel.Add(40);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 40, 10)]);
        core.Step(1, 1);
        Assert.Single(Updates(h, p, _ => 8));
        h.Sent.Clear();
        h.WithFuel.Remove(40);
        core.OnEvents([Ev(p, ReplNetNative.TrackDestroyed, 40, 20)]);
        core.Step(2, 2);
        Assert.Single(Clears(h, p));
        h.Sent.Clear();
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 40, 21)]);  // the id again, now an entity without FakeFuel
        core.Step(3, 3);
        core.Step(8, 4);
        Assert.Empty(h.Of(p, SidecarWire.Update));
        Assert.Empty(core.PeerStates[p].Sent);
        Assert.False(Stale(h), string.Join("\n", h.Lines));
    }

    [Fact]
    public void Gaps_in_a_row_wait_for_a_readable_map_then_send_everything_again_once_per_gap()
    {
        var charges = new Dictionary<uint, uint> { [1] = 100, [2] = 200, [3] = 300 };
        var ext = Register(e => new Water { Charges = charges[e], Max = 1 });
        var h = new Host();
        h.WithFuel.UnionWith([1, 2, 3]);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        h.Maps[p] = [(1, 10), (2, 20), (3, 30)];
        var core = new SidecarServerCore(h);
        core.Seen(p, 3, 0);
        core.Step(1, 1);
        Assert.Equal(3, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        // two gaps and an unreadable map: nothing is read, nothing is sent, the reseed waits (and still follows a gap)
        h.Maps.Remove(p);
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0), Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(2, 2);
        Assert.Empty(h.Sent);
        Assert.True(core.PeerStates[p].Reseed);
        // readable again: 1 came back under a new generation with other bytes, 2 is the same, the tracking no longer names
        // 3's generation. Nothing is trusted: all three go, under createTick 0, with the bytes they have now.
        charges[1] = 150;
        h.Maps[p] = [(1, 15), (2, 20), (3, 0)];
        core.Step(3, 3);
        var again = Updates(h, p, _ => 8).OrderBy(v => v.Entity).ToList();
        Assert.Equal([(1u, 0u, 150u), (2u, 0u, 200u), (3u, 0u, 300u)], again.Select(v => (v.Entity, v.CreateTick, Units(v))).ToList());
        Assert.Empty(Clears(h, p));
        Assert.False(core.PeerStates[p].Reseed);
        Assert.All(core.PeerStates[p].Tracked.Values, ct => Assert.Equal(0u, ct));
        // no gap, no resend
        h.Sent.Clear();
        core.Step(4, 4);
        Assert.Empty(h.Sent);
        // another gap over the same map: the same cost again
        core.OnEvents([Ev(p, ReplNetNative.TrackGap, 0, 0)]);
        core.Step(5, 5);
        Assert.Equal(3, Updates(h, p, _ => 8).Count);
        h.Sent.Clear();
        core.Step(6, 6);
        Assert.Empty(h.Sent);
    }

    [Fact]
    public void An_announcement_moves_a_peer_in_and_out()
    {
        var ext = Register(_ => new Water { Charges = 1, Max = 2 });
        var h = new Host();
        h.WithFuel.Add(5);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, null);
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 5, 9)]);
        core.Step(1, 1);
        Assert.Empty(h.Sent);
        ExtensionAdvert.Announce(p, Advert(ext));  // a hot load on the client
        try
        {
            core.Step(2, 2);
            Assert.Single(h.Of(p, SidecarWire.Defs));
            Assert.Single(Updates(h, p, _ => 8));
            ExtensionAdvert.Announce(p, "");  // and unloaded again
            core.Step(3, 3);
            Assert.Contains(h.Lines, l => l == $"repl: peer 0x{p:x} lost {ext}");
            Assert.Empty(core.PeerStates[p].Sent);
        }
        finally
        {
            ExtensionAdvert.Forget(p);
        }
    }

    [Fact]
    public void The_hosted_worlds_own_client_gets_no_frame_but_its_values_and_Changed()
    {
        var ext = Register(e => new Water { Charges = 42, Max = 43 });
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var h = new Host();
        h.WithFuel.Add(8);
        const uint local = 0x0001_0000;
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(local, ReplNetNative.TrackCreated, 8, 50, 0, ReplNative.PeerLocal)]);
        core.Step(1, 1);
        Assert.Empty(h.Sent);
        Assert.Equal(1, h.Posted);
        var c = Assert.Single(changed);
        Assert.Equal((8u, 50u, 42u), (c.Entity.Value, c.CreateTick, c.Value!.Value.Charges));
        Assert.Null(c.Peer);
        Assert.True(ext.TryGet(new EntityId(8), out var v) && v.Max == 43);  // the providers' view, from any thread
        Assert.False(ext.TryGet(new EntityId(9), out _));
    }

    [Fact]
    public void The_hosted_worlds_own_client_gets_its_view_before_the_controlled_Changed_post()
    {
        var ext = Register(e => new Water { Charges = 42, Max = 43 });
        var changed = new List<ReplExtensionChanged<Water>>();
        var callbackViews = new List<(bool Found, uint Charges)>();
        ext.Changed += c =>
        {
            changed.Add(c);
            var found = ext.TryGet(c.Entity, out var v);
            callbackViews.Add((found, v.Charges));
        };
        var h = new Host { AutoPost = false };
        h.WithFuel.Add(8);
        const uint local = 0x0001_0000;
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(local, ReplNetNative.TrackCreated, 8, 50, 0, ReplNative.PeerLocal)]);
        core.Step(1, 1);
        Assert.Empty(h.Sent);
        Assert.Equal(1, h.Posted);
        Assert.Single(h.ClientPosts);
        Assert.Empty(changed);
        Assert.True(ext.TryGet(new EntityId(8), out var v));
        Assert.Equal((42u, 43u), (v.Charges, v.Max));
        Assert.False(ext.TryGet(new EntityId(9), out _));

        core.Step(1.1, 2);  // an unchanged step cannot post the waiting notification a second time
        Assert.Equal(1, h.Posted);
        Assert.Single(h.ClientPosts);
        h.ClientPosts.Dequeue()();
        var c = Assert.Single(changed);
        Assert.Equal((8u, 50u, 42u), (c.Entity.Value, c.CreateTick, c.Value!.Value.Charges));
        Assert.Null(c.Peer);
        Assert.Equal((true, 42u), Assert.Single(callbackViews));
        Assert.Empty(h.ClientPosts);
        Assert.Empty(h.Sent);
    }

    [Fact]
    public void A_throwing_provider_changes_nothing()
    {
        var throwNow = false;
        var ext = Register(_ => throwNow ? throw new InvalidOperationException("boom") : new Water { Charges = 5, Max = 5 });
        var h = new Host();
        h.WithFuel.Add(4);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 4, 1)]);
        core.Step(1, 1);
        h.Sent.Clear();
        throwNow = true;
        core.Step(2, 2);
        Assert.Empty(h.Sent);  // no CLEAR: the peer keeps the value it has
        Assert.Single(core.PeerStates[p].Sent);
    }

    [Fact]
    public void A_throwing_provider_keeps_the_remote_value_but_drops_the_server_view()
    {
        var throwNow = false;
        var ext = Register(_ => throwNow ? throw new InvalidOperationException("boom") : new Water { Charges = 5, Max = 5 });
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var h = new Host();
        h.WithFuel.Add(4);
        const uint p = 0x0001_0003;
        h.Net[p] = Peer(p, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(p, ReplNetNative.TrackCreated, 4, 1)]);
        core.Step(1, 1);
        Assert.True(ext.TryGet(new EntityId(4), out var v));
        Assert.Equal(5u, v.Charges);
        var remote = new SidecarClientCore { Tracking = true };
        var defs = new NetReader(Assert.Single(h.Of(p, SidecarWire.Defs)).Body);
        remote.OnDefs(SidecarWire.ReadDefs(ref defs));
        remote.OnTrack(ReplNetNative.TrackCreated, 4, 1);
        remote.OnUpdate(Updates(h, p, _ => 8), 1);
        Assert.NotNull(remote.Get(ext.Id, 4));
        h.Sent.Clear();
        changed.Clear();

        throwNow = true;
        core.Step(2, 2);
        Assert.Empty(h.Sent);  // no CLEAR: the remote reducer keeps its generation and bytes
        var retained = remote.Get(ext.Id, 4)!.Value;
        Assert.Equal((1u, 5u), (retained.Ct, MemoryMarshal.Read<Water>(retained.Value).Charges));
        Assert.False(ext.TryGet(new EntityId(4), out _));
        Assert.Empty(changed);
        Assert.Single(core.PeerStates[p].Sent);

        throwNow = false;
        core.Step(3, 3);
        Assert.True(ext.TryGet(new EntityId(4), out v));
        Assert.Equal(5u, v.Charges);
        Assert.Empty(h.Sent);  // the remote still has these bytes, so recovery need not resend them
        Assert.Empty(changed);
    }

    [Fact]
    public void Peer_A_Changed_affects_a_first_provider_encounter_on_peer_B_in_the_same_step()
    {
        var charges = 1u;
        var samples = new List<(uint Entity, uint Charges)>();
        var ext = Register(e =>
        {
            samples.Add((e, charges));
            return new Water { Charges = charges, Max = 10 };
        });
        const uint a = 0x0001_0003, b = 0x0002_0004;
        var changed = new List<(uint Peer, uint Entity, uint Charges)>();
        ext.Changed += c =>
        {
            changed.Add((c.Peer!.Id, c.Entity.Value, c.Value!.Value.Charges));
            if (c.Peer?.Id == a) charges = 2;
        };
        var h = new Host();
        h.WithFuel.UnionWith([1, 2]);
        h.Net[a] = Peer(a, NetPeerState.Ready, Advert(ext));
        h.Net[b] = Peer(b, NetPeerState.Ready, Advert(ext));
        var core = new SidecarServerCore(h);
        core.OnEvents([Ev(a, ReplNetNative.TrackCreated, 1, 10),
            Ev(b, ReplNetNative.TrackCreated, 1, 20, 4), Ev(b, ReplNetNative.TrackCreated, 2, 21, 4)]);
        core.Step(1, 1);

        Assert.Equal([(1u, 1u), (2u, 2u)], samples);
        var forA = Assert.Single(Updates(h, a, _ => 8));
        Assert.Equal((1u, 10u, 1u), (forA.Entity, forA.CreateTick, Units(forA)));
        Assert.Equal([(1u, 20u, 1u), (2u, 21u, 2u)],
            Updates(h, b, _ => 8).Select(v => (v.Entity, v.CreateTick, Units(v))).ToList());
        Assert.Equal([(a, 1u, 1u), (b, 1u, 1u), (b, 2u, 2u)], changed);
        Assert.True(ext.TryGet(new EntityId(2), out var value));
        Assert.Equal(2u, value.Charges);
    }

    // ---- the client ----

    private (ReplicatedExtension<Water> Ext, SidecarClientCore Core, List<ReplExtensionChanged<Water>> Changed) ClientWith(bool tracking)
    {
        var ext = Replication.Extension<Water>(_name, 1);
        _dispose.Add(ext);
        var changed = new List<ReplExtensionChanged<Water>>();
        ext.Changed += changed.Add;
        var core = new SidecarClientCore { Tracking = tracking };
        core.OnDefs([new SidecarWire.Def(77, ext.Name, 1, 8, ext.LayoutHash), new SidecarWire.Def(78, "other:thing", 1, 4, 5)]);
        return (ext, core, changed);
    }

    private static SidecarWire.Value V(uint entity, uint ct, uint charges, ushort ext = 77)
    {
        var w = new Water { Charges = charges, Max = 128000 };
        var b = new byte[8];
        MemoryMarshal.Write(b, in w);
        return new SidecarWire.Value(entity, ct, ext, b);
    }

    [Fact]
    public void A_client_keeps_the_generation_it_has_and_drops_stale_ones()
    {
        var (ext, core, changed) = ClientWith(tracking: true);
        core.OnTrack(ReplNetNative.TrackCreated, 600, 200);
        core.OnUpdate([V(600, 200, 96000), V(600, 100, 1), V(601, 5, 2, ext: 78)], 0);
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(600), out var v) && v.Charges == 96000);  // the stale one (100) was dropped
        Assert.Equal((600u, 200u, 96000u), (changed[0].Entity.Value, changed[0].CreateTick, changed[0].Value!.Value.Charges));
        // createTick 0: the generation the client has
        core.OnUpdate([V(600, 0, 50)], 0);
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(600), out v) && v.Charges == 50);
        // CLEAR of another generation: kept; of this one: gone
        core.OnClear([new SidecarWire.Key(600, 150, 77)]);
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(600), out _));
        core.OnClear([new SidecarWire.Key(600, 200, 77)]);
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(600), out _));
        Assert.Null(changed[^1].Value);
    }

    [Fact]
    public void A_value_for_a_create_not_seen_yet_waits_then_asks_again()
    {
        var (ext, core, _) = ClientWith(tracking: true);
        core.OnUpdate([V(700, 300, 1000)], 10);
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(700), out _));
        Assert.Equal(1, core.PendingCount);
        core.OnTrack(ReplNetNative.TrackCreated, 700, 300);  // the create arrives: the value is applied
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(700), out var v) && v.Charges == 1000);
        Assert.Equal(0, core.PendingCount);
        // one that never meets its create: after 5 s a RESYNC names it, at most once a second
        core.OnUpdate([V(701, 400, 1), V(702, 401, 2)], 20);
        Assert.Empty(core.Due(24.9));
        var due = core.Due(25.1);
        Assert.Equal([new SidecarWire.ResyncItem(701, 400), new SidecarWire.ResyncItem(702, 401)], due.OrderBy(d => d.Entity).ToList());
        core.OnUpdate([V(703, 402, 3)], 20);
        Assert.Empty(core.Due(25.5));  // within the second
        Assert.Single(core.Due(26.2));
    }

    [Fact]
    public void Destroys_definition_changes_and_disconnects_drop_values()
    {
        var (ext, core, changed) = ClientWith(tracking: true);
        core.OnTrack(ReplNetNative.TrackCreated, 800, 1);
        core.OnTrack(ReplNetNative.TrackCreated, 801, 1);
        core.OnUpdate([V(800, 1, 1), V(801, 1, 2)], 0);
        core.Publish();
        core.OnTrack(ReplNetNative.TrackDestroyed, 800, 2);
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(800), out _));
        Assert.True(ext.TryGet(new EntityId(801), out _));
        // a new DEFS: every value goes (the server sends them again under the new ids)
        core.OnDefs([new SidecarWire.Def(90, ext.Name, 1, 8, ext.LayoutHash)]);
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(801), out _));
        Assert.Null(changed[^1].Value);
        core.OnUpdate([V(801, 1, 3, ext: 90)], 0);
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(801), out var v) && v.Charges == 3);
        // the old id means nothing now
        core.OnUpdate([V(801, 1, 4, ext: 77)], 0);
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(801), out v) && v.Charges == 3);
        core.Reset();
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(801), out _));
    }

    [Fact]
    public void Without_the_receive_track_the_newest_generation_wins()
    {
        var (ext, core, _) = ClientWith(tracking: false);
        core.OnUpdate([V(900, 10, 1)], 0);
        core.OnUpdate([V(900, 5, 2)], 0);   // older: dropped
        core.OnUpdate([V(900, 12, 3)], 0);  // newer: wins
        core.Publish();
        Assert.True(ext.TryGet(new EntityId(900), out var v) && v.Charges == 3);
        Assert.Equal(0, core.PendingCount);
    }

    [Fact]
    public void A_createTick_0_value_after_a_gap_replaces_the_stored_one_on_either_client()
    {
        // what the server sends a peer after a GAP (generations unknown): the client applies it to the generation it has
        var (ext, tracked, _) = ClientWith(tracking: true);
        tracked.OnTrack(ReplNetNative.TrackCreated, 500, 55);
        tracked.OnUpdate([V(500, 55, 1)], 0);
        tracked.OnUpdate([V(500, 0, 2)], 0);  // not stale: stored, not dropped
        tracked.Publish();
        Assert.True(ext.TryGet(new EntityId(500), out var v) && v.Charges == 2);
        Assert.Equal((55u, 0), (tracked.Get(77, 500)!.Value.Ct, tracked.PendingCount));
        // one that meets its create later: it waits, then the create applies it
        tracked.OnUpdate([V(501, 0, 3)], 0);
        Assert.Equal(1, tracked.PendingCount);
        tracked.OnTrack(ReplNetNative.TrackCreated, 501, 60);
        tracked.Publish();
        Assert.True(ext.TryGet(new EntityId(501), out v) && v.Charges == 3);
        Assert.Equal((60u, 0), (tracked.Get(77, 501)!.Value.Ct, tracked.PendingCount));
        // without the receive track a createTick 0 value is no older than the one held: it replaces it, the held tick stays
        var plain = new SidecarClientCore { Tracking = false };
        plain.OnDefs([new SidecarWire.Def(77, ext.Name, 1, 8, ext.LayoutHash)]);
        plain.OnUpdate([V(502, 10, 1)], 0);
        plain.OnUpdate([V(502, 0, 2)], 0);
        Assert.Equal((10u, 2u), (plain.Get(77, 502)!.Value.Ct, MemoryMarshal.Read<Water>(plain.Get(77, 502)!.Value.Value).Charges));
        plain.OnUpdate([V(502, 12, 3)], 0);  // and a real newer generation still wins after it
        Assert.Equal((12u, 3u), (plain.Get(77, 502)!.Value.Ct, MemoryMarshal.Read<Water>(plain.Get(77, 502)!.Value.Value).Charges));
    }

    [Fact]
    public void A_definition_that_differs_is_read_past()
    {
        var ext = Replication.Extension<Water>(_name, 1);
        _dispose.Add(ext);
        var core = new SidecarClientCore();
        core.OnDefs([new SidecarWire.Def(5, ext.Name, 1, 8, ext.LayoutHash ^ 1)]);  // another layout
        core.OnUpdate([V(1, 1, 1, ext: 5)], 0);
        core.Publish();
        Assert.False(ext.TryGet(new EntityId(1), out _));
        Assert.Equal(8, core.SizeOf(5));  // still read past (the message's other values stay readable)
    }
}
