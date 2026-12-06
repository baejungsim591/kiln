// SPDX-License-Identifier: MIT
// 0.2.0-dev.32.3 (cstock-live step 3): storage.craftingStock after the start on a joined Kiln client. The server sends the
// templates its crafting stock overlay makes crafting stock and takes out (BaseStockLists, message 12 on kiln:craftstock,
// required: false) to each Kiln client at its join and on a change; the client hands them to its own kiln-items overlay
// (kiln.stations set_base_stock_lists), which applies them to its own world's bases after its own rebuild; a hosting player's
// own world follows the server world in process (nothing is sent to it). The overlay itself is native
// (native/services/items/tests/basestock_test.cpp: client_lists, the client's own pass on a fake bases system).
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Kiln.TestKit;
using Xunit;
namespace Kiln.StationsTests;

public sealed class BaseStockListsTests : IDisposable
{
    private static readonly Guid Chest = new("0a0b0c0d-0102-0304-0506-0708090a0b0c"), Magic = new("1a1b1c1d-1112-1314-1516-1718191a1b1c"),
                                 Plant = new("2a2b2c2d-2122-2324-2526-2728292a2b2c");

    public void Dispose() => BaseStockNet.ResetForTests();

    private static BaseStockLists RoundTrip(BaseStockLists m)
    {
        var w = new NetWriter();
        BaseStockLists.Encode(m, w);
        var r = new NetReader(w.WrittenSpan);
        return BaseStockLists.Decode(ref r);
    }

    [Fact]
    public void The_wire_message_round_trips_and_refuses_bad_lists()
    {
        Assert.Equal(12, BaseStockLists.Id);  // 1 to 11 are taken on kiln:craftstock
        var back = RoundTrip(new BaseStockLists([Chest, Plant], [Magic]));
        Assert.Equal([Chest, Plant], back.Add);
        Assert.Equal([Magic], back.Remove);
        Assert.Empty(RoundTrip(BaseStockNet.None).Add);
        // the game's GUID bytes go through as they are (the native lists are raw 16-byte GUIDs)
        var raw = Chest.ToByteArray();
        Assert.Equal(raw, BaseStockNet.Bytes([Chest]));
        Assert.Equal([Chest], BaseStockNet.Guids(raw, 1));
        void Bad(Action<NetWriter> write)
        {
            var w = new NetWriter();
            write(w);
            Assert.Throws<InvalidDataException>(() => { var r = new NetReader(w.WrittenSpan); BaseStockLists.Decode(ref r); });
        }
        Bad(w => w.UInt16(2).Guid(Chest).Guid(Chest).UInt16(0));                        // one template twice in a list
        Bad(w => w.UInt16(1).Guid(Guid.Empty).UInt16(0));                               // no template
        Bad(w => w.UInt16(1).Guid(Chest).UInt16(1).Guid(Chest));                        // made crafting stock and taken out
        Bad(w => w.UInt16((ushort)(BaseStockNet.MaxGuids + 1)));                        // too many
        Bad(w => w.UInt16(0).UInt16((ushort)(BaseStockNet.MaxGuids + 1)));               // removal count is bounded too
        var add = Enumerable.Range(1, BaseStockNet.MaxGuids).Select(i => new Guid(i, 0, 0, new byte[8])).ToArray();
        var remove = Enumerable.Range(BaseStockNet.MaxGuids + 1, BaseStockNet.MaxGuids)
            .Select(i => new Guid(i, 0, 0, new byte[8])).ToArray();
        var full = RoundTrip(new BaseStockLists(add, remove));                        // each list may fill its own cap
        Assert.Equal(add, full.Add);
        Assert.Equal(remove, full.Remove);
        Assert.Throws<NetFormatException>(() =>
        {
            var r = new NetReader(new byte[] { 1, 0 });                              // a server promised a GUID but sent none
            BaseStockLists.Decode(ref r);
        });
    }

