// SPDX-License-Identifier: MIT
// null-item: the server gate for a client that shows an item it lacks as "Missing mod item" (Kiln.Gameplay MissingItemsGate): the
// decisions, the handlers for a peer that lacks the item and one that does not, and subscriptions that exist only while some client lacks
// something (MissingItems.WhileAny).
using System.Reflection;
using Xunit;

namespace Kiln.Contract.Tests;

public sealed class MissingItemsGateTests : ContractTest
{
    private const uint Lacked = 0x0badf00d, Other = 0x1234;
    private static readonly Func<uint, bool> Lacks = static id => id == Lacked;

    private readonly Func<uint, bool> _serverHas = MissingItems.ServerHas;
    private readonly Func<uint, bool> _isGame = MissingItems.IsGameItem;
    private readonly Func<EntityId, NetPeer?> _peerOf = MissingItemsGate.PeerOf;
    private readonly Func<DateTime> _clock = MissingItemsGate.Clock;
    private readonly Func<DateTime> _rateClock = MissingItems.Clock;
    private DateTime _now = new(2026, 12, 7, 12, 0, 0, DateTimeKind.Utc);

    public MissingItemsGateTests()
    {
        MissingItems.Clear();
        MissingItems.ServerHas = static id => id is Lacked or Other;
        MissingItems.IsGameItem = static _ => false;
        MissingItemsGate.Clock = () => _now;
        MissingItems.Clock = () => _now;
    }

    public override void Dispose()
    {
        MissingItems.Clear();
        (MissingItems.ServerHas, MissingItems.IsGameItem, MissingItemsGate.PeerOf, MissingItemsGate.Clock) = (_serverHas, _isGame, _peerOf, _clock);
        MissingItems.Clock = _rateClock;
        base.Dispose();
    }

    private static NetPeer Peer(uint id) =>
        (NetPeer)Activator.CreateInstance(typeof(NetPeer), BindingFlags.NonPublic | BindingFlags.Instance, null, [id], null)!;

    private static void Report(NetPeer p, byte flags, params uint[] ids) =>
        MissingItems.Set(p, new ContentSync.MissingItemsMsg(flags, 1, ids));

    private static readonly EntityId PlayerA = new(1), PlayerB = new(2);

