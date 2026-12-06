# Items (Kiln.Items): part 2 of 2

## Items — Items in inventories: give and take (stacks and gear with a level and rarity), read an entity's inventory, and the game's item catalog.
- `static All { get; } -> IReadOnlyList<ItemInfo>` — Every item of the server world's registry, sorted by debug name; empty until the world has loaded its items (a few...
- `static ArmorAvailable { get; } -> bool` `0.2.12` — True when `Items.SetArmor` can act (capability `items.gear.armor`).
- `static Available { get; } -> bool` — True when the native service is loaded: capability `kiln.items` (`Capabilities.Why` says why not).
- `static CanTransact { get; } -> bool` — True when give/take can run (the service's program runs and its checks passed).
- `static CaptureSet(EntityId player) -> EquipmentSetCaptureResult` `0.2.4` — Reads all 20 equipment slots of `player` as an `EquipmentSet`: the item worn in each (`InstanceEquipment` for an...
- `static CheckedMovesAvailable { get; } -> bool` `0.2.28` — True when `Items.MoveChecked` works right now: moves work (capability `items.move`, and the kiln_items program runs...
- `static CheckedTakesAvailable { get; } -> bool` `0.2.39` — True when `Items.TakeChecked` works here: kiln.items (capability `kiln.items`), and this runtime's kiln.items takes...
- `static ContainerName(EntityId entity) -> string?` — The name a player gave an object with the Rename button (a chest, a station), or null when it has none.
- `const ContainerNameMaxBytes = 64 -> int` `0.2.13` — The most bytes of UTF-8 `Items.SetContainerName` takes: what the game's Rename field holds (64).
- `const ContainerNameMaxChars = 48 -> int` `0.2.13` — The most characters (Unicode code points) `Items.SetContainerName` takes: the game's Rename field's limit (48).
- `static ContainerNamesAvailable { get; } -> bool` — True when `Items.ContainerName` can read names on this game build (capability `items.names`).
- `static ContainerRenameAvailable { get; } -> bool` `0.2.13` — True when `Items.SetContainerName` can rename here now: capability `items.rename` (the game build's rename is...
- `static Description(ItemId item) -> string?` `0.2.22` — The item's description in the player's game language: `Items.DescriptionIn` with `null`.
- `static DescriptionIn(ItemId item, string? language) -> string?` `0.2.22` — The item's description in `language` without the game's markup: a game item's from the game's own text table of that...
- `static DisplayName(ItemId item) -> string?` `0.2.7` — The item's name for players (since 0.2.0-dev.29.15).
- `static DisplayNameIn(ItemId item, string? language) -> string?` `0.2.22` — The item's name in `language` (a key the game ships, `"de-de"`; null: the player's game language), as...
- `static Equip(EntityId player, SlotId from, EquipmentSlot? slot = null, EquipOptions options = EquipOptions.None, EntityId itemEntity = default(EntityId)) -> Task<EquipResult>` `0.2.2` — Puts an item a player has on: the stack in `from` (a slot of the player's own inventories) goes into the equipment...
- `static EquipLayout(EntityId player, GearLayout layout, EquipOptions options = EquipOptions.None) -> Task<GearLayoutResult>` `0.2.34` — Changes `player`'s gear and the player's own backpack and storage cells to `layout` in one inventory transaction...
- `static Equipped(EntityId player, EquipmentSlot slot) -> ItemInstanceRef` — The item `player` wears or holds in an equipment slot.
- `static EquipSet(EntityId player, EquipmentSet set, EquipOptions options = EquipOptions.None) -> Task<EquipmentSetResult>` `0.2.4` — Changes `player`'s equipment to `set` in one inventory transaction: every slot the set names changes, or none does...
- `static EquipSet(EquipmentSetPlan plan, EquipOptions options = EquipOptions.None) -> Task<EquipmentSetResult>` `0.2.4` — Applies a plan of `Items.PlanSet`: the set it was made for, checked against the snapshot it holds (anything that...
- `static FindInventories(InventoryKinds kinds = InventoryKinds.Containers) -> IReadOnlyList<EntityId>` — Entities with an initialized inventory of these kinds (one pass over the world's entities).
- `static FindInventoryOwners(InventoryKinds kinds = InventoryKinds.Containers) -> IReadOnlyList<InventoryOwnerInfo>` `0.2.17` — The entities with an initialized inventory of these kinds, as `Items.FindInventories` finds them (the same flags...
- `static GearOf(ItemInstanceRef item) -> GearState?` `0.2.12` — One item's rarity, enhancements, level and durability now, as the server's world has them; null when the item is...
- `static GearOptionsAvailable { get; } -> bool` — This build supports `Gear.Unlocked` and `Gear.GemSlot` (capability `items.pide_options`; a give with them is...
- `static GearReadAvailable { get; } -> bool` `0.2.12` — True when `Items.GearOf` can read (capability `items.gear.read`).
- `static GearWriteAvailable { get; } -> bool` `0.2.12` — True when `Items.SetRarity`, `Items.SetEnhancements` and `Items.SetLevel` can write (capability `items.gear.write`).
- `static Get(ItemId id) -> ItemInfo?` — The item with this id, or null.
- `static Give(EntityId target, ItemId item, int count = 1, Gear? gear = null, GiveOptions options = GiveOptions.None, SlotId? slot = null) -> Task<ItemsResult>` — Puts `count` x `item` into `target`'s inventory (a player, chest, villager): stacks are topped up first, then empty...
- `static Give(EntityId target, string item, int count = 1, Gear? gear = null, GiveOptions options = GiveOptions.None) -> Task<ItemsResult>` — Give by name or id (see `Items.Lookup`); an unknown name completes with `ItemsStatus.UnknownItem`.
- `static GiveEquip(EntityId player, ItemId item, int count, EquipmentSlot slot, GiveEquipOptions? options = null) -> Task<EquipResult>` `0.2.15` — Creates one stack straight into an empty or occupied equipment slot, atomically.
- `static GiveEquipAvailable { get; } -> bool` `0.2.15` — Whether give-and-equip can run in this server session.
- `static GiveRecipeResult(EntityId target, uint recipeId, int count = 1, GiveOptions options = GiveOptions.None) -> Task<ItemsResult>` — Creates the outputs of a recipe in `target`'s inventory through the game's own recipe result function, exactly as...
- `static Held(EntityId player) -> ItemInstanceRef` — The item in `player`'s hand: what the running action uses, else the selected action-bar slot (as the game picks it).
- `const InventoryKindsCapability = "items.inventory_kinds" -> string` `0.2.17` — The capability row of `Items.FindInventoryOwners`: the kiln.items.inventory_kinds table is here.
- `static Lookup(string nameOrId) -> ItemInfo?` — Finds an item by id ("0x2b0cf1d5", "722268629"), debug name ("Material_T1_Wood_Logs") or display name ("Wood Logs")...
- `const MaxScale = 100 -> double` `0.2.12` — The highest power or armour multiplier.
- `const MinScale = 0.01 -> double` `0.2.12` — The lowest power or armour multiplier.
- `static Move(EntityId from, SlotId slot, EntityId to, int count = 0, MoveOptions options = MoveOptions.None, SlotId? toSlot = null) -> Task<MoveResult>` — Moves a stack, or part of it, from one inventory to another and keeps its state: a piece of gear arrives with its...
- `static MoveAll(EntityId from, EntityId to, MoveOptions options = MoveOptions.None) -> Task<MoveResult>` — Runs the game's own move all from `from` into `to`: every stack that fits.
- `static MoveChecked(EntityId from, InventorySlot expected, EntityId to, int count, InventorySlot? destination = null) -> Task<MoveResult>` `0.2.28` — Moves `count` items of a slot only while it still holds what a read saw, and, with `destination`, only into exactly...
- `static MoveMarksAvailable { get; } -> bool` `0.2.40` — True when reads carry move marks here (`InventorySlot.MoveMark`) and `Items.TakeChecked` refuses an item that moved...
- `static MovesAvailable { get; } -> bool` — True when moves work right now (capability `items.move`, and the kiln_items program runs in the server world)...
- `static MovesWithinAvailable { get; } -> bool` `0.2.39` — True when `Items.MoveWithin` works right now: moves work (capability `items.move`, and the kiln_items program runs...
- `static MoveWithin(EntityId owner, InventorySlot expected, InventorySlot destination, int count, MoveOptions options = MoveOptions.None) -> Task<MoveResult>` `0.2.39` — Moves `count` items from one slot of an owner's inventories to another slot of the same owner, as a player's drag...
- `static PickupMovesAvailable { get; } -> bool` `0.2.39` — True when `MoveOptions.AsPickup` works right now: moves work (`Items.MovesAvailable`) and this runtime's kiln.items...
- `static PlanSet(EntityId player, EquipmentSet set) -> EquipmentSetPlanResult` `0.2.4` — Checks `set` against a snapshot of `player`'s inventory taken now and returns the plan: the game's equip and unequip...
- `static PowerAvailable { get; } -> bool` `0.2.12` — True when `Items.SetPower` can act (capability `items.gear.power`).
- `static QuickStack(EntityId from, EntityId to, MoveOptions options = MoveOptions.None) -> Task<MoveResult>` — Runs the game's own quick stack from `from` into `to`: every stack of `from` that `to` already holds a stack of...
- `static RarityOf(ItemInstanceRef item) -> ItemRarity?` `0.2.12` — The item's rarity now (the game's itemRarityOf: its enhancement slots - 1, or its type's rarity when it has none)...
- `static Read(EntityId entity) -> InventoryContents?` — The inventory of `entity`, or null when it has none (or it does not exist).
- `static ReceivedEventsAvailable { get; } -> bool` `0.2.39` — True when `ItemsReceivedEvent` can be posted here: kiln.items reads the game's inventory commit on this build...
- `static RegisterPlayerStorage(string key, int slots, StorageFilter filter, StorageDeath death = StorageDeath.Keep) -> PlayerStorage` `0.2.16` — Registers a storage every player of the server world gets: a quiver, a spellbook, an extra bag.
- `static Replace(EntityId owner, ItemInstanceRef old, ItemId item, int count = 1, Gear? gear = null, GiveOptions options = GiveOptions.None) -> Task<ItemsResult>` `0.2.39` — Gives `item` in place of one particular item, in one transaction: `old` is taken out of its slot in `owner`'s...
- `static ReplacesAvailable { get; } -> bool` `0.2.39` — True when `Items.Replace` works here: kiln.items (capability `kiln.items`) with item instances (capability...
- `static ResultPeekAvailable { get; } -> bool` — The runtime can observe inventory commits before their next-step callbacks.
- `static ScopeOf(EntityId player) -> EquipmentSetScope?` `0.2.34` — The scope of `player`'s session now (this process, this server world, this life of the player), for an `GearLayout`...
- `static Search(string text, int max = 25) -> IReadOnlyList<ItemInfo>` — Items whose debug or display name contains `text` (ignoring case).
- `static SetArmor(ItemInstanceRef item, double scale) -> GearValuesResult` `0.2.12` — Multiplies the armour one worn item adds to its wearer (its type's armour at its level and that of its unlocked...
- `static SetContainerName(EntityId entity, string name) -> Task<bool>` `0.2.13` — Renames a container the way a player's Rename button does, through the game's own rename on the server: the name...
- `static SetDurabilityMax(ItemInstanceRef item, int? max, GearWriteOptions? options = null) -> Task<GearResult>` `0.2.12` — Sets one item's max durability in place, keeping its current durability at the same share (a half-worn item stays...
- `static SetEnhancements(ItemInstanceRef item, int unlocked, GearWriteOptions? options = null) -> Task<GearResult>` `0.2.12` — Sets how many of an item's enhancement slots are unlocked, as the workbench does without its cost: each unlocked...
- `static SetLevel(ItemInstanceRef item, int level, GearWriteOptions? options = null) -> Task<GearResult>` `0.2.12` — Sets an item's level, the unlocked enhancements included (the level the game shows).
- `static SetPower(ItemInstanceRef item, double scale) -> GearValuesResult` `0.2.12` — Multiplies one item's power: the damage of its swings, shots and casts (the game computes an item's power when an...
- `static SetRarity(ItemInstanceRef item, ItemRarity rarity, GearWriteOptions? options = null) -> Task<GearResult>` `0.2.12` — Sets an item's rarity in place: the same item entity, its item data and affixes stay on it.
- `static SetToolWearPerDebit(ItemId tool, int perDebit) -> ToolWearResult` `0.2.3` — Sets what each of the game's debits costs `tool`: a hit that debits the weapon, a projectile spawned with it.
- `static ShownAs(ItemId item) -> ItemId` `0.2.34` — The item the game shows for `item` in an inventory, a tooltip and the hotbar (since 0.2.0-dev.32.1): the item...
- `static SourceOriginsAvailable { get; } -> bool` `0.2.40` — True when `ItemsReceivedEvent.SourceOrigin` can say `SourceOrigin.Mod` here: received events are available...
- `static Status() -> ItemsServiceStatus?` — The service's state, or null when it is not loaded.
- `static Status3() -> ItemsV3Status?` — The v3 parts' state (moves, names, transfer hooks, counters), or null on an older runtime.
- `static Take(EntityId target, ItemId item, int count = 1, SlotId? from = null, bool exactSlot = false, EntityId? itemEntity = null, bool dryRun = false) -> Task<ItemsResult>` — Takes `count` x `item` out of `target`'s inventory, all or nothing.
- `static TakeChecked(EntityId target, InventorySlot slot, bool dryRun = false) -> Task<ItemsResult>` `0.2.39` — Takes everything in one slot as read, as `Items.TakeSlot` does, but never destroys a socketed gem: kiln.items reads...
- `static TakeSlot(EntityId target, InventorySlot slot, bool dryRun = false) -> Task<ItemsResult>` — Takes everything in one slot as read (exact slot, the same item entity for gear).
- `static TextTags(ItemId item) -> ItemTextTags?` `0.2.22` — The loca tag ids of a game item type's texts (name, caption, description, lore), read from its `ItemInfo`: look them...
- `static ToolWearStatus(ItemId tool) -> ToolWearState` `0.2.3` — What one debit of `tool` costs now, whose rule that is, and whether a rule can be set here.
- `static TryGetResult(Task<ItemsResult> transaction, out ItemsResult? result) -> bool` — Observes the result of a Give/Take task, including an inventory commit whose normal callback has not yet run.
- `static Unequip(EntityId player, EquipmentSlot slot, EquipOptions options = EquipOptions.None) -> Task<EquipResult>` `0.2.2` — Takes off what `player` wears or holds in `slot`: the game's own unequip moves it into a free slot of the backpack.
- `static UpgradeAvailable { get; } -> bool` `0.2.12` — True when `Items.UpgradeRarity` can run (capability `items.gear.upgrade`).
- `static UpgradeRarity(EntityId player, ItemInstanceRef item, RarityUpgradeRule rule, UpgradeOptions? options = null) -> Task<UpgradeResult>` `0.2.12` — Raises an item's rarity by one step of `rule`, in place: the item gets its next enhancement slot (locked: the player...
- `static UpgradeRarity(EntityId player, ItemInstanceRef item, string rule, UpgradeOptions? options = null) -> Task<UpgradeResult>` `0.2.12` — As `Items.UpgradeRarity`, with a rule a mod defined as a block (`RarityUpgradeBlock`, `rarityUpgrades` in...
- `static ValuesOf(ItemInstanceRef item) -> GearValues?` `0.2.12` — One item's power and armour multipliers and the values Kiln keeps for it through loads; null when the item is gone...

## Items.Fuel — Water in containers: watering cans, water pouches, the water pump, barrels and wells.
- `static Add(EntityId container, int units, bool dryRun = false) -> Task<FuelResult>` — Adds `units` (negative: takes) to `container`'s water.
- `static Available { get; } -> bool` — True when the native service has the water functions and they resolved on this game build (capability `items.fuel`)...
- `static Fill(EntityId container, bool dryRun = false) -> Task<FuelResult>` — Fills `container` to its max.
- `static FillAll(EntityId holder, ItemId item = default(ItemId), bool dryRun = false) -> Task<FuelResult>` — Fills every water container in `holder`'s inventories (a player's backpack, action bars and equipment, a chest)...
- `static FillAll(EntityId holder, IEnumerable<ItemId> items, bool dryRun = false) -> Task<FuelResult>` — Fills every water container of the given items in `holder`'s inventories, one request per item (an empty list: every...
- `static KeepFull(EntityId entity, ItemId item = default(ItemId), bool inventories = true) -> FuelKeep` — Keeps water containers full (`Fuel.Refill` with `FuelRefill.Full`).
- `static Read(EntityId container) -> FuelLevel?` — The water `container` holds (an item entity, a barrel, a well), or null when it holds none.
- `static Refill(EntityId entity, FuelRefill policy, ItemId item = default(ItemId), bool inventories = true) -> FuelKeep` — A refill policy: every sim step, after the game's own fill and pour, the containers get water back as `policy` says...
- `static Set(EntityId container, int units, bool dryRun = false) -> Task<FuelResult>` — Sets `container`'s water to `units` (clamped to 0..max).
- `static SetAll(EntityId holder, int units, ItemId item = default(ItemId), bool dryRun = false) -> Task<FuelResult>` — Sets every water container in `holder`'s inventories to `units` (each clamped to its max), only those of `item` when...
- `const UnitsPerCharge = 64 -> int` — Units per charge (the game's `waterChargeAmount`).

## Items.PlayerStorages `0.2.16` — Every mod's player storages: what a player has (registered and parked) and the return of parked items.
- `static Of(EntityId player) -> IReadOnlyList<PlayerStorageInfo>` — Every storage key of `player`: the registered ones (any state) and those whose items wait parked, sorted by key...
- `static ReturnOrphans(EntityId player, string fullKey, OrphanTarget target) -> Task<MoveResult>` — Puts every parked item of storage `fullKey` back into the game: into `player`'s backpack (as far as there is room)...

## Items.Transfers — Rules and events for the game's quick stack and move all: what a player does with the R key or a Quick Stack Station, what `Items.QuickStack` and `Items.MoveAll` do...
- `static Available { get; } -> bool` — True when the rules work here: the hooks can be installed on this game build (capability `items.transfer`) and...
- `static Deny(EntityId container, TransferKinds kinds = TransferKinds.Any) -> TransferRule` — A transfer into or out of `container` does not run (the caller is told it moved nothing).
- `static Keep(SlotId slot, TransferKinds kinds = TransferKinds.Any) -> TransferRule` — The stack in `slot` stays where it is while it lies in the source inventory of a transfer (a locked slot), and in...
- `static KeepItem(ItemId item, EntityId owner = default(EntityId), TransferKinds kinds = TransferKinds.Any) -> TransferRule` — Stacks of `item` stay in the source inventory of a transfer, and in their slots when the game sorts that inventory...
- `static ParseAction(ReadOnlySpan<byte> payload) -> ClientTransfer?` — Reads the payload of a client's `inventoryTransferAction` (32 bytes: the 4-byte version, source and target entity...
- `static SortKeepsAvailable { get; } -> bool` `0.2.34` — True when the game's sort (Sort Inventory) leaves the stacks of `Transfers.Keep` and `Transfers.KeepItem` rules in...
- `static Status() -> ItemsV3Status?` — The hooks' and rules' state, counters included.

## ItemSelection `0.2.33` — One slot of one inventory owner, as it was read, chosen to pay a cost: the slot must still hold exactly this when the cost runs (the same item, the same count, and...
- `ItemSelection(EntityRef InventoryOwner, SlotId Slot, ItemId ExpectedItem, int ExpectedCount, ItemInstanceRef Instance)`
- `ExpectedCount { get; init; } -> int` — How many it holds (1 for gear).
- `ExpectedItem { get; init; } -> ItemId` — The item the slot holds.
- `Instance { get; init; } -> ItemInstanceRef` — Gear: the item as one particular item (its stamped ref, `InventorySlot.Ref`); `ItemInstanceRef.None` for a plain stack.
- `InventoryOwner { get; init; } -> EntityRef` — Whose inventories the slot belongs to (a player's session entity, a chest).
- `IsStack { get; } -> bool` — True for a plain stack (no item entity): what `ItemCosts.Take` pays from.
- `static Of(EntityRef owner, InventorySlot slot) -> ItemSelection` — The selection of `slot` as it was read from `owner`'s inventory (`Items.Read`).
- `Slot { get; init; } -> SlotId` — The slot.

## ItemsGivenEvent — Kiln.Items gave items (see `ItemsTransactionEvent`).

## ItemsReceivedEvent `0.2.39` — Items entered a player's inventories: a pickup, a container take, crafting output, a trade or a reward, a mod's `Items.Give` or `Items.Move`, whatever put them there.
- `Count { get; } -> int` — How many arrived (for that player in that transaction; a piece of gear: 1).
- `DisplayName { get; } -> string` — The item's name for players, as `ItemInfo.DisplayName` gives it (the game's text, Kiln's shipped name, a mod's name...
- `DisplayNameSource { get; } -> DisplayNameSource` — Where `ItemsReceivedEvent.DisplayName` comes from.
- `Info { get; } -> ItemInfo?` — The item from the catalog (null when unknown).
- `Item { get; } -> ItemId` — The item.
- `ItemEntity { get; } -> EntityId` — The item entity of a piece of gear (the one the commit created, for new gear); none for a plain stack.
- `Kind { get; } -> ReceivedKind` — Where they came from.
- `Level { get; } -> int?` — The gear's level as Kiln read it when posting; null for a plain stack or when it could not be read...
- `Mod { get; } -> string?` — The id of the mod whose Kiln call put them there (`Items.Give`, `Items.Move`, ...), "kiln" for Kiln's own work; null...
- `Pickup { get; } -> bool` — True when the game sent its own pickup notice for them, as for any pickup: its PickupEvent (Kiln.Gameplay's...
- `Player { get; } -> EntityId` — The player who received the items.
- `Rarity { get; } -> ItemRarity?` — The gear's rarity as Kiln read it when posting; null for a plain stack or when it could not be read.
- `Ref { get; } -> ItemInstanceRef` — The piece of gear as one particular item (its entity and stamp); `ItemInstanceRef.None` for a plain stack or while...
- `Replaces { get; } -> ItemInstanceRef` — The one particular item these took the place of (its entity, stamp and item), when a mod gave them with...
- `ReplacesDisplayName { get; } -> string` — The name of the item `ItemsReceivedEvent.Replaces` names, as `ItemInfo.DisplayName` gives it; "Nothing" when it...
- `Slot { get; } -> SlotId` — The slot they arrived in (for items spread over several slots, the first).
- `Source { get; } -> EntityId` — The holder they were taken from (`ReceivedKind.Inventory`), the entity the game named (`ReceivedKind.World`...
- `SourceMod { get; } -> string?` `0.2.40` — The mod whose spawn made the source when `ItemsReceivedEvent.SourceOrigin` is `SourceOrigin.Mod`: the id the spawn...
- `SourceOrigin { get; } -> SourceOrigin` `0.2.40` — Who made the loose entity the items were picked up from (`ReceivedKind.World`): `SourceOrigin.Mod` when a Kiln spawn...
- `Step { get; } -> ulong` — The sim step the transaction committed in.

## ItemsResult — What a give or take did.
- `ItemsResult(ItemsStatus Status, EntityId Entity, ItemId Item, int Requested, int Done, IReadOnlyList<ItemChange> Changes, string Message, int GameError, int Steps, bool DryRun)`
- `Changes { get; init; } -> IReadOnlyList<ItemChange>` — The slots it changed, with the amount in each.
- `Done { get; init; } -> int` — How many were given or taken (a dry run: how many would be).
- `DryRun { get; init; } -> bool` — True when it was a dry run: nothing changed, the result says what would have.
- `Entity { get; init; } -> EntityId` — The inventory owner (player, chest, NPC) it ran on.
- `GameError { get; init; } -> int` — The game's own error code when its transaction returned one (`ItemsStatus.Refused`); 0 otherwise.
- `Item { get; init; } -> ItemId` — The item asked for.
- `Message { get; init; } -> string` — Why it failed or fell short, in words; empty when there is nothing to add.
- `Ok { get; } -> bool` `0.2.33` — Everything requested was given / taken (`ItemsStatus.Done`), as every Kiln result's Ok says (`IKilnResult`); a...
- `Reason { get; } -> string?` `0.2.33` — Why it was not `ItemsResult.Ok`: the status and the message; null when Ok.
- `Requested { get; init; } -> int` — How many were asked for.
- `Status { get; init; } -> ItemsStatus` — How it ended.
- `Steps { get; init; } -> int` — How many sim steps passed between the request and the transaction.
- `Succeeded { get; } -> bool` — Something was given / taken (or would be, in a dry run).

## ItemsServiceStatus — State of the kiln.items service.
- `ItemsServiceStatus(bool Transactions, bool Read, bool Catalog, int Program, int Pending, int Items, ulong Committed, ulong RolledBack, ulong ProgramUpdates, string Detail)`
- `Catalog { get; init; } -> bool` — True when the item catalog is loaded.
- `Committed { get; init; } -> ulong` — Transactions committed so far.
- `Detail { get; init; } -> string` — The reason when `ItemsServiceStatus.Transactions` is false; empty otherwise.
- `Items { get; init; } -> int` — How many items the catalog holds.
- `Pending { get; init; } -> int` — Requests waiting for the program.
- `Program { get; init; } -> int` — The state of the kiln.items program in the server world: 0 not registered, 1 waiting for the world, 2 registered but...
- `ProgramUpdates { get; init; } -> ulong` — How many times the program has run.
- `Read { get; init; } -> bool` — True when `Items.Read` and `Items.FindInventories` work.
- `RolledBack { get; init; } -> ulong` — Transactions rolled back so far.
- `Transactions { get; init; } -> bool` — True when give and take can run.

## ItemsStatus — How a give, take, move or water write ended.
enum: Done, Partial, NoRoom, NotEnough, NoInventory, UnknownItem, SlotChanged, Refused, Unavailable, Dropped, Filtered `0.2.16`, GemSocketed `0.2.39`, Invalid

## ItemsTakenEvent — Kiln.Items took items (see `ItemsTransactionEvent`).

## ItemsTransactionEvent — Base of `ItemsGivenEvent` and `ItemsTakenEvent`: a Kiln.Items transaction finished with something moved (Done or Partial, not a dry run).
- `Count { get; } -> int` — How many were given / taken.
- `Info { get; } -> ItemInfo?` — The item from the catalog (null when unknown).
- `Item { get; } -> ItemId` — The item that was given or taken.
- `Origin { get; } -> string` — Id of the mod that asked ("kiln" outside mod code).
- `Result { get; } -> ItemsResult` — The result of the transaction.
- `Target { get; } -> EntityId` — The inventory owner (player, chest, NPC).

## ItemsV3Status — State of kiln.items' v3 parts.
- `ItemsV3Status(bool Moves, bool Names, bool TransferHooks, bool HooksInstalled, int Rules, int Handlers, int Reporters, ulong TransfersSeen, ulong TransfersCanceled, ulong MovesDone, int NamesFound, string Detail)`
- `Detail { get; init; } -> string` — The reason when a part is off; empty otherwise.
- `Handlers { get; init; } -> int` — Active native transfer handlers.
- `HooksInstalled { get; init; } -> bool` — True when they are installed (a rule or handler was registered once).
- `Moves { get; init; } -> bool` — True when `Items.Move`, `Items.QuickStack` and `Items.MoveAll` work.
- `MovesDone { get; init; } -> ulong` — Move requests that moved something.
- `Names { get; init; } -> bool` — True when `Items.ContainerName` works on this game build.
- `NamesFound { get; init; } -> int` — Container name lookups that found a name.
- `Reporters { get; init; } -> int` — Active listeners of transfer reports.
- `Rules { get; init; } -> int` — Active transfer rules.
- `TransferHooks { get; init; } -> bool` — True when the quick stack and move all hooks can be installed.
- `TransfersCanceled { get; init; } -> ulong` — How many of those a rule or handler canceled.
- `TransfersSeen { get; init; } -> ulong` — Calls of the game's quick stack and move all since the hooks went in.

## ItemTextTags `0.2.22` — The loca tag ids of an item type's texts: FNV-1a-32 of the `keen::ItemInfo` LocaTag GUIDs (the ids `Texts.TagOf` and the game's tables use), 0 where the item has none.
- `ItemTextTags()`
- `ItemTextTags(uint Name, uint Caption, uint Description, uint Lore)`
- `Caption { get; init; } -> uint` — The line under the name (`ItemInfo.caption`).
- `Description { get; init; } -> uint` — The description (`ItemInfo.description`).
- `Lore { get; init; } -> uint` — The lore text (`ItemInfo.lore`).
- `Name { get; init; } -> uint` — The name (`ItemInfo.name`).

## MoveChange — One piece of a move's ledger: `MoveChange.Amount` of `MoveChange.Item` left `MoveChange.From` and arrived in `MoveChange.To`.
- `MoveChange()`
- `MoveChange(SlotId From, SlotId To, ItemId Item, int Amount, EntityId ItemEntity)`
- `Amount { get; init; } -> int` — How many moved.
- `From { get; init; } -> SlotId` — The slot the items left.
- `Item { get; init; } -> ItemId` — The item that moved.
- `ItemEntity { get; init; } -> EntityId` — The item entity of a piece of gear that moved whole; none for a plain stack.
- `Ref { get; init; } -> ItemInstanceRef` — The item entity that moved, as one particular item: it moves whole, stamp and all, so this equals its `Ref` in a...
- `To { get; init; } -> SlotId` — The slot they arrived in.

## MoveKind — What a mod can move: one stack, the game's quick stack, or its move all.
enum: Stack, QuickStack, All

## MoveOptions — Options of a move (`Items.Move`, `Items.QuickStack`, `Items.MoveAll`).
enum: None, DryRun, Equipped, ActionBar, Silent, AsPickup `0.2.39`

## MoveResult — What a move did.
- `MoveResult(ItemsStatus Status, MoveKind Kind, EntityId From, EntityId To, int Requested, int Done, int Stacks, IReadOnlyList<MoveChange> Changes, string Message, int GameError, bool Canceled, int Steps, bool DryRun)`
- `Canceled { get; init; } -> bool` — True when a transfer rule or handler canceled the game's quick stack or move all.
- `Changes { get; init; } -> IReadOnlyList<MoveChange>` — The moves, slot by slot (the first ones only; `MoveResult.Done` counts them all).
- `Done { get; init; } -> int` — How many items moved (a dry run: how many would).
- `DryRun { get; init; } -> bool` — True when nothing moved: the result says what would.
- `From { get; init; } -> EntityId` — The inventory owner the items left.
- `GameError { get; init; } -> int` — The game's own error code when it refused; 0 otherwise.
- `Kind { get; init; } -> MoveKind` — Which move it was.
- `Message { get; init; } -> string` — Why it failed or fell short, in words; empty when it went through.
- `Requested { get; init; } -> int` — A stack move: the count asked for (the stack's size when none was given).
- `Stacks { get; init; } -> int` — How many source stacks gave something.
- `Status { get; init; } -> ItemsStatus` — How the move ended; see the type's summary.
- `Steps { get; init; } -> int` — How many sim steps passed between the request and the move.
- `Succeeded { get; } -> bool` — Something moved (or would, in a dry run).
- `To { get; init; } -> EntityId` — The inventory owner they went to.

## OrphanTarget `0.2.16` — Where `PlayerStorages.ReturnOrphans` puts parked items.
- `static Backpack { get; } -> OrphanTarget` — The player's backpack (as far as there is room).
- `Container { get; } -> EntityId` — The container; none for the backpack.
- `Equals(OrphanTarget other) -> bool`
- `static Into(EntityId container) -> OrphanTarget` — An inventory owner: a chest, a station.
- `IsBackpack { get; } -> bool` — The player's backpack.
- `static operator !=(OrphanTarget left, OrphanTarget right) -> bool`
- `static operator ==(OrphanTarget left, OrphanTarget right) -> bool`

## PerkSlot `0.2.12` — One of an item's five enhancement slots (the game's perk slots: one per rarity, Common's first).
- `PerkSlot(int Index, bool Available, bool Unlocked, bool TypeHasSlot)`
- `Available { get; init; } -> bool` — The item has this slot now (its rarity reaches it): the player can unlock it at the workbench.
- `Index { get; init; } -> int` — 0 to 4: the slot of the rarity with this value (0 Common ..
- `TypeHasSlot { get; init; } -> bool` — The item's type has a perk up to this slot (the slot is at or below the type's last filled perk slot; a rare gap...
- `Unlocked { get; init; } -> bool` — The slot is unlocked: its perk acts, and it counts one level.

## PlayerEquippingEvent `0.2.4` — A player is about to change equipment: one slot (`SingleEquipmentChange`), the game's collection swap (`CollectionEquipmentChange`), or a Kiln set (`SetEquipmentChange`).
- `PlayerEquippingEvent(DecisionId id, EventEntityKey player, EquipmentChange change, bool priorCanceled, string? priorCanceledBy)` — Makes the event (Kiln posts it; a mod has no reason to).
- `Change { get; } -> EquipmentChange` — What would change.
- `Id { get; } -> DecisionId` — The decision; the same id is on the input's `PlayerClientActionEvent` and on its `DecisionCompletedEvent`.
- `Involves(EntityId entity) -> bool` — Whether the event is about `entity`: the player, the item instance or the inventory a selection comes from, the...
- `Player { get; } -> EntityId` — The player.
- `PlayerKey { get; } -> EventEntityKey` — Which life of the player.
- `PriorCanceled { get; } -> bool` — True when a `PlayerClientActionEvent` handler of the same input canceled it already.
- `PriorCanceledBy { get; } -> string?` — The mod that canceled it there; null when none did.

## PlayerStorage `0.2.16` — One storage a mod registered (`Items.RegisterPlayerStorage`): every player of the server world has one.
- `Activate(EntityId player, int index) -> Task<EquipResult>` — Makes the arrows or spell in slot `index` the player's active ammunition through the backpack: the stack moves into...
- `static Available { get; } -> bool` — Whether player storage works on this game build (capability `items.storage`)...
- `const Capability = "items.storage" -> string` — The capability row of player storage: `items.storage`.
- `Death { get; } -> StorageDeath` — What happens to its items when the player dies.
- `EntityOf(EntityId player) -> EntityId` — The storage's inventory owner for `player` (use it with Kiln.Items' calls), or none while it is not ready.
- `Filter { get; } -> StorageFilter` — What it takes.
- `FullKey { get; } -> string` — "\<mod id>:\<key>": the storage's name in saves, logs and `PlayerStorages`.
- `IsReady(EntityId player) -> bool` — The storage is restored for `player` and takes items.
- `Key { get; } -> string` — The key the mod gave.
- `Read(EntityId player) -> InventoryContents?` — What the storage holds for `player` (`Items.Read` of `PlayerStorage.EntityOf`), or null while it is not ready.
- `Retrieve(EntityId player, int index, int count = 0, EntityId to = default(EntityId)) -> Task<MoveResult>` — Moves the stack in slot `index` (or `count` of it) out of the storage into `player`'s backpack, or into `to` (a...
- `Slot(EntityId player, int index) -> SlotId` — Slot `index` (0 to `PlayerStorage.Slots` - 1) of the storage for `player`, or none while it is not ready.
- `Slots { get; } -> int` — How many slots it has (1 to 64).
- `Status(EntityId player) -> PlayerStorageStatus` — Where the storage stands for `player`.
- `Store(EntityId player, SlotId from, int count = 0) -> Task<MoveResult>` — Moves a stack (or `count` of it) from `player`'s inventory into the storage: `Items.Move`, with Kiln's choice of slot.

## PlayerStorage.Client `0.2.16` — The player's own read-only copy of their storages on their game: rows the server sends the storage's owner (never another player) when a storage changes, so a mod's...
- `static Available { get; } -> bool` — Whether the client copy works here (capability `items.storage.client`: Kiln's network channel is open).
- `const Capability = "items.storage.client" -> string` — The capability row of the client copy: `items.storage.client`.
- `static ProvideAmmo(string fullKey, AmmoKinds kinds, PlayerStorageAmmoOptions? options = null) -> PlayerStorageAmmoProvider` — Shows the arrows and spells of your mod's storage `fullKey` in the HUD's ammunition and spell lists (`Ui.AmmoList`...
- `static Rows(string fullKey) -> IReadOnlyList<PlayerStorageRow>` — The local player's rows of storage `fullKey` (`PlayerStorage.FullKey`), by slot: one per slot that holds something.

## PlayerStorageAmmoOptions `0.2.16` — How `Client.ProvideAmmo` shows a storage's ammunition and what a pick does.
- `Activate { get; init; } -> bool` — A pick swaps the chosen stack into the backpack and equips it there, then tries to return the stack this storage...
- `Replace { get; init; } -> bool` — The storage's rows instead of the game's own rows (the HUD list's Replace mode); default false: after the game's...

## PlayerStorageAmmoProvider `0.2.16` — A storage's ammunition in the HUD's lists and the server half that takes its picks (`Client.ProvideAmmo`).
- `Active { get; } -> bool` — False once disposed.
- `Dispose() -> void` — Ends both halves: the rows leave the HUD at the next UI frame, and this server takes no more picks of the storage.
- `FullKey { get; } -> string` — The storage's full key.
- `Kinds { get; } -> AmmoKinds` — The lists it provides for.
- `Options { get; } -> PlayerStorageAmmoOptions` — How it shows and what a pick does.
- `Shown { get; } -> bool` — This game shows the storage's rows in the HUD's lists (a game client where `ui.ammo.list` is on).
- `WhyNotShown { get; } -> string?` — Why the rows are not shown in this process (a dedicated server has no HUD; `ui.ammo.list` is off); null when they are.

## PlayerStorageClientChangedEvent `0.2.16` — The local player's client copy of a storage changed (`Client`): the server sent other rows, the storage went (its rows are then empty), or the game left the world.
- `Key { get; } -> string` — The storage's full key.
- `Rows { get; } -> IReadOnlyList<PlayerStorageRow>` — Its rows now.

## PlayerStorageDeathEvent `0.2.16` — A player died: what Kiln did with a storage's items (`StorageDeath`).
- `Items { get; } -> int` — Their items together.
- `Key { get; } -> string` — The storage's full key.
- `Moved { get; } -> int` — Stacks moved into the tombstone (0: kept).
- `Player { get; } -> EntityId` — The player.
- `Rule { get; } -> StorageDeath` — The storage's death rule.
- `To { get; } -> EntityId` — The tombstone; none when the storage kept everything.

## PlayerStorageInfo `0.2.16` — One key of a player's storages, any mod's (`PlayerStorages.Of`).
- `PlayerStorageInfo(string FullKey, bool Registered, int Slots, EntityId Holder, PlayerStorageStatus Status)`
- `FullKey { get; init; } -> string` — "\<mod id>:\<name>".
- `Holder { get; init; } -> EntityId` — The storage's inventory (none until restored).
- `Registered { get; init; } -> bool` — A loaded mod registered it.
- `Slots { get; init; } -> int` — The registration's slots (0 when unregistered).
- `Status { get; init; } -> PlayerStorageStatus` — Where it stands.

## PlayerStorageParkedEvent `0.2.16` — Items of a player's storage were parked: they wait, unchanged, in Kiln's copies (`PlayerStorageParkedEvent.Reason`).
- `Character { get; } -> Guid` — The game's CharacterId of the character.
- `Key { get; } -> string` — The storage's full key.
- `Player { get; } -> EntityId` — The player.
- `Reason { get; } -> PlayerStorageParkReason` — Why.
- `Stacks { get; } -> int` — Stacks parked.

## PlayerStorageParkReason `0.2.16` — Why a storage's items wait parked.
enum: Unregistered, Overflow, Filter, Requested, Stale, Locked, ReturnedOutsideKiln

## PlayerStorageRestoredEvent `0.2.16` — Kiln restored a player's storage of one key at the join (or when a mod registered it while the player was on): it is ready now.
- `Character { get; } -> Guid` — The game's CharacterId of the character.
- `Key { get; } -> string` — The storage's full key.
- `Live { get; } -> bool` — A registration while the player was on (not the join).
- `Paired { get; } -> bool` — The copy was saved together with exactly this character (see `PlayerStorageStatus.Paired`).
- `Player { get; } -> EntityId` — The player.
- `Revision { get; } -> long` — The copy's revision.
- `Source { get; } -> PlayerStorageSource` — The copy it came from.
- `Stacks { get; } -> int` — Stacks put back.

## PlayerStorageRow `0.2.16` — One slot of a storage in the client copy (`Client.Rows`): a picture of what the server holds, never authority.
- `PlayerStorageRow()`
- `PlayerStorageRow(string Key, int Index, ItemId Item, int Count, int Level, uint Flags)`
- `Count { get; init; } -> int` — How many (at least 1).
- `Flags { get; init; } -> uint` — The item's `AmmoKinds` as the server's item catalog has it: 1 (`AmmoKinds.Arrow`) for arrows, 2 (`AmmoKinds.Spell`)...
- `Index { get; init; } -> int` — The slot (0 to slots - 1), as `PlayerStorage.Slot` counts them.
- `Item { get; init; } -> ItemId` — The item.
- `Key { get; init; } -> string` — The storage's full key.
- `Level { get; init; } -> int` — Gear's level (0 for a plain stack).

## PlayerStorageSource `0.2.16` — Which copy a player's storages were restored from.
enum: None, New, Server, Client

## PlayerStorageState `0.2.16` — Where a player's storage stands.
enum: None, Waiting, Ready, Parked, Locked

## PlayerStorageStatus `0.2.16` — One player's storage of one key (`PlayerStorage.Status`).
- `PlayerStorageStatus(PlayerStorageState State, bool Paired, PlayerStorageSource Source, int Stacks, int Parked, int Quarantined, long Revision)`
- `Paired { get; init; } -> bool` — The restored copy was saved together with exactly the character the player brought (the safe case); false: Kiln took...
- `Parked { get; init; } -> int` — Records of this key waiting parked.
- `Quarantined { get; init; } -> int` — Records of this key Kiln could not use (an unknown item, a bad count or slot); kept, never deleted.
- `Restored { get; } -> bool` — The storage is restored and takes items.
- `Revision { get; init; } -> long` — The restored copy's revision.
- `Source { get; init; } -> PlayerStorageSource` — The copy it was restored from.
- `Stacks { get; init; } -> int` — Stacks in the storage now.
- `State { get; init; } -> PlayerStorageState` — Where it stands.

## RangedLayout `0.2.35` — A staff/bow selection (slot 12) inside a layout, not a worn-gear slot.
- `RangedLayout(ItemInstanceRef Selected, SlotId SelectedCell, ItemInstanceRef Incoming, SlotId Source, SlotId FinalCell, SlotId ReturnTo)`
- `static Clear(ItemInstanceRef selected, SlotId selectedCell, SlotId returnTo = default(SlotId)) -> RangedLayout` — Clears the selection, optionally returning the old weapon to returnTo.
- `FinalCell { get; init; } -> SlotId` — A linked backpack cell, never PlayerStorage; none clears the selection.
- `Incoming { get; init; } -> ItemInstanceRef` — The desired stamped item, or none to clear.
- `ReturnTo { get; init; } -> SlotId` — Optional return cell for the old weapon; none leaves it in place.
- `static Select(ItemInstanceRef selected, SlotId selectedCell, ItemInstanceRef incoming, SlotId source, SlotId finalCell, SlotId returnTo = default(SlotId)) -> RangedLayout` — Selects the incoming item at finalCell, returning the old item when returnTo is given.
- `Selected { get; init; } -> ItemInstanceRef` — The currently selected stamped item, or none.
- `SelectedCell { get; init; } -> SlotId` — Its raw selection cell, or none when nothing is selected.
- `Source { get; init; } -> SlotId` — The incoming item's cell (or its final cell when already there).

## RarityUpgradeRule `0.2.12` — The rule of a rarity upgrade: which items it takes, up to which rarity, and what each step costs.
- `AllowEmptySlot { get; init; } -> bool` — Give a rarity whose enhancement slot the item's type has no perk for (the slot exists and can be unlocked for a...
- `Durability { get; init; } -> DurabilityRule` — What happens to the item's durability (default `DurabilityRule.KeepRatio`: the game computes max durability again at...
- `Items { get; init; } -> IReadOnlyList<string>?` — The item types it takes: game names, `"other-mod:name"`, an item of the rule's mod by block name, or a pattern with...
- `Max { get; init; } -> ItemRarity` — The highest rarity it upgrades to (default Legendary, the game's highest).
- `Socket { get; init; } -> SocketRule` — What happens about a gem socket (default `SocketRule.Keep`).
- `Steps { get; init; } -> IDictionary<ItemRarity, UpgradeStep>` — The steps, by the rarity each reaches (Uncommon ..

## ReceivedKind `0.2.39` — Where received items came from (`ItemsReceivedEvent.Kind`).
enum: Unknown, Inventory, World, Created

## Replaced `0.2.15` — Where GiveEquip puts the equipment slot's previous stack.
enum: Backpack, Take

## SetEquipmentChange `0.2.4` — A Kiln set request (chapter 10): one decision for the whole set, never one per slot.
- `SetEquipmentChange(ulong ItemsTicket, InventorySnapshotToken Snapshot, EquipmentSet Set, bool DryRun)`
- `DryRun { get; init; } -> bool` — True: only checked, nothing is changed.
- `ItemsTicket { get; init; } -> ulong` — kiln.items' ticket of the request.
- `Set { get; init; } -> EquipmentSet` — The set.
- `Snapshot { get; init; } -> InventorySnapshotToken` — The snapshot the set is checked against.

## SingleEquipmentChange `0.2.4` — One slot: an equip (`SingleEquipmentChange.Selection` is what goes in) or an unequip (`SingleEquipmentChange.Selection` is what is in the slot now; `EmptyEquipment`...
- `SingleEquipmentChange(EquipmentChangeKind Operation, EquipmentSlot Slot, EquipmentSetSelection Selection)`
- `Operation { get; init; } -> EquipmentChangeKind` — `EquipmentChangeKind.Equip` or `EquipmentChangeKind.Unequip`.
- `Selection { get; init; } -> EquipmentSetSelection` — The item, read in the Pre of the event.
- `Slot { get; init; } -> EquipmentSlot` — The equipment slot.

## SlotId — One slot of an 8-slot inventory: the inventory entity and the slot index 0-7 (the game's InventorySlotId).
- `SlotId()`
- `SlotId(ulong Value)`
- `Index { get; } -> int` — The slot's index in its inventory, 0-7.
- `Inventory { get; } -> EntityId` — The inventory entity this slot belongs to.
- `IsNone { get; } -> bool` — True for the default value, which names no slot.
- `static Of(EntityId inventory, int index) -> SlotId` — The slot `index` (0-7) of the inventory entity `inventory`.
- `Value { get; init; } -> ulong` — The packed id: the inventory entity's id in the low 32 bits and the slot index (0-7) from bit 32.

## SocketRule `0.2.12` — What an upgrade does about a gem socket (`RarityUpgradeRule.Socket`).
enum: Keep, GameChance

## SourceOrigin `0.2.40` — Who made the loose entity a `ReceivedKind.World` pickup came from (`ItemsReceivedEvent.SourceOrigin`, since 0.2.0-dev.32.12).
enum: Unknown, Game, Mod

## StackEquipment `0.2.4` — A plain stack (no item entity): the item type, the inventory slot it is in, and how many it held when the decision was made.
- `StackEquipment(ItemId Item, SlotId Source, int ExpectedCount)`
- `ExpectedCount { get; init; } -> int` — The count read in Pre.
- `Item { get; init; } -> ItemId` — The item type.
- `Source { get; init; } -> SlotId` — The inventory slot of the stack.

## StorageDeath `0.2.16` — What happens to a storage's items when its player dies.
enum: Keep, Grave, FollowGame

## StorageFilter `0.2.16` — What items a player storage takes.
- `static Ammunition(AmmoKinds kinds) -> StorageFilter` — Ammunition of these kinds (what the game equips into the arrow or spell slot).
- `And(StorageFilter other) -> StorageFilter` — Only items both filters take.
- `static Any { get; } -> StorageFilter` — Any item.
- `static Categories(params ItemCategory[] categories) -> StorageFilter` — Items of these categories.
- `Equals(StorageFilter other) -> bool`
- `static Items(params ItemId[] items) -> StorageFilter` — Exactly these items.
- `NoItemEntities() -> StorageFilter` — The same filter, taking only items without an item entity: plain stackables, no gear.
- `static operator !=(StorageFilter left, StorageFilter right) -> bool`
- `static operator ==(StorageFilter left, StorageFilter right) -> bool`
- `static Where(Func<ItemInfo, bool> pick) -> StorageFilter` — Items `pick` says yes to, asked once per catalog item (see the remarks of `StorageFilter`): keep it a pure function...

## ToolDurabilityChangedEvent `0.2.3` — A tool with a rule lost durability to one of the game's debits.
- `Actor { get; } -> EntityId` — Whose action it was.
- `After { get; } -> int` — The durability after.
- `Before { get; } -> int` — The durability before.
- `Item { get; } -> ItemInstanceRef` — The tool: the item entity as it was when the debit happened.
- `Maximum { get; } -> int` — The tool's full durability.
- `OriginalDelta { get; } -> int` — What the game asked for: -1.
- `RequestedDelta { get; } -> int` — What the rule asked for: minus its cost.
- `Source { get; } -> ToolWearSource` — Which debit.
- `Step { get; } -> ulong` — The server step of the debit.

## ToolWearResult `0.2.3` — What `Items.SetToolWearPerDebit` answers.
- `Ok { get; init; } -> bool` — The rule is set.
- `Reason { get; init; } -> string` — Empty when set; else why not: `UnsupportedTool: ...` (a torch, a build tool, another kind of item)...
- `Rule { get; init; } -> ToolWearRule?` — The rule, to dispose.

## ToolWearRule `0.2.3` — A mod's rule for what one debit of a tool costs.
- `Dispose() -> void` — Takes the rule away.
- `Item { get; } -> ItemId` — The tool the rule is for.

## ToolWearRuleChangedEvent `0.2.3` — The rule in effect for a tool changed: set, replaced, taken away, or another mod's rule revealed.
- `After { get; } -> int?` — What it costs now.
- `AfterModId { get; } -> string?` — The mod whose rule is in effect now.
- `Before { get; } -> int?` — What a debit cost before.
- `BeforeModId { get; } -> string?` — The mod whose rule was in effect.
- `Generation { get; } -> ulong` — `ToolWearState.Generation` after the change: one more than the change before it, unless more than 1024 changes came...
- `Item { get; } -> ItemId` — The tool.

## ToolWearSource `0.2.3` — Which of the game's debits changed a tool's durability.
enum: WeaponHit, ProjectileSpawn

## ToolWearState `0.2.3` — What `Items.ToolWearStatus` answers: a copy that does not change.
- `DroppedEvents { get; init; } -> ulong` — Durability changes that were not reported because too many came at once, since the game started.
- `Generation { get; init; } -> ulong` — Grows by one with every change of any tool's rule in effect.
- `Ok { get; init; } -> bool` — A rule can be set for the tool here.
- `OwnerModId { get; init; } -> string?` — The mod whose rule is in effect.
- `Pending { get; init; } -> bool` — The game's items are not read yet: ask again.
- `PerDebit { get; init; } -> int?` — What one debit costs under the rule in effect.
- `Reason { get; init; } -> string` — Empty when `ToolWearState.Ok`; else why not (as `ToolWearResult.Reason`).

## TransferKind — Which of the game's two inventory-wide transfers.
enum: QuickStack, MoveAll

## TransferKinds — Which of the game's inventory-wide transfers a rule applies to.
enum: QuickStack, MoveAll, Sort `0.2.34`, Any

## TransferRule — A transfer rule (`Transfers`); dispose it to end it.
- `Dispose() -> void` — Ends the rule.
- `IsActive { get; } -> bool` — True until the rule is disposed.
- `What { get; } -> string` — What the rule does, for logs.

## UpgradeFail `0.2.12` — What a failed roll of an upgrade costs (`UpgradeStep.OnFail`).
enum: KeepItemLoseCost, KeepItemKeepCost, Downgrade

## UpgradeOptions `0.2.12` — Options of one `Items.UpgradeRarity`.
- `static Default { get; } -> UpgradeOptions` — The defaults: the player pays, the rule's costs and chances.
- `DryRun { get; init; } -> bool` — Check, count and plan; pay and change nothing, roll nothing (`UpgradeResult.Rolled` null).
- `Free { get; init; } -> bool` — Nothing is paid (a quest reward, a creative tool); the chance still applies.
- `Guaranteed { get; init; } -> bool` — Always succeed, whatever the step's chance (a guaranteed upgrade).
- `PayFrom { get; init; } -> EntityId` — Who pays: a container your mod vouches for (a loaded chest's entity), or none (the default): the player.

## UpgradeResult `0.2.12` — What `Items.UpgradeRarity` did.
- `UpgradeResult(UpgradeStatus Status, EntityId Player, ItemInstanceRef Item, ItemRarity From, ItemRarity To, GearState? Before, GearState? After, IReadOnlyDictionary<ItemId, int> Paid, double Chance, double? Rolled, string Message)`
- `After { get; init; } -> GearState?` — The item after (a dry run: what a success would make; a refusal: as before); null as `UpgradeResult.Before`.
- `Before { get; init; } -> GearState?` — The item before; null when it was not found.
- `Chance { get; init; } -> double` — The chance the roll had (after the `GearUpgradingEvent` handlers).
- `DryRun { get; init; } -> bool` — A dry run: nothing changed.
- `From { get; init; } -> ItemRarity` — Its rarity before.
- `Item { get; init; } -> ItemInstanceRef` — The item asked about.
- `Message { get; init; } -> string` — Why, for anything but `UpgradeStatus.Done`; what the socket roll did, when it ran.
- `Ok { get; } -> bool` — True when the item is one rarity higher (a dry run: would be).
- `Paid { get; init; } -> IReadOnlyDictionary<ItemId, int>` — What the payers paid, by item (a dry run: what a success would cost; empty when nothing was paid).
- `Player { get; init; } -> EntityId` — The player it ran for.
- `Reason { get; } -> string?` — Why it did not happen; null when `UpgradeResult.Ok`.
- `Rolled { get; init; } -> double?` — The server's roll, 0 (inclusive) to 1 (exclusive): below `UpgradeResult.Chance` succeeds.
- `Rule { get; init; } -> string?` — The rule's id when it was a block (`"mod:name"`); null for a rule made in code.
- `SocketAdded { get; init; } -> bool` — With `SocketRule.GameChance`: the item won a socket and was re-created with it.
- `Status { get; init; } -> UpgradeStatus` — The outcome.
- `To { get; init; } -> ItemRarity` — The rarity the step reaches (also when it failed or was refused; `UpgradeResult.From` at the top).

## UpgradeStatus `0.2.12` — What an upgrade did (`UpgradeResult.Status`).
enum: Done, Failed, NoSlot, AtMax, NotAllowed, CantPay, Canceled, Refused, Unavailable, Stale, NotGear, Dropped

## UpgradeStep `0.2.12` — One step of a `RarityUpgradeRule`: what reaching one rarity costs and how likely it is.
- `Chance { get; init; } -> double` — 0 to 1: how likely the step is to succeed (default `UpgradeStep.DefaultChance`).
- `Cost { get; init; } -> IDictionary<string, int>` — The items it costs, by name: game items (`GameItems` constants), `"other-mod:name"`, or an item of the rule's own...
- `const DefaultChance = 1 -> double` — The success chance of a step that names none: 1 (always).
- `const DefaultOnFail = UpgradeFail.KeepItemLoseCost -> UpgradeFail` — What a failed roll costs when a step names nothing: `UpgradeFail.KeepItemLoseCost`.
- `LevelScale { get; init; } -> double` — 0 or more: the cost grows with the item's level, `count x (1 + LevelScale x (level - 1))` rounded up (at most 100000...
- `OnFail { get; init; } -> UpgradeFail` — What a failed roll costs (default `UpgradeStep.DefaultOnFail`).
- `Unlock { get; init; } -> bool` — The upgrade also unlocks one more enhancement slot at once, as the workbench does without its cost (one level, one...

## WaterRefilledEvent — Water a refill policy gave back (`Fuel.Refill`): posted on the tick thread in the Pre after it happened, at most once per step and policy, with every container it...
- `Changes { get; } -> IReadOnlyList<FuelChange>` — The containers it changed since the last event, with their units before and after.
- `Entity { get; } -> EntityId` — The holder (or the container itself) the policy is on.
- `Keep { get; } -> FuelKeep` — The refill policy that gave the water back.
- `Origin { get; } -> string` — Id of the mod that set the policy ("kiln" outside mod code).
- `Units { get; } -> long` — Units given back, over every container.