    [Fact]
    public void The_server_sends_its_lists_to_each_Kiln_client_at_its_join_and_on_a_change()
    {
        var add = new[] { Chest };
        var remove = new[] { Magic };
        var rc = StationsNative.Ok;
        BaseStockNet.ListsHook = () => (rc, add, remove);
        var peers = new List<EntityId> { new(5), new(6) };
        BaseStockNet.PeersHook = () => peers;
        var sent = new List<(EntityId Player, BaseStockLists Message)>();
        var deliver = true;
        BaseStockNet.SendHook = (p, m) => { sent.Add((p, m)); return deliver; };
        BaseStockNet.Pump(100);
        Assert.Equal([5u, 6u], sent.Select(s => s.Player.Value));
        Assert.All(sent, s => Assert.True(s.Message.Add.SequenceEqual([Chest]) && s.Message.Remove.SequenceEqual([Magic])));
        BaseStockNet.Pump(110);
        Assert.Equal(2, sent.Count);                                   // unchanged: nothing again
        add = [Chest, Plant];
        BaseStockNet.Pump(120);
        Assert.Equal(2, sent.Count);                                   // looked at every 30 steps
        BaseStockNet.Pump(131);
        Assert.Equal(4, sent.Count);                                   // the change goes to both
        Assert.True(sent[^1].Message.Add.SequenceEqual([Chest, Plant]));
        peers.Add(new(7));                                             // a Kiln client joins: sent the lists as they are now
        BaseStockNet.Pump(132);
        Assert.Equal(7u, Assert.Single(sent.Skip(4)).Player.Value);
        // a rejoin into the same slot (another login) is sent them again
        BaseStockNet.Joined(new(6));
        BaseStockNet.Pump(133);
        Assert.Equal(6u, sent[^1].Player.Value);
        Assert.Equal(6, sent.Count);
        // a failed delivery is tried again at the next look
        deliver = false;
        add = [Plant];
        BaseStockNet.Pump(164);
        var tried = sent.Count;
        deliver = true;
        BaseStockNet.Pump(195);
        Assert.Equal(tried + 3, sent.Count);
        // kiln-items without the overlay's lists: the clients are cleared once
        rc = StationsNative.Unavailable;
        BaseStockNet.Pump(226);
        Assert.All(sent.TakeLast(3), s => Assert.True(s.Message.Add.Length == 0 && s.Message.Remove.Length == 0));
        BaseStockNet.Pump(257);
        Assert.Equal(tried + 6, sent.Count);
    }

    [Fact]
    public void A_failed_send_retries_at_the_refresh_interval_not_every_tick()
    {
        BaseStockNet.ListsHook = () => (StationsNative.Ok, new[] { Chest }, Array.Empty<Guid>());
        BaseStockNet.PeersHook = () => new[] { new EntityId(5) };
        var attempts = 0;
        BaseStockNet.SendHook = (_, _) => { attempts++; return false; };
        BaseStockNet.Pump(100);
        Assert.Equal(1, attempts);
        for (ulong step = 101; step < 130; step++) BaseStockNet.Pump(step);
        Assert.Equal(1, attempts);
        BaseStockNet.Pump(130);
        Assert.Equal(2, attempts);
        BaseStockNet.Joined(new EntityId(5));  // a new login is not held behind the old client's retry
        BaseStockNet.Pump(131);
        Assert.Equal(3, attempts);
    }

    // perf-repeat-324b: the server's tick (every step) looks up only the players whose client may still need the lists; the
    // sends are the ones of the full peer list (the test above, over the real player and peer checks' stand-ins).
    [Fact]
    public void Each_step_only_the_players_whose_client_may_still_need_the_lists_are_looked_up()
    {
        Guid[] add = [];
        BaseStockNet.ListsHook = () => (StationsNative.Ok, add, Array.Empty<Guid>());
        var players = new List<EntityId> { new(5), new(6), new(7) };  // 7: a vanilla client (or the host's own)
        BaseStockNet.PlayersHook = () => players;
        var peers = new HashSet<uint> { 5, 6, 8 };
        var looked = new List<uint>();
        BaseStockNet.KilnPeerHook = p => { looked.Add(p.Value); return peers.Contains(p.Value); };
        var sent = new List<uint>();
        var deliver = true;
        BaseStockNet.SendHook = (p, _) => { sent.Add(p.Value); return deliver; };
        long Lookups(Action a)
        {
            var before = BaseStockNet.PeerLookups;
            a();
            return BaseStockNet.PeerLookups - before;
        }

        // the game's own lists: nobody needs a message, nobody is looked up (an idle server)
        Assert.Equal(0, Lookups(() => { for (ulong s = 100; s < 160; s++) BaseStockNet.Pump(s); }));
        Assert.Empty(sent);

        // lists of the overlay: each Kiln client is sent them once; then only the vanilla client is looked at
        add = [Chest];
        BaseStockNet.Pump(160);
        Assert.Equal([5u, 6u], sent);
        Assert.Equal([5u, 6u, 7u], looked);
        looked.Clear();
        Assert.Equal(29, Lookups(() => { for (ulong s = 161; s < 190; s++) BaseStockNet.Pump(s); }));
        Assert.All(looked, p => Assert.Equal(7u, p));
        Assert.Equal(2, sent.Count);

        // a client that gets the channel late, a join, a rejoin into a slot: each sent the lists at the next step
        peers.Add(7);
        BaseStockNet.Pump(190);
        Assert.Equal(7u, sent[^1]);
        players.Add(new(8));
        BaseStockNet.Pump(191);
        Assert.Equal(8u, sent[^1]);
        Assert.Equal(0, Lookups(() => BaseStockNet.Pump(192)));
        BaseStockNet.Joined(new(6));
        looked.Clear();
        BaseStockNet.Pump(193);
        Assert.Equal([6u], looked);
        Assert.Equal(6u, sent[^1]);
        Assert.Equal(5, sent.Count);

        // a failed send waits RefreshSteps before it is tried (and looked up) again
        deliver = false;
        add = [Chest, Plant];
        BaseStockNet.Pump(221);
        Assert.Equal([5u, 6u, 7u, 8u], sent.Skip(5));
        deliver = true;
        Assert.Equal(0, Lookups(() => { for (ulong s = 222; s < 251; s++) BaseStockNet.Pump(s); }));
        Assert.Equal(9, sent.Count);
        BaseStockNet.Pump(251);
        Assert.Equal([5u, 6u, 7u, 8u], sent.Skip(9));
        Assert.Equal(0, Lookups(() => BaseStockNet.Pump(252)));

        // back to the game's own lists: every client that had others is sent the empty lists once
        add = [];
        BaseStockNet.Pump(282);
        Assert.Equal([5u, 6u, 7u, 8u], sent.Skip(13));
        Assert.Equal(0, Lookups(() => BaseStockNet.Pump(283)));
    }

