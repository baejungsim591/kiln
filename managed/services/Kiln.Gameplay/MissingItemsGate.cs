// SPDX-License-Identifier: MIT
// null-item: what a client that shows an item it lacks as "Missing mod item" may not do with it. The server has the real item and
// the client has the null item; an attack, a use, a drop, an equip, a craft or a move into a station would run the real item's
// behaviour for a stack the player sees as an inert placeholder, so the server refuses them (the item stays where it is). Moving it
// within the bag, to and from chests, unequipping it, holding it and every movement and defence stay allowed: nothing is lost.
// The decisions are pure functions of "does this client lack this item" so that tests call them without events; the handlers read the
// client's report (Kiln.Content MissingItems) and cancel. They exist only while some client lacks something (MissingItems.WhileAny).
namespace Kiln;

internal static class MissingItemsGate
{
    private static MissingItems.WhileAny? _lazy;

    /// <summary>Started with the service (GameplayStartup): the subscriptions follow the clients' reports.</summary>
    internal static void Start() => _lazy ??= new MissingItems.WhileAny("kiln missing items gate", Subscribe);

    /// <summary>The gate's subscriptions exist now (tests, status).</summary>
    internal static bool Subscribed => _lazy?.Subscribed == true;

    private static IReadOnlyList<IDisposable> Subscribe()
    {
        var subs = new List<IDisposable>();
        void On<T>(Action<T> handler) where T : KilnEvent
        {
            try
            {
                subs.Add(Events.On(handler));
            }
            catch (KilnUnavailableException e)
            {
                Backend.Current.Log(0, LogLevel.Warn, $"gate: {typeof(T).Name} is not available here ({e.Message}): what a client does with a missing item is not refused by it");
            }
        }
        On<PlayerActionEvent>(OnAction);
        On<ItemTossEvent>(OnToss);
        On<PlayerEquippingEvent>(OnEquip);
        On<CraftEvent>(OnCraft);
        On<ContainerTransferEvent>(OnTransfer);
        return subs;
    }

    // ---- the decisions ----

    /// <summary>The triggers that swing, shoot, use a tool or an ability, or throw or drop what is in the hand.</summary>
    internal static bool IsUseTrigger(PlayerStateId t) =>
        t is PlayerStateId.ActionPrimary or PlayerStateId.ActionPrimary_Tap or PlayerStateId.ActionPrimary_Hold or PlayerStateId.ActionHeavy or
            PlayerStateId.ActionSecondary or PlayerStateId.ActionTool or PlayerStateId.ActionSpecialAbility or PlayerStateId.ActionDropItem;

    /// <summary>A quick-use input (the hotbar's consumables).</summary>
    internal static bool IsQuickUse(PlayerStateId i) => i >= PlayerStateId.InputQuickUse0 && i <= PlayerStateId.InputQuickUse7;

    /// <summary>An action with the item in the hand: its trigger, its input, or eating, drinking or another consumable. Block, parry, evade, glider, jump,
    /// climb and interact are none of these.</summary>
    internal static bool BlocksAction(PlayerStateId trigger, PlayerStateId input, uint item, bool consume, Func<uint, bool> lacks) =>
        item != 0 && lacks(item) && (consume || IsUseTrigger(trigger) || IsQuickUse(input));

    /// <summary>Throwing it away or discarding it (the game destroys a discarded stack).</summary>
    internal static bool BlocksToss(uint item, Func<uint, bool> lacks) => item != 0 && lacks(item);

    /// <summary>An equip that puts a lacking item in: one slot, a collection swap or a set. Unequipping is always allowed.</summary>
    internal static bool BlocksEquip(EquipmentChange change, Func<uint, bool> lacks) => change switch
    {
        SingleEquipmentChange { Operation: EquipmentChangeKind.Equip } single => Puts(single.Selection, lacks),
        CollectionEquipmentChange collection => collection.Contents.Any(c => lacks(c.Item.Value)),
        SetEquipmentChange set => set.Set.Entries.Any(e => Puts(e.Selection, lacks)),
        _ => false,
    };

    private static bool Puts(EquipmentSetSelection selection, Func<uint, bool> lacks) => selection switch
    {
        InstanceEquipment i => lacks(i.Item.Item.Value),
        StackEquipment s => lacks(s.Item.Value),
        _ => false,
    };

