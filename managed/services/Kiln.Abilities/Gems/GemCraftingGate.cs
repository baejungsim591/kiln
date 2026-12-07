// SPDX-License-Identifier: MIT
// null-item: a client that shows an item it lacks as "Missing mod item" may not socket, unsocket or combine it at a Shroud Forge:
// the server has the real carrier or gem, the client an inert placeholder. The same rule as Kiln.Gameplay's MissingItemsGate (which
// does not reference this assembly, so its gem handler is here), with the same lazy subscription: it exists only while some client
// lacks something. Moving the item and holding it stay allowed; nothing is lost.
namespace Kiln;

internal static class GemCraftingGate
{
    private static MissingItems.WhileAny? _lazy;

    /// <summary>Started with the service (AbilitiesStartup).</summary>
    internal static void Start() => _lazy ??= new MissingItems.WhileAny("kiln missing items gem gate", static () =>
    {
        try
        {
            return [Events.On<GemCraftingEvent>(OnCraft)];
        }
        catch (KilnUnavailableException e)
        {
            Backend.Current.Log(0, LogLevel.Warn, $"gate: GemCraftingEvent is not available here ({e.Message}): what a client does with a missing gem is not refused by it");
            return [];
        }
    });

    /// <summary>The gem subscription exists now (tests, status).</summary>
    internal static bool Subscribed => _lazy?.Subscribed == true;

    /// <summary>The carrier or the gem is an item the client lacks.</summary>
    internal static bool Blocks(ItemInstanceRef carrier, ItemInstanceRef gem, Func<uint, bool> lacks) =>
        (carrier.Item.Value != 0 && lacks(carrier.Item.Value)) || (gem.Item.Value != 0 && lacks(gem.Item.Value));

    /// <summary>The peer of a player (tests replace it).</summary>
    internal static Func<EntityId, NetPeer?> PeerOf = static player => Network.Available ? Network.PeerOf(player) : null;

    internal static void OnCraft(GemCraftingEvent e)
    {
        if (e.Canceled || PeerOf(e.Player) is not { } peer || !MissingItems.ShowsMissingItems(peer)) return;
        if (!Blocks(e.Carrier, e.Gem, id => MissingItems.Lacks(peer, id))) return;
        e.Cancel();
        Backend.Current.Log(0, LogLevel.Info, $"gate: {peer.Name} can't use a gem or carrier their game lacks at a forge (it shows \"Missing mod item\")");
    }
}