    [Fact]
    public void Prefiltered_peers_send_exactly_the_base_loop_under_retry_rejoin_list_changes_and_step_rollback()
    {
        var players = new List<EntityId> { new(5), new(6), new(7) };
        var peers = new HashSet<uint> { 5, 6 };
        Guid[] add = [], remove = [];
        var rc = StationsNative.Ok;
        var ok = true;
        var sent = new Dictionary<uint, string?>();
        var tried = new Dictionary<uint, (string Key, ulong Step)>();
        var current = BaseStockNet.None;
        var key = BaseStockNet.Key(current);
        ulong lastStep = 0;
        var looked = false;
        var actual = new List<(uint Player, string Key)>();
        BaseStockNet.ListsHook = () => (rc, add, remove);
        BaseStockNet.PlayersHook = () => players;
        BaseStockNet.KilnPeerHook = p => peers.Contains(p.Value);
        BaseStockNet.SendHook = (p, m) => { actual.Add((p.Value, BaseStockNet.Key(m))); return ok; };

        void ResetPlayer(uint entity, bool joined)
        {
            if (joined) BaseStockNet.Joined(new(entity));
            else BaseStockNet.Gone(new(entity));
            sent.Remove(entity);
            tried.Remove(entity);
        }

        // A replay against the pre-optimization algorithm, not against Settled or its helper methods.
        void Pump(ulong step)
        {
            if (!looked || step >= lastStep + 30 || step < lastStep)
            {
                looked = true;
                lastStep = step;
                current = rc == StationsNative.Ok ? new(add.ToArray(), remove.ToArray()) : BaseStockNet.None;
                key = BaseStockNet.Key(current);
            }
            var expected = new List<(uint Player, string Key)>();
            foreach (var player in players.Where(p => peers.Contains(p.Value)))
            {
                if (sent.TryGetValue(player.Value, out var last) ? last == key : key == "+-") continue;
                if (tried.TryGetValue(player.Value, out var retry) && retry.Key == key && step >= retry.Step && step - retry.Step < 30) continue;
                tried[player.Value] = (key, step);
                expected.Add((player.Value, key));
                sent[player.Value] = ok ? key : null;
            }
            actual.Clear();
            BaseStockNet.Pump(step);
            Assert.Equal(expected, actual);
        }

        for (ulong step = 0; step < 240; step++)
        {
            if (step == 5) add = [Chest];
            if (step == 31) peers.Add(7);  // late channel
            if (step == 40) { ok = false; ResetPlayer(5, joined: true); }  // rejoin during retry
            if (step == 55) { add = [Plant]; remove = [Magic]; }
            if (step == 70) { ResetPlayer(6, joined: false); players.Remove(new(6)); }
            if (step == 75) { players.Insert(0, new(6)); ResetPlayer(6, joined: true); }
            if (step == 85) { add = []; remove = []; }  // empty lists following a failed nonempty send
            if (step == 95) ok = true;
            if (step == 120) { add = [Chest, Plant]; }
            if (step == 155) add = [Plant, Chest];  // ordering is part of the key
            if (step == 190) rc = StationsNative.Unavailable;
            if (step == 220) { rc = StationsNative.Ok; remove = [Magic]; }
            Pump(step);
            if (step is 42 or 71 or 125) Pump(step - 40);  // retry and refresh clocks can go backwards
        }
    }

