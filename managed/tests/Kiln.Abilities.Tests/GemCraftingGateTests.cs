// SPDX-License-Identifier: MIT
// null-item: no forge action (socket, unsocket, upgrade, recycle) with a carrier or gem the client lacks and shows as "Missing mod item".
using System.Reflection;
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class GemCraftingGateTests : IDisposable
{
    private const uint Lacked = 0x0badf00d, Other = 0x1234;
    private static readonly Func<uint, bool> Lacks = static id => id == Lacked;
    private readonly Func<uint, bool> _serverHas = MissingItems.ServerHas;
    private readonly Func<uint, bool> _isGame = MissingItems.IsGameItem;
    private readonly Func<EntityId, NetPeer?> _peerOf = GemCraftingGate.PeerOf;

    public GemCraftingGateTests()
    {
        MissingItems.Clear();
        MissingItems.ServerHas = static id => id is Lacked or Other;
        MissingItems.IsGameItem = static _ => false;
    }

    public void Dispose()
    {
        MissingItems.Clear();
        (MissingItems.ServerHas, MissingItems.IsGameItem, GemCraftingGate.PeerOf) = (_serverHas, _isGame, _peerOf);
    }

    private static ItemInstanceRef Instance(uint item) => new(default, new ItemId(item));

    [Fact]
    public void A_lacking_carrier_or_gem_blocks_and_a_loose_gem_or_other_items_do_not()
    {
        Assert.True(GemCraftingGate.Blocks(Instance(Lacked), Instance(Other), Lacks));   // a carrier the client lacks
        Assert.True(GemCraftingGate.Blocks(Instance(Other), Instance(Lacked), Lacks));   // a gem it lacks
        Assert.True(GemCraftingGate.Blocks(ItemInstanceRef.None, Instance(Lacked), Lacks));  // a loose gem (upgrade, recycle)
        Assert.False(GemCraftingGate.Blocks(Instance(Other), Instance(Other), Lacks));
        Assert.False(GemCraftingGate.Blocks(ItemInstanceRef.None, ItemInstanceRef.None, Lacks));
    }

    private static NetPeer Peer(uint id) =>
        (NetPeer)Activator.CreateInstance(typeof(NetPeer), BindingFlags.NonPublic | BindingFlags.Instance, null, [id], null)!;

    private static GemCraftingEvent Event(EntityId player, ItemInstanceRef carrier, ItemInstanceRef gem) =>
        new(player, default, GemCraftAction.Socket, carrier, gem, 1, default!, default!, 0);

    [Fact]
    public void The_forge_action_is_canceled_for_the_client_that_lacks_the_item_and_not_for_one_that_has_it()
    {
        var a = Peer(0x10001);
        var b = Peer(0x10002);
        MissingItems.Set(a, new ContentSync.MissingItemsMsg(ContentSync.MissingItemsMsg.FlagAnswering, 1, [Lacked]));
        MissingItems.Set(b, new ContentSync.MissingItemsMsg(ContentSync.MissingItemsMsg.FlagAnswering, 1, []));
        var playerA = new EntityId(1);
        var playerB = new EntityId(2);
        GemCraftingGate.PeerOf = p => p == playerA ? a : p == playerB ? b : null;
        var forA = Event(playerA, Instance(Other), Instance(Lacked));
        var forB = Event(playerB, Instance(Other), Instance(Lacked));
        var forAOther = Event(playerA, Instance(Other), Instance(Other));
        GemCraftingGate.OnCraft(forA);
        GemCraftingGate.OnCraft(forB);
        GemCraftingGate.OnCraft(forAOther);
        Assert.True(forA.Canceled);
        Assert.False(forB.Canceled);
        Assert.False(forAOther.Canceled);
    }
}