    /// <summary>Player A's client lacks Lacked; player B's does not.</summary>
    private NetPeer TwoPlayers()
    {
        var a = Peer(0x10001);
        var b = Peer(0x10002);
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);
        Report(b, ContentSync.MissingItemsMsg.FlagAnswering);
        MissingItemsGate.PeerOf = p => p == PlayerA ? a : p == PlayerB ? b : null;
        return a;
    }

    // ---- the decisions ----

    [Theory]
    [InlineData(PlayerStateId.ActionPrimary)]
    [InlineData(PlayerStateId.ActionPrimary_Tap)]
    [InlineData(PlayerStateId.ActionPrimary_Hold)]
    [InlineData(PlayerStateId.ActionHeavy)]
    [InlineData(PlayerStateId.ActionSecondary)]
    [InlineData(PlayerStateId.ActionTool)]
    [InlineData(PlayerStateId.ActionSpecialAbility)]
    [InlineData(PlayerStateId.ActionDropItem)]
    public void A_use_trigger_with_a_lacking_item_in_the_hand_is_blocked_and_one_with_another_item_is_not(PlayerStateId trigger)
    {
        Assert.True(MissingItemsGate.BlocksAction(trigger, PlayerStateId.None, Lacked, false, Lacks));
        Assert.False(MissingItemsGate.BlocksAction(trigger, PlayerStateId.None, Other, false, Lacks));
        Assert.False(MissingItemsGate.BlocksAction(trigger, PlayerStateId.None, 0, false, Lacks));
    }

    [Theory]
    [InlineData(PlayerStateId.ActionEvade)]
    [InlineData(PlayerStateId.ActionBlock)]
    [InlineData(PlayerStateId.ActionParry)]
    [InlineData(PlayerStateId.ActionGlider)]
    [InlineData(PlayerStateId.None)]
    public void Defence_and_movement_are_never_blocked_for_a_lacking_item(PlayerStateId trigger) =>
        Assert.False(MissingItemsGate.BlocksAction(trigger, PlayerStateId.None, Lacked, false, Lacks));

    [Fact]
    public void A_quick_use_input_and_a_consumable_are_blocked_for_a_lacking_item()
    {
        for (var input = PlayerStateId.InputQuickUse0; input <= PlayerStateId.InputQuickUse7; input++)
            Assert.True(MissingItemsGate.BlocksAction(PlayerStateId.None, input, Lacked, false, Lacks));
        Assert.False(MissingItemsGate.BlocksAction(PlayerStateId.None, PlayerStateId.InputQuickUse0_Release, Lacked, false, Lacks));  // the release is no use
        Assert.True(MissingItemsGate.BlocksAction(PlayerStateId.None, PlayerStateId.None, Lacked, consume: true, Lacks));  // eating, drinking, a potion, a scroll
        Assert.False(MissingItemsGate.BlocksAction(PlayerStateId.None, PlayerStateId.None, Other, consume: true, Lacks));
    }

    [Fact]
    public void A_toss_of_a_lacking_item_is_blocked()
    {
        Assert.True(MissingItemsGate.BlocksToss(Lacked, Lacks));
        Assert.False(MissingItemsGate.BlocksToss(Other, Lacks));
        Assert.False(MissingItemsGate.BlocksToss(0, Lacks));
    }

    private static ItemInstanceRef Instance(uint item) => new(default, new ItemId(item));

    [Fact]
    public void Each_kind_of_equip_change_is_judged_by_what_it_puts_in_and_unequipping_is_allowed()
    {
        SingleEquipmentChange Single(EquipmentChangeKind op, EquipmentSetSelection s) => new(op, EquipmentSlot.VanityHead, s);
        Assert.True(MissingItemsGate.BlocksEquip(Single(EquipmentChangeKind.Equip, new InstanceEquipment(Instance(Lacked))), Lacks));
        Assert.True(MissingItemsGate.BlocksEquip(Single(EquipmentChangeKind.Equip, new StackEquipment(new ItemId(Lacked), default, 5)), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Single(EquipmentChangeKind.Equip, new InstanceEquipment(Instance(Other))), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Single(EquipmentChangeKind.Equip, new EmptyEquipment()), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Single(EquipmentChangeKind.Unequip, new InstanceEquipment(Instance(Lacked))), Lacks));  // taking it off is always allowed

        CollectionEquipmentChange Collection(params uint[] items) =>
            new(default, false, 0, items.Select(i => new CollectionStack(default, new ItemId(i), 1, ItemInstanceRef.None)).ToList());
        Assert.True(MissingItemsGate.BlocksEquip(Collection(Other, Lacked), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Collection(Other), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Collection(), Lacks));

        SetEquipmentChange Set(params EquipmentSetSelection[] entries) =>
            new(1, default, new EquipmentSet(new EquipmentSetScope(Guid.Empty, 0, default), entries.Select(s => new EquipmentSetEntry(EquipmentSlot.VanityHead, s)).ToList()), false);
        Assert.True(MissingItemsGate.BlocksEquip(Set(new EmptyEquipment(), new InstanceEquipment(Instance(Lacked))), Lacks));
        Assert.False(MissingItemsGate.BlocksEquip(Set(new EmptyEquipment(), new InstanceEquipment(Instance(Other))), Lacks));
    }

    [Fact]
    public void A_craft_with_a_lacking_input_is_blocked_whether_it_is_named_or_a_category()
    {
        GameplayRecipe Recipe(params uint[] inputs) =>
            new(1, 2, inputs.Select(i => new GameplayItemStack(i, 1)).ToList(), [new GameplayItemStack(9, 1)], TimeSpan.Zero, 0);
        Assert.True(MissingItemsGate.BlocksCraft(Recipe(Other, Lacked), Lacks));
        Assert.False(MissingItemsGate.BlocksCraft(Recipe(Other), Lacks));
        Assert.False(MissingItemsGate.BlocksCraft(Recipe(0, Other), Lacks));  // a category input: the game picks the stacks (a known gap)
        Assert.False(MissingItemsGate.BlocksCraft(null, Lacks));
    }

    [Fact]
    public void A_move_of_a_lacking_item_to_a_container_is_allowed_to_a_station_an_altar_an_npc_or_equipment_slot_is_not()
    {
        bool Block(uint item, bool toPlayer, int toSlot, InteractionKinds kind, bool equipmentSlot = false) =>
            MissingItemsGate.BlocksTransfer(item, toPlayer, toSlot, kind, Lacks, _ => equipmentSlot);
        Assert.False(Block(Lacked, false, -1, InteractionKinds.Container));                  // into a chest
        Assert.True(Block(Lacked, false, -1, InteractionKinds.Station));                     // into a station's input
        Assert.True(Block(Lacked, false, 0, InteractionKinds.Altar));
        Assert.True(Block(Lacked, false, 0, InteractionKinds.None));                         // an NPC (a trader)
        Assert.False(Block(Lacked, true, 5, InteractionKinds.Container));                    // within the bag, or out of a chest
        Assert.False(Block(Lacked, true, -1, InteractionKinds.Container, equipmentSlot: true));  // the game picks the slot: not an equipment one
        Assert.True(Block(Lacked, true, 5, InteractionKinds.Container, equipmentSlot: true)); // into one of the player's equipment slots
        Assert.False(Block(Other, false, -1, InteractionKinds.Station));                     // an item the client has
        Assert.False(Block(0, false, -1, InteractionKinds.Station));
    }

    // ---- the handlers: one peer lacks the item, another does not ----

    [Fact]
    public void A_toss_is_canceled_for_the_player_whose_client_lacks_the_item_and_not_for_another()
    {
        TwoPlayers();
        var a = new ItemTossEvent { Player = PlayerA, ItemId = Lacked, Count = 3 };
        var b = new ItemTossEvent { Player = PlayerB, ItemId = Lacked, Count = 3 };
        var aOther = new ItemTossEvent { Player = PlayerA, ItemId = Other, Count = 3 };
        MissingItemsGate.OnToss(a);
        MissingItemsGate.OnToss(b);
        MissingItemsGate.OnToss(aOther);
        Assert.True(a.Canceled);
        Assert.False(b.Canceled);       // that client has the item: it is an ordinary item there
        Assert.False(aOther.Canceled);  // an item the client has
    }

    [Fact]
    public void A_client_that_reported_it_shows_no_item_it_lacks_is_never_gated()
    {
        var c = Peer(0x10003);
        Report(c, 0);  // answers no unknown ids: the remap covers it instead
        MissingItemsGate.PeerOf = _ => c;
        var e = new ItemTossEvent { Player = PlayerA, ItemId = Lacked, Count = 1 };
        MissingItemsGate.OnToss(e);
        Assert.False(e.Canceled);
        MissingItemsGate.PeerOf = _ => null;  // no peer (a hosted world's own player, a bot)
        MissingItemsGate.OnToss(e);
        Assert.False(e.Canceled);
    }

    [Fact]
    public void A_transfer_into_a_station_is_canceled_for_the_lacking_player_and_one_into_a_chest_is_not()
    {
        TwoPlayers();
        var station = new ContainerTransferEvent { Player = PlayerA, From = PlayerA, To = new EntityId(50), ToSlot = -1, ItemId = Lacked, Count = 1, Kind = InteractionKinds.Station };
        var chest = new ContainerTransferEvent { Player = PlayerA, From = PlayerA, To = new EntityId(51), ToSlot = -1, ItemId = Lacked, Count = 1, Kind = InteractionKinds.Container };
        var otherPlayer = new ContainerTransferEvent { Player = PlayerB, From = PlayerB, To = new EntityId(50), ToSlot = -1, ItemId = Lacked, Count = 1, Kind = InteractionKinds.Station };
        MissingItemsGate.OnTransfer(station);
        MissingItemsGate.OnTransfer(chest);
        MissingItemsGate.OnTransfer(otherPlayer);
        Assert.True(station.Canceled);
        Assert.False(chest.Canceled);
        Assert.False(otherPlayer.Canceled);
    }

    [Fact]
    public void An_equip_of_a_lacking_item_is_canceled_and_the_log_says_so_once_a_minute()
    {
        TwoPlayers();
        PlayerEquippingEvent Equip(EntityId player, uint item) => new(new DecisionId(1, 1), new EventEntityKey(player.Value, false, 0, 0, 0, 0),
            new SingleEquipmentChange(EquipmentChangeKind.Equip, EquipmentSlot.VanityHead, new InstanceEquipment(Instance(item))), false, null);
        var logged = Backend.Lines.Count;
        var first = Equip(PlayerA, Lacked);
        MissingItemsGate.OnEquip(first);
        Assert.True(first.Canceled);
        var other = Equip(PlayerB, Lacked);
        MissingItemsGate.OnEquip(other);
        Assert.False(other.Canceled);   // the other player's client has the item
        var again = Equip(PlayerA, Lacked);
        MissingItemsGate.OnEquip(again);
        Assert.True(again.Canceled);        // every time
        var lines = Backend.Lines.Skip(logged).Count(l => l.Contains("can't equip an item their game lacks"));
        Assert.Equal(1, lines);            // logged once
        _now = _now.AddSeconds(61);
        MissingItemsGate.OnEquip(Equip(PlayerA, Lacked));
        Assert.Equal(2, Backend.Lines.Skip(logged).Count(l => l.Contains("can't equip an item their game lacks")));
    }

    // ---- subscriptions only while some client lacks something ----

    private sealed class Probe(Action onDispose) : IDisposable
    {
        public void Dispose() => onDispose();
    }

    [Fact]
    public void Subscriptions_exist_only_while_a_client_shows_items_it_lacks()
    {
        int made = 0, dropped = 0;
        using var lazy = new MissingItems.WhileAny("test gate", () =>
        {
            made++;
            return [new Probe(() => dropped++)];
        });
        lazy.Step();
        Assert.False(lazy.Subscribed);                 // nobody reported
        var a = Peer(0x10001);
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering);
        lazy.Step();
        Assert.False(lazy.Subscribed);                 // answering, but lacks nothing
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);
        lazy.Step();
        Assert.True(lazy.Subscribed);
        Assert.Equal(1, made);
        var b = Peer(0x10002);
        Report(b, ContentSync.MissingItemsMsg.FlagAnswering, Other);
        lazy.Step();
        lazy.Step();
        Assert.Equal(1, made);                          // a second client does not subscribe again
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering);
        lazy.Step();
        Assert.True(lazy.Subscribed);                   // b still lacks something
        MissingItems.Prune([a]);                        // b left
        lazy.Step();
        Assert.False(lazy.Subscribed);
        Assert.Equal(1, dropped);
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering | ContentSync.MissingItemsMsg.FlagOverflow, Lacked);  // too many to report: the remap covers it
        lazy.Step();
        Assert.False(lazy.Subscribed);
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);
        lazy.Step();
        Assert.True(lazy.Subscribed);
        Assert.Equal(2, made);
        lazy.Dispose();
        Assert.False(lazy.Subscribed);
        Assert.Equal(2, dropped);
    }

    // ---- a client's reports are untrusted: at most MaxReports in RateWindow per connection, the newest waits ----

    [Fact]
    public void A_connection_that_reports_too_often_is_taken_ten_times_in_ten_seconds_and_its_newest_report_waits_for_the_window()
    {
        var a = Peer(0x10001);
        var b = Peer(0x10002);
        for (var i = 0; i < MissingItems.MaxReports; i++)
            Report(a, ContentSync.MissingItemsMsg.FlagAnswering, i % 2 == 0 ? new[] { Lacked } : Array.Empty<uint>());  // each one a change
        Assert.False(MissingItems.Lacks(a, Lacked));      // the tenth (none lacking) was taken
        var generation = MissingItems.Generation;
        var logged = Backend.Lines.Count;
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);   // the eleventh in the window waits
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering, Other);    // and a newer one takes its place
        Assert.Equal(generation, MissingItems.Generation);
        Assert.False(MissingItems.Lacks(a, Lacked) || MissingItems.Lacks(a, Other));
        Assert.Equal(1, Backend.Lines.Skip(logged).Count(l => l.Contains("reports the items it lacks more than")));  // said once
        Report(b, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);   // another connection has its own rate
        Assert.True(MissingItems.Lacks(b, Lacked));
        MissingItems.Prune([a, b]);                       // still inside the window
        Assert.False(MissingItems.Lacks(a, Other));
        _now = _now.AddSeconds(10);
        MissingItems.Prune([a, b]);                       // the window is over: the newest report is taken, not lost
        Assert.True(MissingItems.Lacks(a, Other));
        Assert.False(MissingItems.Lacks(a, Lacked));
        Assert.True(MissingItems.Generation > generation);
        Report(a, ContentSync.MissingItemsMsg.FlagAnswering);           // a new window: taken at once
        Assert.False(MissingItems.Lacks(a, Other));
        var again = Peer(0x10001);                         // a new connection under the same id starts with its own rate
        Report(again, ContentSync.MissingItemsMsg.FlagAnswering, Lacked);
        Assert.True(MissingItems.Lacks(again, Lacked));
    }
}