    [Fact]
    public void The_client_hands_the_lists_to_kiln_items_only_from_a_Kiln_server_and_never_when_hosting()
    {
        var applied = new List<(Guid[] Add, Guid[] Remove)>();
        BaseStockNet.ApplyHook = (a, r) => { applied.Add((a, r)); return StationsNative.Ok; };
        BaseStockNet.ServerSideHook = () => true;
        BaseStockNet.HostingHook = () => false;
        var m = new BaseStockLists([Chest], [Magic]);
        Assert.True(BaseStockNet.ClientApply(m));
        Assert.True(applied[^1].Add.SequenceEqual([Chest]) && applied[^1].Remove.SequenceEqual([Magic]));
        BaseStockNet.ServerSideHook = () => false;                     // a vanilla or older server: the client's lists cleared
        Assert.True(BaseStockNet.ClientApply(m));
        Assert.True(applied[^1].Add.Length == 0 && applied[^1].Remove.Length == 0);
        BaseStockNet.ServerSideHook = () => true;
        BaseStockNet.HostingHook = () => true;                         // the hosting player's world follows in process
        var before = applied.Count;
        Assert.True(BaseStockNet.ClientApply(m));
        Assert.Equal(before, applied.Count);
    }

    // The real host starts services in the menu (Kiln.Host Entry.UiTick), before Client.IsHosting can be true.
    // Use the existing table pointers rather than a role-only test hook, so Attach follows the actual support check.
    [StructLayout(LayoutKind.Sequential)]
    private unsafe struct MenuClientTable
    {
        public uint Size, Version;
        public delegate* unmanaged[Cdecl]<uint*, int> State;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int MenuState(uint* state)
    {
        state[1] = 1;  // game client
        state[2] = 0;  // menu, not hosting yet
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int EmptyLists(byte* a, uint ac, uint* an, byte* r, uint rc, uint* rn)
    {
        *an = *rn = 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int SetLists(byte* a, uint an, byte* r, uint rn) => 0;

    [Fact]
    public unsafe void Attaching_in_the_client_menu_keeps_the_pump_ready_for_a_later_hosted_world()
    {
        using var h = new KilnHarness();
        const BindingFlags flags = BindingFlags.Static | BindingFlags.NonPublic;
        var clientField = typeof(Client).GetField("_table", flags)!;
        var oldClient = clientField.GetValue(null);
        var attachedField = typeof(BaseStockNet).GetField("_attached", flags)!;
        var channelField = typeof(BaseStockNet).GetField("_channel", flags)!;
        var oldAttached = attachedField.GetValue(null);
        var oldChannel = channelField.GetValue(null);
        var station = (StationsNative.Table*)Pointer.Unbox(typeof(CraftingCore).GetProperty("Table", flags)!.GetValue(null)!);
        var oldLists = station->BaseStockLists;
        var oldSet = station->SetBaseStockLists;
        var menu = new MenuClientTable { Size = (uint)sizeof(MenuClientTable), Version = 1, State = &MenuState };
        try
        {
            clientField.SetValue(null, Pointer.Box(&menu, clientField.FieldType));
            station->BaseStockLists = &EmptyLists;
            station->SetBaseStockLists = &SetLists;
            attachedField.SetValue(null, false);
            Assert.True(Client.IsClient && !Client.IsHosting && CraftingCore.HasBaseStock);
            h.Run(() => BaseStockNet.Attach(Network.Channel("tests:base-stock-menu", required: false)));
            Assert.NotNull(typeof(BaseStockNet).GetField("_tick", flags)!.GetValue(null));
        }
        finally
        {
            BaseStockNet.ResetForTests();
            station->BaseStockLists = oldLists;
            station->SetBaseStockLists = oldSet;
            clientField.SetValue(null, oldClient);
            attachedField.SetValue(null, oldAttached);
            channelField.SetValue(null, oldChannel);
        }
    }

    [Fact]
    public void The_lists_members_reach_kiln_stations()
    {
        Assert.Equal(StationsNative.TableRespec + 2 * sizeof(long), StationsNative.TableBaseStock);
        Assert.False(CraftingCore.HasBaseStockMembers((uint)StationsNative.TableRespec));
        Assert.True(CraftingCore.HasBaseStockMembers((uint)StationsNative.TableBaseStock));
        Assert.Equal(1024, StationsNative.MaxBaseStock);
        Assert.Equal(StationsNative.MaxBaseStock, BaseStockNet.MaxGuids);
        // the kit's kiln.stations has no such members: the server sends nothing, the client applies nothing
        using var h = new KilnHarness();
        Assert.Equal(StationsNative.Unavailable, h.Run(() => CraftingCore.BaseStockLists()).Rc);
    }
}