    /// <summary>Crafting, trading and selling: a recipe with a lacking item among its named inputs. (A category input, "any wood",
    /// is the game's own choice of stacks: a known gap.)</summary>
    internal static bool BlocksCraft(GameplayRecipe? recipe, Func<uint, bool> lacks) =>
        recipe != null && recipe.Inputs.Any(i => i.ItemId != 0 && lacks(i.ItemId));

    /// <summary>A move of a lacking item into a station, an altar or an NPC (not a plain container), or into one of the player's equipment slots.</summary>
    internal static bool BlocksTransfer(uint item, bool toPlayer, int toSlot, InteractionKinds kind, Func<uint, bool> lacks, Func<int, bool> isEquipmentSlot)
    {
        if (item == 0 || !lacks(item)) return false;
        return toPlayer ? toSlot >= 0 && isEquipmentSlot(toSlot) : kind != InteractionKinds.Container;
    }

    // ---- the handlers ----

    /// <summary>The peer of a player (tests replace it).</summary>
    internal static Func<EntityId, NetPeer?> PeerOf = static player => Network.Available ? Network.PeerOf(player) : null;

    /// <summary>The peer of a player whose client shows what it lacks, else null.</summary>
    private static NetPeer? Shown(EntityId player) => PeerOf(player) is { } peer && MissingItems.ShowsMissingItems(peer) ? peer : null;

    internal static void OnAction(PlayerActionEvent e)
    {
        if (!e.CanCancel || e.Canceled || Shown(e.Player.Entity) is not { } peer) return;
        if (BlocksAction(e.Trigger, e.Input, e.Item.Id, e is PlayerConsumeEvent, id => MissingItems.Lacks(peer, id))) Deny(e, peer, e.Item.Id);
    }

    internal static void OnToss(ItemTossEvent e)
    {
        if (e.Canceled || Shown(e.Player) is not { } peer) return;
        if (BlocksToss(e.ItemId, id => MissingItems.Lacks(peer, id))) Deny(e, peer, e.ItemId);
    }

    internal static void OnEquip(PlayerEquippingEvent e)
    {
        if (e.Canceled || Shown(e.Player) is not { } peer) return;
        if (BlocksEquip(e.Change, id => MissingItems.Lacks(peer, id))) Deny(e, peer, 0);
    }

    internal static void OnCraft(CraftEvent e)
    {
        if (e.Canceled || !e.ByPlayer || Shown(e.Operator) is not { } peer) return;
        GameplayRecipe? recipe;
        try
        {
            recipe = Gameplay.Recipe(e.RecipeId);
        }
        catch (Exception ex) when (ex is KilnUnavailableException or InvalidOperationException)
        {
            return;  // no recipe table here: the craft is not judged
        }
        if (BlocksCraft(recipe, id => MissingItems.Lacks(peer, id))) Deny(e, peer, recipe!.Inputs.First(i => i.ItemId != 0 && MissingItems.Lacks(peer, i.ItemId)).ItemId);
    }

    internal static void OnTransfer(ContainerTransferEvent e)
    {
        if (e.Canceled || Shown(e.Player) is not { } peer) return;
        if (BlocksTransfer(e.ItemId, e.To == e.Player, e.ToSlot, e.Kind, id => MissingItems.Lacks(peer, id), slot => IsEquipmentSlot(e.Player, slot)))
            Deny(e, peer, e.ItemId);
    }

    private static bool IsEquipmentSlot(EntityId player, int slot)
    {
        try
        {
            return Items.Read(player) is { } bag && slot < bag.Slots.Count && bag.Slots[slot].Category == InventoryCategory.Equipment;
        }
        catch (Exception ex) when (ex is KilnUnavailableException or InvalidOperationException)
        {
            return false;
        }
    }

    // ---- the answer ----

    private static readonly Dictionary<(uint Peer, uint Item), DateTime> Logged = [];
    internal static Func<DateTime> Clock = static () => DateTime.UtcNow;

    private static void Deny(CancelableEvent e, NetPeer peer, uint item)
    {
        e.Cancel();
        var now = Clock();
        if (Logged.TryGetValue((peer.Id, item), out var at) && now - at < TimeSpan.FromSeconds(60)) return;
        if (Logged.Count > 256) Logged.Clear();
        Logged[(peer.Id, item)] = now;
        Backend.Current.Log(0, LogLevel.Info, item != 0
            ? $"gate: {peer.Name} can't use 0x{item:x8} (their game lacks it: it shows \"Missing mod item\")"
            : $"gate: {peer.Name} can't equip an item their game lacks (it shows \"Missing mod item\")");
    }
}
