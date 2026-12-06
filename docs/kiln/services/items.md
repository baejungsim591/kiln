# kiln.items: items in inventories

Give items to and take them from any inventory (players' backpacks, chests, villagers), gear with a level and rarity
included; read an entity's inventory; look items up by name. Everything goes through the game's own inventory
transaction (the code its admin "create item", loot pickup and crafting use), so stacks merge, gear gets its own item
entity, and the change is replicated and saved like a vanilla one. Evidence and layouts: `docs/re/items.md`.

| Layer | Where |
|---|---|
| Symbols | `sigdb/symbols/server.d/items.json` (features `items.transaction`, `items.program`, `items.read`, `items.catalog`, `items.scan`, `items.recipe`, `items.fuel`, `items.pide_options`, `items.move`, `items.transfer`, `items.transfer.sort`, `items.names`, `items.rename`, `items.instances`, `items.equip`, `items.gear`, `items.gear.rolls`); `sigdb/symbols/server.d/dev29-10-equipment-sets.json` (`items.equip_sets`, used by the client unchanged) |
| C table | `native/core/abi/services/kiln_items.h` (`kiln.items` v6: v1 + water + moves, container names, transfer rules and events + item instances + equip and unequip + equipment sets); `kiln_items_received.h` (`kiln.items.received` v1, items received, since 0.2.0-dev.32.11) |
| Native | `native/services/items/` → `kiln/services/kiln-items.dll` |
| Managed | `managed/services/Kiln.Items/` → `kiln/host/Kiln.Items.dll` (namespace `Kiln`, class `Items`) |
| Test | `mods/tests/items-test/` (PASS / FAIL lines in kiln.log; v3: `MovesTest.cs`; v5: `EquipTest.cs`); `mods/tests/equipment-sets-test/` (v6); `managed/tests/Kiln.Items.Tests` (offline); `mods/tests/craftmatch-test/` (rarity, level, perks of made items); `mods/tests/fuel-test/` (water, three boots); `native/services/items/tests/run.sh` (host tests under Wine); `mods/tests/instances-test/` (entity refs, item instances, following items) |

## Build-derived transaction layout (since 0.2.0-dev.32.15)

Kiln reads the transaction's attribute-registry, owner, selection and empty-state accessor locations from the game's
initializer. The operation-record type, item, amount, item entity, emptied-slot marker and stride also come from
sigdb captures, rather than fixed offsets in the service. Checked takes, replacement, giving, recipes and equipment
giving use these same captured fields. Mod call shapes and supported-build behaviour are unchanged.

If an accessor capture is missing, disagrees or falls outside the transaction, Kiln holds inventory transactions
(`items.transaction`, and so everything built on it) instead of using an older layout. If an operation-record capture
is missing or falls outside the record, only what reads a transaction's operation list is refused, with a reason:
gives, takes, recipes and replacements (`Unavailable`; the items status reports transactions unavailable, with the
reason in its detail), give-and-equip, gem forge actions, gear upgrade payments and stack item costs, and station fills (no fill flags;
a fill answers `Unavailable`). Moves, transfers, sorting, and dye, craft and lock payments stay on. The runtime log
says which captures were refused. This is a partial literal migration: setup-block layouts, other component layouts and hook
qualification bytes still have separate guards and remaining backlog.

### Recipe-result arguments

The second literal batch also captures the recipe's workshop, station-level and NPC requirements, plus the NPC fields
of the station argument synthesized by `Items.GiveRecipeResult`. These checks belong only to `items.recipe`: a missing
capture refuses recipe-result gives, not ordinary gives, takes, moves, equipment or other transaction users. The
synthesized argument is bounds-checked before the transaction starts. No mod call shape changes.

## Persistent player storage (since 0.2.0-dev.30.7)

`Items.RegisterPlayerStorage` registers an independent inventory for each player, persisted by Kiln.Saves and paired
with the character save. Use its holder with the inventory operations on this page. It is not part of the backpack,
does not pay crafting costs, and is excluded from default inventory scans. Read the
[player storage contract](player-storage.md) and [modding guide](../modding/player-storage.md) for filters, death rules,
parking, travel and trust limits.

## Give straight into equipment (since 0.2.0-dev.30.6)

`Items.GiveEquip(player, item, count, EquipmentSlot slot, GiveEquipOptions? options = null)` returns
`Task<EquipResult>`. It creates **one stack** directly in equipment and equips it in **one game inventory
transaction**. An empty gear/vanity target needs no free backpack slot. Gear uses the game's default level and rarity and is
created with its item entity and normal instance data in its final equipped cell, never in an intermediate backpack
slot. The item's `EquipmentSlotType` must fit, just as for `Items.Equip`.

```csharp
var result = await Items.GiveEquip(player, ringId, 1, EquipmentSlot.Ring1,
    new GiveEquipOptions { Replaced = Replaced.Take });
if (!result.Ok) Log.Info(result.Reason);
else Log.Info($"replaced {result.ReplacedCount} x {result.ReplacedItem}");
```

- **Arrow, Spell and FishingBait** are selected in place on a verified Generic backpack page, never in a spare
  Equipment page cell. The item must have the matching physical slot type and the Ammunition category, and must not
  carry its own inventory.
  With a zero selection, a real empty Generic cell not on the action bars or reserved by another equipment selection
  is required, even for `Replaced.Take`. A valid already-selected Generic cell is reused, empty or occupied.
  Occupied contents must still resolve to Ammunition of the selected logical slot's type; stale, unknown or
  non-ammo contents return `SlotChanged` before mutation, including Take and DryRun. A different valid spell,
  arrow or bait of the matching type can still replace the old one; item identity need not match.
  Missing/short Inventory components and unverified Virtual backpack setups are not free space. A selected non-Generic,
  foreign, action-bar or shared cell returns `SlotChanged` before mutation; this call does not repair or migrate it.
- **Instance-backed ammo (eternal spells and arrows), since 0.2.0-dev.31.12.** An eternal spell is an item entity, not
  a plain stack. `GiveEquip` gives one (count 1) the way the game equips one from the backpack: it is created once,
  with its own item entity, directly in the Generic cell above, and selected there with the entity marked equipped.
  Its identity is that entity: the result's `ItemEntity` and `Ref` name it, and nothing moves it afterwards. A
  replaced eternal keeps its entity: `Replaced.Backpack` unequips it and moves it to a free Generic cell
  (`ReplacedEntity` names the same entity), `Replaced.Take` destroys it. Plain and eternal ammo can replace each other.
  A selected eternal whose item entity is missing, or whose entity's own state no longer says it lies in that cell
  as that item, is stale and returns `SlotChanged` before mutation. This needs the
  sigdb feature `items.give_equip.instance_ammo` (both approved builds have it); without it, or if the game's own
  equip decision does not place this item in the backpack, an eternal is refused before any change with a reason
  naming it. Plain ammo is unchanged and never needs that feature.
- `Replaced.Backpack` (default) preserves the old stack and its instance in an empty Generic backpack slot.
  An occupied target with a full backpack returns `NoRoom` **before mutation**. An empty gear/vanity target still works;
  selected empty ammo reuses its verified Generic cell without needing a second cell.
- `Replaced.Take` **destroys** the old stack: it and its item entity are removed from the game, not moved or
  dropped anywhere. The result reports `ReplacedItem` (an alias of `Replaced`), `ReplacedCount`, and the old instance
  identity. It works with a full backpack when the final cell is valid (ammo still requires its selected Generic
  cell, or a free Generic cell for a zero selection). `ReplacedTo` is None for a taken stack.
- `DryRun = true` runs and rolls back the whole transaction. No inventory/selection changes, new item entity or
  `EquipChangedEvent` survives. The result reports the old stack and the predicted destination, but no new instance.
- Always all-or-nothing: no partial give, no duplicated or missing item on an ordinary refusal. Count is 1..65535,
  must fit one item stack, and must be **1 for gear and eternal ammo**. `From` is None. Ordinary `Equip`/`Unequip` keep
  `ReplacedCount = 0`. A successful committed GiveEquip posts one `EquipChangedEvent` on the tick thread.
  A fault inside the game's commit is different from an ordinary refusal: the result is `Unavailable`, equipment
  calls are disabled until restart, and the reason warns that items may have changed. Kiln never attempts an unsafe
  second rollback after item-instance creation has begun.
- **Limitation:** giving a backpack item into `EquipmentSlot.Backpack` is refused with
  "backpack items can't be given straight into the bag slot yet". Its nested inventory is only created at commit;
  this operation does not guess how to transfer backpack contents. Other equipment slots, including vanity, are supported.
- `items.give_equip` / `Items.GiveEquipAvailable`: server-authoritative only (dedicated server or the hosting
  player's server world). Unavailable on a joined remote client, without a live server session, on an older runtime,
  or without the resolved selection helper, transaction guards, move/equip functions and scoped creation hook.
  `Capabilities.Why("items.give_equip")` explains the refusal. Player-session, death, FIFO, timeout and cancellation
  checks are shared with `Equip`; the shared queue holds at most 1024 requests.
- TestKit models this operation's logical equipment, replacement, dry-run and event behaviour. Set an item's type
  with `kiln.Items.SetEquipmentSlotType(item, EquipmentSlot.Ring0)` (both ring slots fit the same type). It does not
  reproduce the game's physical equipment-page layout, derived stats, visual updates or persistence. Arrows, spells and
  bait (eternal ones included) follow the backpack-cell rules above in the kit's fake backpack.

Changelog: added atomic give-and-equip into empty or occupied equipment slots, with replacement policies and dry-run;
thanks to **Fuzen777** for [#126](https://github.com/frostdev-ops/kiln/issues/126).

## C#

Reference the assembly like any Kiln service (never ship it):
```xml
<ProjectReference Include="…/managed/services/Kiln.Items/Kiln.Items.csproj" Private="false" ExcludeAssets="runtime" />
```

```csharp
using Kiln;

// Catalog (the server's item registry + display names from the dashboard catalog)
ItemInfo? wood = Items.Lookup("Wood Logs");            // also "Material_T1_Wood_Logs", "0x2b0cf1d5", "722268629"
IReadOnlyList<ItemInfo> swords = Items.Search("sword");
ItemInfo? info = Items.Get(new ItemId(0x43108313));    // Bronze Sword: IsGear, LevelMin 1, LevelMax 55

// Give: completes on the tick thread one step later
ItemsResult r = await Items.Give(player, wood!.Id, 250, options: GiveOptions.Notify);   // "+250 Wood Logs" popup
if (!r.Ok) Log.Info(r.Reason);                         // Ok: all of it (Done); "Partial: ..." when only r.Done fit (r.Succeeded)

// Gear with a level and rarity (the game clamps the level to the item's range)
var g = await Items.Give(chest, info!.Id, 1, new Gear(Level: 20, Rarity: ItemRarity.Epic));
// ... with all its upgrades unlocked (each one level higher, as at the workbench) and an empty gem slot (weapons)
var u = await Items.Give(chest, info!.Id, 1, new Gear(20, ItemRarity.Epic) { Unlocked = 5, GemSlot = true });
EntityId sword = g.Changes[0].ItemEntity;              // the new item entity (level, perks, durability live there)

// What a recipe makes, through the game's own recipe function: created exactly as crafting creates it
var made = await Items.GiveRecipeResult(chest, recipeId);   // inputs not taken; made.Done counts runs, made.Changes the stacks

// Read
InventoryContents? inv = Items.Read(chest);            // null: no inventory
int logs = inv!.Count(wood.Id);
foreach (var s in inv.Slots.Where(s => !s.IsEmpty)) Log.Info($"{s.Slot}: {s.Item} x{s.Count} lvl {s.Level}");

// Take: all or nothing; gear taken out is destroyed by the game
await Items.Take(chest, wood.Id, 7);                               // from anywhere in the inventory
await Items.Take(chest, wood.Id, 7, from: slot, exactSlot: true);  // only from that slot
await Items.TakeSlot(chest, inv.Slots[3]);                         // exactly what that slot holds (same gear entity)
await Items.TakeChecked(chest, inv.Slots[3]);                      // the same, but never destroys a socketed gem (since 0.2.0-dev.32.11)
                                                                   // nor takes gear moved since the read, even put back (since 0.2.0-dev.32.12)

// Containers in the world (one pass over the entities; tick thread)
IReadOnlyList<EntityId> chests = Items.FindInventories(InventoryKinds.Containers | InventoryKinds.NonEmpty);

// ... with what each one is, as far as Kiln can prove it (since 0.2.0-dev.31)
foreach (var (entity, kind) in Items.FindInventoryOwners(InventoryKinds.Containers))
    if (kind == InventoryOwnerKind.ProductionStation) Log.Info($"station {entity}");
```

### Inventory owners and their kinds (since 0.2.0-dev.31)
`Items.FindInventoryOwners(InventoryKinds kinds = InventoryKinds.Containers)` → `IReadOnlyList<InventoryOwnerInfo>`: the
entities `FindInventories(kinds)` finds (the same flags and order; player storage holders only with
`InventoryKinds.PlayerStorage`), each as `InventoryOwnerInfo(EntityId Entity, InventoryOwnerKind Kind)`. Server world, tick
thread; capability `items.inventory_kinds` (`Items.InventoryKindsCapability`). `FindInventories` and `Bases.Storage` are
unchanged. Thanks to Fuzen777 for the request (#138).

`InventoryOwnerKind` is only what a component of the game or Kiln's own registry proves; Kiln never guesses from a
template's name. The codes are stable and only ever added to (an unknown code reads as `Unknown`):

| Code | Kind | Proven by |
|---|---|---|
| 0 | `Unknown` | nothing: ordinary storage chests are here (no component tells a chest from another plain container), and a base's storage while the game's bases cannot be read (`stations.read` off) |
| 1 | `Player` | the game's `InventorySetup.inventoryFlags` IsPlayer |
| 2 | `Npc` | `InventorySetup.inventoryFlags` IsNpc (a villager) |
| 3 | `PlayerStorage` | a holder of `Items.RegisterPlayerStorage` (kiln.items.storage's registry) |
| 4 | `ProductionStation` | the entity carries the game's `FactoryStation` (what `Stations` reads) |
| 5 | `BaseStorage` | in a base's crafting stock as the game's `PlayerBasesSystemServer` lists it this frame (`Bases.Storage`): a Magic storage chest, or a player-planted refilling fruit tree or palm (the game marks both alike) |

The first that holds, in this order. The base's chests, ordinary and Magic: `Bases.Chests(BaseId)`
([stations.md](stations.md)). Native: `kiln.items.inventory_kinds` v1 (`kiln_items_inventory_kinds.h`): `find(flags, rows,
capacity, &count)` with rows of 8 bytes `{u32 entity, u32 kind}`, `find_inventories`' flags and guards, `*count` = all that
match, `KILN_ERR_BUFFER_TOO_SMALL` past `capacity` (the first `capacity` rows written), capacity 0 asks for the count.

- `Give(target, ItemId|string, count = 1, Gear? = null, GiveOptions = None, SlotId? slot = null)` →
  `Task<ItemsResult>`. Options: `Notify` (player popup + PickupEvent), `AllOrNothing`, `NoMerge`, `DryRun` (run and
  roll back: says what would happen). `slot` = the slot to fill first.
  Unset `Gear` values are the game's defaults, the same as crafting: a level rolled in the item's range, `rarity` or, with
  `generateRarity` set (loot weapons), the lowest allowed rarity (Common), never a rolled one: docs/re/items.md section 10.
- `Gear.Unlocked` (1-4, 5 or 255 = all the item has; null or 0 = none) and `Gear.GemSlot` (weapons: an empty gem slot when the game's roll
  gave none; other gear only when a mod allowed its kind with `Gems.AllowSockets`: [gems-sockets.md](gems-sockets.md)) are applied as the item entity is created: a hook in the game's createPide changes the component list it
  spawns the item with (`PerkContainerNew.unlockedPerks`, the `Level` value + the unlocked count, a `WeaponGemSlot` entry;
  docs/re/creative-mode-146.md "Part 3 research", section 2). `Items.GearOptionsAvailable` says whether this build has
  it (feature `items.pide_options`); without it a give with them is `Unavailable`. C: `KILN_ITEMS_UNLOCK` with
  `KilnItemsRequest.unlock` (1..5, 255 = all), `KILN_ITEMS_GEM_SLOT`. Lab: "all upgrades: perks 4/4, level 34 (asked 30 +
  4)", "the weapon has a gem slot". A save and a restart keep all of it (lab, three weapons in a chest, autosaved,
  restarted, read back): "level 6, perks 4/4, gem slot True", "level 4, perks 2/4", "level 2, perks 0/4".
- `GiveRecipeResult(target, recipeId, count = 1, GiveOptions)` → `Task<ItemsResult>`: the game's recipe function (feature
  `items.recipe`, C flag `KILN_ITEMS_RECIPE`). Inputs are not taken and a station's requirements count as met. For tests and
  for mods that hand out what a recipe makes. `Notify`, `NoMerge`, `DryRun`. All outputs fit or nothing changes (`NoRoom`).
- `Take(target, item, count = 1, SlotId? from = null, bool exactSlot = false, EntityId? itemEntity = null, bool dryRun
  = false)`, `TakeSlot(target, InventorySlot, dryRun)`. `TakeChecked(target, InventorySlot, dryRun)` (since
  0.2.0-dev.32.11): `TakeSlot` that never destroys a socketed gem ([Taking gear without its gem](#taking-gear-without-its-gem-since-020-dev3211)),
  and since 0.2.0-dev.32.12 never takes gear that moved since the read, even back into the same slot
  ([Move marks](#move-marks-taking-only-what-has-not-moved-since-020-dev3212)).
- `ItemsResult`: `Status` (`Done`, `Partial`, `NoRoom`, `NotEnough`, `NoInventory`, `UnknownItem`, `SlotChanged`,
  `Refused`, `Unavailable`, `Dropped`, `Filtered`, `GemSocketed` (a checked take only, since 0.2.0-dev.32.11), `Invalid`), `Done`, `Requested`, `Changes` (slot, item, amount, item entity),
  `Message`, `GameError` (the game's code), `Steps`, `DryRun`. Game-side outcomes never throw. Since 0.2.0-dev.32 it is an
  `IKilnResult` like the others: `Ok` is `Status == Done` (all of it; the `ItemsStatus` enum has no `Ok` member), `Reason` the status and
  message when not, and `Succeeded` also counts a `Partial` give.
- `Read(entity)` → `InventoryContents` (`Inventories` with their `InventoryCategory`, `Slots` with `Item`, `Count`,
  `ItemEntity`, `Level`, `Rarity`, `Category`, `Link`, `IsGear`, `IsEquipped`, `IsBroken`, `Ref`, and since
  0.2.0-dev.32.12 `MoveMark`: [Move marks](#move-marks-taking-only-what-has-not-moved-since-020-dev3212)), `GenericSlots`,
  `AvailableSlots`, `IsPlayer`, `Count(item)`, `FreeSlots()`.
- Catalog: `All`, `Get(id)`, `Lookup(nameOrId)`, `Search(text)`; `ItemInfo` = id, debug `Name`, `DisplayName` (the name
  players see, never null since 0.2.0-dev.31.35: [display names](../modding/display-names.md)), `DisplayNameSource`, `Label`
  (the same name), `MaxStack`, `Category`, `Rarity`, `IsGear`, `LevelMin/Max`, `EquipSlot`, `Flags`, `IsBlueprint`, `Guid`.
  `ItemId.FromGuidBytes(bytes)` computes an id like the game. The catalog is the server world's registry: on a client that
  joined another's world (and in the main menu) it is empty. Since 0.2.0-dev.32 `MaxStack`, `Rarity` and `LevelMin/Max` are
  the items registry's values wherever a mod changed them (registry edits, data packs, Content code: the rows of
  registry.json), and the catalog is read again at each registry generation, so a live `Registry.Change` shows too (a tick or
  two after the change, when the registry's report moved on); a write the registry reports later within the same
  generation (another loader's, code over the registry's layer) shows within about 10 s.
- `Items.DisplayName(item)` (since 0.2.0-dev.29.15, any side, any thread, never waits): the item's name for players. On a game
  client in the game's text language, read from the game's own texts (its loca table of that language), also on a joined
  client and in the main menu; a new item of kiln.content: its definition's text for that language (`Texts`, then
  `DisplayName`, else its base item's name). On a dedicated server (no texts in its data), and until the game's texts are read
  (the first call starts that in the background), the English name Kiln ships. Null for an id Kiln knows no name of
  (`ItemInfo.DisplayName` is never null: it ends with a name made from the debug name). Icons: `Ui.ItemImage` ([ui.md](../ui.md#item-icons-and-names)).
- **Every client's catalog: `GameItemCatalog`** (since 0.2.0-dev.32.24, experimental KILNX033, any side, any thread, never
  waits): the items this game knows from its own data, on a joined client and in the main menu too, where `Items.All` is
  empty: `All` (sorted by category, then name), `Named` (the items with a real name: what a picker offers), `Get(id)`,
  `Search(text, category)` (every word in the name, the English name or the debug name; case and accents ignored),
  `Ready`, `Revision`. Each `GameItemEntry` has `Id`, `DisplayName` (the player's language, never null), `EnglishName`,
  `Category` (the world's where there is one, else Kiln's shipped catalog's; null for a mod's new item on a joined client),
  `DebugName` and `Named`. It is made on a worker once the game's data is read, and again when the player's text language
  changes or its text table finishes loading. A failed text read keeps the fallback names only until a successful retry.
  UiKit's `UiItemPicker` draws a searchable picker over it ([ui-kit.md](../modding/ui-kit.md#picking-an-item-since-020-dev3224)).
- **The item itself, or what a slot shows** (since 0.2.0-dev.32.1): `DisplayName` names the item itself; for what a player sees
  in a slot use `InventorySlot.DisplayName` / `InventorySlot.ShownItem`. A building tool's slot holds the shape or brush last
  picked with it (the Construction Hammer's slot holds e.g. `Blueprint_Terrain_05m`), and the game names and draws that slot
  as the tool. `Items.ShownAs(item)` and `ItemInfo.ShownAs` give the item shown (a shape: the Construction Hammer; a Decay
  shape: the Decay Tool; an Overgrowth brush: the Overgrowth Tool; a Sparkworks item: the Sparkworks Tool; a villager: the
  Summoning Staff; a kiln.content copy of a tool the game would show as its root base, e.g. a copy of the Construction
  Hammer: the copy itself, since 0.2.0-dev.32.9); `InventorySlot.DisplayName`, `InventorySlot.ShownItem` and `PlayerItem.DisplayName` follow it, and
  `ui.ItemIconAsShown(item)` draws it. `ItemInfo.DisplayName`, `Items.DisplayName`, `DisplayNameIn`, `Description` and the
  registries' entry names keep the item's own name, so every shape stays apart in catalogs and search; the shown item's name
  by id is `Items.DisplayName(Items.ShownAs(item))`. Give, take and move `InventorySlot.Item`. Table and sources:
  [display names](../modding/display-names.md#the-item-the-game-shows).
- Descriptions and names in a chosen language (since 0.2.0-dev.31.13, mod API 0.2.22; any side, any thread, never waits):
  `Items.Description(item)` / `Items.DescriptionIn(item, language)` (the description without markup),
  `Items.DisplayNameIn(item, language)` and `Items.TextTags(item)` (the loca tag ids of the item type's name, caption,
  description and lore, from its `ItemInfo`; works on a server too). `language` is a key the game ships (`"de-de"`; `"de"`,
  `"De_De"` work too; null: the player's). A language's table is read in the background at the first question: null until
  then (`await Content.LoadTextsAsync(language)` first to have it at once). Unlike `DisplayName(item)`, `DisplayNameIn`
  does not answer English for another language; English (`"en-us"`) falls back to the name Kiln ships. On a
  dedicated server descriptions are null (no texts in its data). A new item: its definition's texts. Guide:
  [content.md](content.md#game-texts-in-any-language-since-020-dev3113).
- `Available` (service loaded), `CanTransact`, `Status()` (program state, pending, commits, detail).

Rules: call on the tick thread (mod code always is; `Read`/`FindInventories` throw `InvalidOperationException`
elsewhere). Continuations of `await Items.Give(...)` come back on the tick thread at the next step. When a mod unloads,
its pending results are dropped (the transaction itself may still run). Item entity ids (`ItemEntity`) of gear are
reassigned when the save loads: do not keep them across restarts.

## Water in containers (`Items.Fuel`)
Watering cans, water pouches, the water pump, barrels and wells hold water in the game's `Fuel` attribute, 64 units per
charge (a can of 100 charges holds 6,400). `Items.Fuel` reads it and changes it through the game's tracked write, so
players see the new amount and the next save keeps it, like after the game's own fill or pour. A raw write
(`World.TryWrite`) reaches players too, but the save skips it on a container that was already saved
(docs/re/items.md section 12).

```csharp
FuelLevel? w = Items.Fuel.Read(can);                       // (Units, Max), Charges, IsFull; null: it holds no water
await Items.Fuel.Set(can, 3200);                           // clamped to 0..max
await Items.Fuel.Add(can, -64);                            // one charge out
await Items.Fuel.Fill(barrel);                             // a placed container: the entity itself
FuelResult r = await Items.Fuel.FillAll(player, canItem);  // every can in a player's inventories (or a chest's)
await Items.Fuel.SetAll(chest, 0);                         // every container in the chest, emptied
using FuelKeep keep = Items.Fuel.KeepFull(player, canItem); // full every step, after the game's own pours
using FuelKeep slow = Items.Fuel.Refill(barrel, FuelRefill.ChargesPerSecond(2, limitUnits: 3200), inventories: false);
slow.Refilled += changes => Log.Info($"{changes.Sum(c => c.After - c.Before)} units back");   // also WaterRefilledEvent
```
- `Set`, `Add`, `Fill` act on one container (an item entity or a placed one). `FillAll` and `SetAll` act on every
  container in a holder's inventories (Virtual links expanded), only those of `item` when given. Each takes `dryRun`.
- `FuelResult`: `Status` (`Done`, also when nothing needed a change; `SlotChanged` when the entity holds no water;
  `NoInventory` when a holder has none; `Unavailable`, `Dropped`), `Matched` (containers found), `Changed`, `Changes`
  (container, item, slot, before, after, max; the first 16), `Message`, `Steps`, `DryRun`.
- **Refill policies:** `Refill(entity, FuelRefill policy, item, inventories = true)`; `KeepFull(...)` is
  `Refill(..., FuelRefill.Full)`. Every sim step, inside kiln.items' program, the containers get water back:
  `FuelRefill.Full` keeps them full, `FuelRefill.ChargesPerSecond(n)` adds n charges per second of game time; `Limit`
  (units) is the level kept or refilled to, and a container above it is left as it is. The program runs after the game's
  programs that pour and fill (`impact_simulation`, `actor_interaction`), so a can poured in a step is full again at the
  end of that step and players are sent a full can. The returned `FuelKeep` counts `UnitsAdded` and raises `Refilled`
  (the containers it changed since the last step); `WaterRefilledEvent` is the same on the event bus. Dispose the handle
  to stop; the mod's unload and a closing server world stop it too. It does not end when the entity goes away: a
  player's entity id is reused by the next player who joins, so dispose it when the player leaves (Kiln.Rules' `Water`
  rule does that: docs/kiln/services/rules.md). At most 256 at once. While a refill covers a container it wins over
  every other change of its water, a mod's included: `Fuel.Set` is undone in the same step (the program runs the
  refills right after the requests), and a tracked `World.Update<Ecs.Fuel>` lasts one step (its answer names the
  refill: `WorldWriteResult.WrittenOverBy`, docs/kiln/services/world.md). End or narrow the refill before such a
  write.
- `FillAll(holder, IEnumerable<ItemId>)`: one fill per item, the results added up.
- Units are the game's: what players see is `NetworkFuel`, a 16-bit copy (docs/re/items.md section 11).
- Errors throw like `Read`: `NotSupportedException` when the runtime's kiln.items has no water functions (an older
  Kiln), `InvalidOperationException` off the tick thread.

## Moves, container names, transfer rules (v3)
Move a stack, a quick stack or a move all between inventories keeping the item entity (gear keeps its level, upgrades, gem and
durability), read the name a player gave a chest, and keep, deny or watch the game's quick stack and move all. Ported from
shroudlink (MIT). The guide, with examples, the limits and the client checklist: [modding/inventory.md](../modding/inventory.md).
Evidence: `docs/re/items.md` sections 13 and 14.

```csharp
MoveResult r = await Items.Move(player, sword.Slot, chest);     // same item entity, ledger in r.Changes
string? name = Items.ContainerName(chest);                      // the Rename button's text, or null
bool renamed = await Items.SetContainerName(chest, "Ores");     // v9 (0.2.0-dev.30.3): the game's own rename
using var lockSlot = Items.Transfers.Keep(slot);                // R leaves this stack alone
```
Where a stack move lands in a player's or an NPC's inventory (issue #109): only the Generic pages (the backpack, the worn
backpack's pages included), never equipment, currency or customization pages, nor the action bar without `ActionBar`; a
named `toSlot` must be one the item may enter (an equipment slot only to top up the worn stack of the same type, never an
empty one: `Items.Equip`), else `Refused`; a move that put
anything elsewhere, or lost items, is rolled back and `Refused`. The rules: `native/services/items/moves.h`
(`choose_destination`, `may_land`); the tests: `native/services/items/tests/move_test.cpp` (`issue109_logic`,
`issue109_engine`); the guide: [modding/inventory.md](../modding/inventory.md#moving-items).

**Moves inside one owner.** `Items.Move`, `Items.MoveChecked`, `Items.QuickStack` and `Items.MoveAll` still refuse
`from == to` (`Invalid`, "from and to are the same entity"; kiln.items `KILN_ERR_INVALID_ARGUMENT`): their ledger and issue
#109 guard compare the source owner's pages with the target's, and with one owner a good move cannot be told from a lost
item. A move between two slots of one owner is `Items.MoveWithin` (next paragraph), which checks the result its own way. To
take off what a player wears: `Items.Unequip(player, EquipmentSlot.ArmourHead)` (into a free backpack slot); to put it on:
`Items.Equip`.

**Moves within one owner** (since 0.2.0-dev.32.11, asked for by Flamebound Ledger's backpack grid).
`Items.MoveWithin(owner, expected, destination, count, options)` moves `count` items from one slot of an owner's
inventories (a player's backpack, a chest, a station) to another slot of the same owner, as a player's drag inside an
inventory does, only while both slots still hold what a read saw (`expected` and `destination` from `Items.Read(owner)`; gear
by its item entity and stamp, as `MoveChecked`). The game's own slot transfer decides, the call the player's drag makes
(docs/re/items.md section 26):

| destination | what happens | status |
|---|---|---|
| empty | `count` move there (gear: the same item entity) | `Done` |
| a stack of the same plain item | merged up to the max stack; what does not fit stays in the source | `Done`, `Partial` (`Done` says how many), `NoRoom` when full |
| another item, or gear on either side | the whole source stack swaps with it; `Changes[1]` is the destination's stack going to the source slot, `Stacks` 2 | `Done` |
| another item, or gear, and only part of the source stack | nothing (the game refuses that drag too) | `NoRoom` |

- Both slots are checked inside the move's own transaction, in the step it runs: `SlotChanged` when either no longer holds
  what was read or is no longer one of the owner's; a request sent twice commits once. After the transfer and before the
  commit kiln.items reads the owner's inventories again; anything but the planned result in the two slots, or any other
  slot changed, rolls the move back (`Refused`), as does a game error (`GameError`). No failure path loses or copies an
  item, and gear never leaves its item entity.
- **A player's or an NPC's slots:** the backpack (its own Generic pages and the worn backpack's) gives and takes anything; a
  currency page takes only a currency item; **the action bar** behaves as in the game's inventory (move, merge, swap with
  the backpack) with `MoveOptions.ActionBar`, and is `Refused` without it. **Equipped slots are refused** whatever the
  options: equipment, customization and unknown pages, and every slot the game's selection (SlotSelection) names: worn gear,
  a bow, arrows, spells or bait selected where they lie (an empty slot a spent stack left too), and the item in hand. Use
  `Items.Equip` / `Items.Unequip`, which write the selection as the game's own equip does. A chest, a station or a
  player-storage holder: every page, as `Items.Move`; a player storage's filter and slot limits apply to each landing
  (`Filtered`).
- Options: `DryRun`, `ActionBar`, `Silent` (taken: a one-stack move runs no transfer rules and posts no
  `InventoryTransferEvent` either way). `Equipped`, `AsPickup` and any other option are `Invalid`.
- Host authority and events as `Items.Move` of one stack: kiln.items' program in the server world's next step, the task
  completes on the tick thread one step later; operator 0, so no pickup notice and no item knowledge; the item tracker
  re-reads the gear it moved. Not an item received (the owner's items do not change): no `ItemsReceivedEvent`.
- `Items.MovesWithinAvailable` is how a mod detects it: capability `items.move`, the kiln_items program running, and a
  kiln.items that sets `KILN_ITEMS_HAS_MOVE_WITHIN` (an older runtime: false, and `MoveWithin` is `Unavailable`, saying to
  update Kiln). Gear also needs `items.instances`. No new game function or sigdb name: the slot transfer is `items.move`'s.
- C: `KILN_ITEMS_MOVE_WITHIN` (0x40) with `KILN_ITEMS_MOVE_CHECKED` on a STACK move, a `KilnItemsCheckedMoveRequest` with
  `to == from` and `to_slot` the destination; `status2` reports `KILN_ITEMS_HAS_MOVE_WITHIN` (0x08) in `reserved`; an older
  kiln.items refuses the flag (`KILN_ERR_INVALID_ARGUMENT`).
- Tests: `native/services/items/tests/slotmove_logic_test.cpp` (the rules, the plan, the after-check; host, no Wine),
  `move_test.cpp` mode `within` (the engine against a fake world whose transfer does what the game's does: empty, merge
  whole and partial, full, swap, gear, stale witness on either slot, a request sent twice, the action bar with and without
  the option, equipment, selected and held slots, currency and customization pages, a player storage, game errors and
  wrong landings rolled back), `managed/tests/Kiln.Items.Tests/MoveWithinTests.cs`. Not run in a game yet. The guide:
  [modding/inventory.md](../modding/inventory.md#moves-within-one-owner).

**Checked moves** (since 0.2.0-dev.31.30, mod API 0.2.28, asked for by Flamebound Ledger). `Items.Move` names its source
by slot number, so a request made on an old view (a drag and drop from a terminal's list, a request sent twice) moves
whatever is in that slot when it runs. `Items.MoveChecked(from, expected, to, count, destination)` moves `count` items of `expected` (an
`InventorySlot` from `Items.Read`) only while that slot still holds what the read saw: the item and the count, and for gear
the same item entity with the same stamp (`expected.Ref`). With `destination` (a slot of `to` from a read), that slot must
still hold what it held (empty: still empty), and the whole count lands there or nothing moves; without one, Kiln chooses
as for `Items.Move` and a part may move (`Partial`). kiln.items checks both slots inside the move's own inventory
transaction, in the step it runs, so nothing changes between the check and the move.
- `SlotChanged`: a slot no longer holds what was read. `NoRoom`: the destination cannot take the whole count (full,
  another item, or room for part). `Refused`: as for `Items.Move`, and anything that would land elsewhere. In each case the
  move is rolled back and both inventories are as before.
- A request that already ran finds its source changed and is `SlotChanged`: it commits once. A plain stack has no
  identity: a stack of the same item and count put in its place passes.
- No `MoveOptions`: a player's equipped or held items and the action bar are refused, as by `Items.Move` without options.
- `Items.CheckedMovesAvailable`, the way a mod detects the feature: capability `items.move`, the kiln_items program
  running, and a kiln.items that has checked moves (an older runtime: false, and `MoveChecked` is `Unavailable` saying to
  update Kiln). Gear also needs `items.instances` (without it no read carries a stamp: `Unavailable`). A Kiln older than
  0.2.0-dev.31.30 has neither member and refuses a mod that asks for mod API 0.2.28; a mod that loads there too builds
  against an older MDK and finds them by reflection.
- C: set `KILN_ITEMS_MOVE_CHECKED` on a STACK move and pass a `KilnItemsCheckedMoveRequest` (`size` at least its sizeof)
  with the two `KilnItemsSlotWitness`; an older kiln.items refuses the flag. `status2` reports `KILN_ITEMS_HAS_CHECKED_MOVE`
  in `reserved`.
- Tests: `native/services/items/tests/move_test.cpp` (`checked_move_test`), `managed/tests/Kiln.Items.Tests/CheckedMoveTests.cs`;
  the game's side: Flamebound Ledger's lab fixture (a deposit into a magic chest, a stale drag refused, a withdraw into an
  exact bag slot, a request sent twice moving once). The guide: [modding/inventory.md](../modding/inventory.md#checked-moves).

**Transfer rules in a world a player hosts, and in the game's sort** (0.2.0-dev.32.1, EMBER #1, thanks JaceTheGrayOne).
- A hosting client runs a player's quick stack and move all twice in one process: in its server world, the real one, and as
  its own prediction (`inventory_actions` is a predicted program, docs/re/player-state.md). Up to 0.2.0-dev.32 the hooks took
  the prediction's transaction (its storage is not the server world's) for a layout they did not know, logged "the game's
  transaction does not match the layout kiln.items knows" and passed every transfer through from then on, while
  `Items.Transfers.Available` stayed true. Now another world's copy passes through untouched and the hooks stay on; the
  server world's transfer keeps, denies and reports as on a dedicated server. Only a server-world transaction that does not
  check out turns them off (until a restart): kiln.log and `Items.Transfers.Status().Detail` name the check (the ProgramContext,
  the job, the storage, the item registry or which accessor), `status2.transfer_hooks` is 0, `Items.Transfers.Available` is
  false (read live) and the `items.transfer` row says why within 25 steps; a new rule, handler or report listener is then
  refused (`KILN_ERR_UNAVAILABLE`).
- The game's sort (Sort Inventory) leaves the stacks of `Keep` and `KeepItem` rules in their slots and puts nothing over them
  (feature `items.transfer.sort`: three mid hooks in the sort handler, installed with the transfer hooks; docs/re/items.md
  section 13). The default `TransferKinds.Any` covers the sort, so rules written before keep working there; `TransferKinds.Sort`
  (native `KILN_TRANSFER_SORT`, 4) is the sort alone. `Deny` does not stop a sort (it moves nothing in or out;
  `ContainerActionEvent` cancels one) and refuses the sort's bit alone. No `InventoryTransferEvent`, report or handler call
  for a sort. `Items.Transfers.SortKeepsAvailable` (native: `KILN_ITEMS_HAS_SORT_KEEP` in `status2.reserved`) says whether
  a sort keeps them on this build. Another world's sort is left alone too.
- Tests: `native/services/items/tests/xfer_logic_test.cpp` (the world check, the failed check's words, which slots a sort
  keeps and where its stacks go: host, no Wine), `move_test.cpp` (the prediction world's copy and a broken layout against the
  fake inventory world), `sort_keep_sigdb_test.py` (the sort's three sites, their registers and the skip target on both
  exes), `managed/tests/Kiln.Items.Tests/TransferRulesTests.cs`. Not seen in a real game yet: what the host's own screen shows
  for the prediction's copy that the server's answer corrects (the same as a joined player on a dedicated server), and a
  sort with a kept slot.

C (header size >= `sizeof(KilnItemsApi)` of v3): `move` (a `KilnItemsMoveRequest`: STACK, QUICK_STACK or MOVE_ALL; callback with a
`KilnItemsMoveResult` and its ledger, tick thread Pre), `container_name` (tick thread), `transfer_rule` / `transfer_listen` /
`transfer_report` / `transfer_end` (the first registration installs the hooks), `status2`. A transfer handler runs inside the game's
call on its worker thread with keep, cancel, move, read and name (`KilnItemsTransferHost`); `cancel_owner` ends an owner's rules,
handlers and reports too.

Lab switches: `kiln/data/kiln.items/selftest` (a marker file) makes the service name a container through the game's own rename path and
run a native handler scenario when the test mod asks; `KILN_ITEMS_HOOKS=early` installs the transfer hooks at load.

## Items received (since 0.2.0-dev.32.11)
`ItemsReceivedEvent` says that items entered a player's inventories, whatever put them there, and where they came from: a
pickup, a container take (the player's own drag, the game's loot-all or move all, `Items.Move` of any mod), crafting
output, a reward or a refund, `Items.Give`. Asked for by the owner for Loot Leveler and Auto Loot (2026-12-02).

```csharp
Events.On<ItemsReceivedEvent>(e =>
{
    if (e.ItemEntity.IsNone) return;                          // gear only: one event per piece
    Log.Info($"{e.Player} got {e.DisplayName} lvl {e.Level} ({e.Kind} from {e.Source}, pickup {e.Pickup}, mod {e.Mod ?? "-"})");
});
```

- **One event per player and item for each of the game's inventory transactions** (one per piece of gear), posted on the
  tick thread in the Pre after the step the transaction committed in, after the results of Kiln's own requests of that step.
  Not cancelable: it already happened. A handler that gives or moves items queues them for the next step; their own event
  comes one step later, never inside the dispatch.
- **What counts:** per player and item, what arrived in the player's inventories (the worn backpack's pages included) minus
  what left them in the same transaction; a piece of gear that arrives with its own item entity (a swap of two swords
  with a chest) is an event whatever else left. A split, merge or sort inside one player's inventories, equip and unequip, a
  backpack swap and Kiln re-creating gear in place (`KILN_ITEMS_REPLACE`, sockets) are **no** event. A chest, a villager, a
  tamed animal or a player storage holder is no player. A character's inventory loaded at join is no event (no transaction).
  An item a mod gave in place of another with `Items.Replace` **is** an event, also when it is the same item (below).
- **Payload:** `Player`, `Item`, `DisplayName` (never null, as `ItemInfo.DisplayName`), `Count`, `Slot` (the first slot it
  arrived in), `ItemEntity` and `Ref` (gear: the item entity, the one the commit created for new gear), `Level` and
  `Rarity` (gear, read when posting; null for a stack or when `items.gear.read` is off), `Kind`, `Source`, `Pickup`, `Mod`,
  `Step`, and since 0.2.0-dev.32.11 `Replaces` and `ReplacesDisplayName` (the item an `Items.Replace` took the place of;
  `ItemInstanceRef.None` and "Nothing" otherwise; [Replacing an item](#replacing-an-item-since-020-dev3211)), and since
  0.2.0-dev.32.12 `SourceOrigin` and `SourceMod` (who made a pickup's loose source entity;
  [below](#who-made-a-pickups-source-since-020-dev3212)).
- **`Kind` (`ReceivedKind`, stable codes):** `Inventory` (taken out of another inventory: `Source` is that holder: a chest, a
  corpse, a villager, another player, a player storage holder), `World` (picked up or gathered: the game made the items and
  named the entity, a loose item or a plant, usually gone by the time of the event), `Created` (no source: crafting output, a
  reward, a refund, `Items.Give`), `Unknown` (moved in, nothing says from where).
- **`Pickup`** is true when the game sent its own pickup notice for them, as for any pickup: its PickupEvent (Kiln.Gameplay's
  `ItemPickupEvent`), the "+N" popup on the player's game, item-obtained knowledge. The game's pickups and loot-all, crafting
  output, `GiveOptions.Notify`, and a move with `MoveOptions.AsPickup` (below).
- **`Mod`** is the id of the mod whose Kiln call put them there (`Items.Give`, `Move`, `GiveEquip`, ...), `"kiln"` for Kiln's
  own work, null when the game did it (a player, a villager, a station).
- **Where:** the server world: a dedicated server, or the game of the player who hosts (every player of its world). A joined
  player's game posts none.
- **Cost:** Kiln hooks the game's inventory commit (the one function every inventory change commits through) at the first
  subscriber and never removes the hook; while nobody subscribes it costs one atomic load per commit. With a subscriber a
  transaction without an arriving item costs one pass over its op kinds; one with an arrival a few reads per inventory it
  touches. The thread's first read allocates scratch; queue growth can allocate. Source-origin checks have the additional
  cost below. Rows wait in a bounded queue (4096) for the next Pre.
- `Items.ReceivedEventsAvailable`, capability `items.received` (the sigdb feature of the same name, on both approved servers
  and the three approved clients; off on an older Kiln). The first subscriber registers a listener of the native table;
  `Capabilities.Why("items.received")` says why it is off.
- **Not covered:** items that change hands without an inventory transaction (none known); trading and quest rewards are
  covered as far as they pay through the game's inventory transaction, as the code read does (not seen in a lab yet).
- C: `kiln.items.received` v1 (`kiln_items_received.h`): `listen(owner, fn, user, &handle)` (one batch of 72-byte
  `KilnItemsReceived` rows per Pre), `end`, `status` (commits read, rows, dropped, truncated, faults, why it is off). v2
  (0.2.0-dev.32.11, check `header.size`): `listen_v2(owner, sizeof(KilnItemsReceivedV2), fn, user, &handle)`, 96-byte rows:
  the v1 row, then `replaces`, `replaces_stamp`, `replaces_item`, `replaces_slot` (any other record size is refused). The
  72-byte rows stay as they are; a v1 row of a replacement carries the flag `KILN_RECEIVED_REPLACES` only. v3
  (0.2.0-dev.32.12): `listen_v3(owner, sizeof(KilnItemsReceivedV3), fn, user, &handle)`, 184-byte rows: the v2 row, then
  `source_origin` (`KILN_RECEIVED_ORIGIN_*`), `source_owner`, `source_stamp`, `source_mod` (below). Evidence:
  `docs/re/items.md` section 25. Tests: `native/services/items/tests/received_test.cpp` (the rule on fake transactions,
  `received_logic_test.sh`), `move_test.cpp` mode `received` (the hook against the fake inventory world),
  `received_sigdb_test.py` (the five builds), `managed/tests/Kiln.Items.Tests/ReceivedTests.cs` and `ReplaceTests.cs`.

### Who made a pickup's source (since 0.2.0-dev.32.12)
A `World` event says who made the loose entity the items were picked up from: `SourceOrigin.Mod` when a Kiln spawn made
it, with `SourceMod` naming the mod; `SourceOrigin.Unknown` for everything else. Asked for by the owner so Auto Loot and
Loot Leveler can tell a mod's loot from the game's.

```csharp
Events.On<ItemsReceivedEvent>(e =>
{
    if (e.Kind != ReceivedKind.World) return;
    if (e.SourceOrigin == SourceOrigin.Mod) Log.Info($"{e.Player} picked up {e.DisplayName}, spawned by {e.SourceMod}");
});
```

- **`Mod`** when, at the pickup, the source is an entity a Kiln spawn made and still the same entity: Kiln.Spawn's
  `Spawn.Item` and the other `Spawn` calls, a native mod's `kiln.spawn` (`spawn`, `spawn_by`, `spawn_item`, `NoTrack` and
  `Transient` included), EMF's `give_item` and spawns, the Gate's worldState spawn action. kiln.spawn records every entity
  it creates the moment it creates it (who asked, and the entity's generation and SpawnTime), and checks the entity
  under the id at the pickup against that record ([Who made an entity](spawn.md#who-made-an-entity-since-020-dev3212)): an
  id the engine handed to another entity since, a despawned entity or another world's entity is `Unknown`.
- **`SourceMod`**: the mod id the spawn named (the calling mod's id for Kiln.Spawn, `"emf:<package>"` for EMF,
  `"kiln.survivors"` for Kiln's survivors), else the owner's mod (the Gate), else `"kiln"`; null unless `Mod`.
- **`Unknown`**, never a guess: the game's own drops (a chest's loot, an enemy's, a harvested plant), another loader's mod's
  spawns, an entity loaded from the save (no record survives a restart), an entity Kiln could not check (kiln.world's
  entity reads off on the build), and every event that is not `World`. **`Game` is reserved**: Kiln does not report it yet,
  since nothing proves the game made an entity; do not read `Unknown` as "the game".
- `Items.SourceOriginsAvailable`: `ReceivedEventsAvailable` and a kiln.items that reports origins (the v3 table) with a
  kiln.spawn that can check entities. False: every `SourceOrigin` is `Unknown`. `ToString()` adds `source spawned by <mod>`.
- **Cost:** only a transaction with a `World` row asks, once per transaction, inside the commit. An unrecorded source
  costs a registry lookup only. A recorded source adds kiln.world `entity_open` and `ecs_snapshot` (at most two attempts),
  then revalidates the record. These verified reads take short metadata locks and the snapshot allocates two 8-byte copy
  buffers; a cold world component catalog can allocate too. No service lookup or user callback runs here. An origin fault
  leaves the rows `Unknown` without disabling received events. `NoTrack` spawns whose generation could not be captured at
  creation stay `Unknown`; their game-facing timestamps are not changed to manufacture proof.
- Tests: `native/services/spawn/tests/origin_test.cpp` (every spawn path, `NoTrack`, the EMF calls, despawn, id and
  generation reuse, a world restart), `native/services/items/tests/received_test.cpp` (the v3 rows),
  `native/plugins/emf/tests/spawn_test.cpp` (EMF's `give_item`), `managed/tests/Kiln.Items.Tests/ReceivedTests.cs`. Not
  yet seen in a lab or a game.

## Replacing an item (since 0.2.0-dev.32.11)
`Items.Replace(owner, old, item, count, gear, options)` gives an item **in place of one particular item**, in one
transaction: `old` (an `ItemInstanceRef`: an event's `Ref`, a slot's `Ref`, a give result's `ItemChange.Ref`, `Items.Held`)
is taken out of its slot in `owner`'s inventories and the new item is created, in that slot when it fits there, otherwise in
an empty one; or neither happens. The new item's `ItemsReceivedEvent` then names the old one in `Replaces`, so another mod can
follow it: a looted piece to its levelled copy, its next tier, a re-rolled piece. Asked for by the owner for Auto Loot and Loot
Leveler (2026-12-02), whose salvage rules must apply to provably looted gear only.

```csharp
if (Items.ReplacesAvailable)
    _ = Items.Replace(player, looted, nextTier, gear: new Gear(Level: 30, Rarity: ItemRarity.Epic));

Events.On<ItemsReceivedEvent>(e =>
{
    if (!e.Replaces.IsNone)
        Log.Info($"{e.DisplayName} took the place of {e.ReplacesDisplayName} ({e.Replaces}), by {e.Mod}");
});
```

- **What the link proves.** Kiln checks the old item twice, never trusting the mod's word: when the replacement runs, its
  slot must be one of `owner`'s and hold exactly that item entity of that item, with Kiln's own stamp equal to the ref's (a
  forged, stale or destroyed ref is `SlotChanged`, nothing changes); and when the transaction commits, the row is linked only
  if the committed op list itself takes exactly that item entity (a removal, not a move) out of that slot of the same player
  the new item arrived in. So `Replaces` is never a ref a mod made up, another player's item, or an item taken in an earlier
  call. `Kind` is `Created`, `Mod` the replacing mod; the old item is gone (`IsAlive` false).
- **What does not link.** A `Take` and then a `Give` (two transactions), Kiln's own re-creation of gear (`Gems.AddSocket`,
  `KILN_ITEMS_REPLACE`: still no event at all), `Items.GiveEquip` with `Replaced.Take` (taking what is worn to make room is no
  statement that the new piece is a copy of it), and moves (`MoveOptions.AsPickup` included: a move keeps its item entity).
- **One for one.** `old` is gear (an item entity); a gear `item` comes as one piece (`count` 1, else `Refused`), a plain item
  in any count (one event of the whole count, with the link). Worn or held gear is `Refused`: the old item entity is
  destroyed. `GiveOptions.Notify` adds the game's "+N" popup and PickupEvent for the new item (a mod that reacts to pickups should
  skip its own replacements); `DryRun` says what would happen; all or nothing and no merging always hold.
- **Gem slots.** Gear with an **empty** gem slot is replaced (looted weapons often roll one); a gem in it is never destroyed.
  `Replace` reads the old item's gem slot when you call it (a gem in it: `Refused` at once, nothing is sent) and tells
  kiln.items what it saw; kiln.items reads the gem slot again **when the replacement runs, in the same transaction, right
  before the take** (through its own program's `WeaponGemSlot` accessor, nothing of the game's runs in between):
  - still empty: replaced. The empty gem slot goes with the old item entity (nothing is in it, nothing is lost). The new
    item is made as any give makes it: a weapon gets a gem slot only by the game's own roll at creation, or ask for one
    with `Gear.GemSlot` (`new Gear(Level: 30) { GemSlot = true }`, capability `items.pide_options`); it is never carried
    over;
  - a gem in it now (put in since you called): `Refused`, nothing changes;
  - a gem slot Kiln cannot read (no `WeaponGemSlot` accessor in kiln.items' program, a component that is no item stack, a
    gem slot by the item's ItemState without the component, a fault): `Refused`, nothing changes;
  - a gem slot that appeared or went since you called (the request named none and there is one, or the other way round):
    `SlotChanged`, nothing changes: read the item again and decide again.

  Kiln's own re-creation (`Gems.AddSocket`, `KILN_ITEMS_REPLACE`) still refuses any gem slot, empty or not. The gem-aware
  transaction program is optional: a world without `WeaponGemSlot` keeps the original kiln.items program and all its other
  operations. Without that optional program, or without kiln.world (kiln.items' own program registration, a fallback),
  the accessor is not there: gear with a gem slot is `Refused` as unreadable and kiln.log says so once
  ("no verified WeaponGemSlot read accessor").
- **Statuses:** a give's (`Done`, `SlotChanged`, `Refused`, `NoRoom`, `Unavailable`, `Invalid`, `Dropped`); only `Done`
  changed anything. Runs in the next sim step in kiln.items' program, like a give.
- `Items.ReplacesAvailable`: kiln.items with item instances (capability `items.instances`; the stamps are what the old item
  is checked against) and a kiln.items that takes declared replacements (status2 bit `KILN_ITEMS_HAS_REPLACE_LINKED`; an older
  Kiln: false, and `Replace` is `Unavailable`, "update Kiln", without sending anything).
- C: a give with `KILN_ITEMS_REPLACE_LINKED` (0x4000) and a `KilnItemsReplaceRequest` (`kiln_items.h`: the `KilnItemsRequestEx`,
  then `old_item`, `old_stamp` and `old_socket`; `slot` and `pide` name the old item, `item`, `count` and the gear options the
  new one; an older kiln.items refuses the flag). `old_socket` is the gem slot you saw on the old item:
  `KILN_ITEMS_REPLACE_SOCKET_NONE` (0, none) or `KILN_ITEMS_REPLACE_SOCKET_EMPTY` (1, an empty one: item instances'
  `KILN_ITEMS_INSTANCE_GEM` with `gem` 0); any other value is `KILN_ERR_INVALID_ARGUMENT`, and the checks above apply.
  The link: `kiln.items.received` v2 (above). Tests: `move_test.cpp` modes `replace` (the checks and the transaction, the gem
  slot cases: empty, a gem in it, unreadable, changed since the request, read right before the take) and `received` (the link through the hooked commit), `received_test.cpp` (the rule: refused
  links), `Kiln.Items.Tests/ReplaceTests.cs`. Not seen in a real game yet (the game calls are those of Kiln's re-creation and
  of items received, both lab-checked).

## Taking gear without its gem (since 0.2.0-dev.32.11)
`Items.TakeChecked(target, slot, dryRun = false)` takes everything in one slot as read, as `TakeSlot` does, but never destroys
a socketed gem. A plain take checks the slot, the item and the item entity when it runs (in the next sim step), not the
gem slot: a gem a player socketed between the read and that step was destroyed with its carrier (seen with Auto Loot's
salvage of chest gear). A checked take has kiln.items read the slot's item entity again **in the take's own transaction,
right before the removal**, through the same `WeaponGemSlot` accessor of its program as [Replacing an item](#replacing-an-item-since-020-dev3211):

```csharp
if (Items.CheckedTakesAvailable)
{
    ItemsResult r = await Items.TakeChecked(player, slot);   // slot: from Items.Read, a moment ago
    if (r.Status == ItemsStatus.GemSocketed) { /* a gem went in meanwhile: keep the item */ }
}
```

- **No gem slot, or an empty one:** taken (the empty gem slot goes with its item; nothing is in it). `Done`.
- **A gem in the gem slot:** `GemSocketed`, nothing taken.
- **Another item, or another item entity** in the slot (`InventorySlot.Ref`'s stamp, when the read had one: item instances
  on): `SlotChanged`, nothing taken. Without a stamp the slot, item and item entity are checked, as `TakeSlot` does.
- **The same item, moved since the read** (since 0.2.0-dev.32.12, a slot read with a `MoveMark`): `SlotChanged`, nothing
  taken, even when it is back in the same slot ([Move marks](#move-marks-taking-only-what-has-not-moved-since-020-dev3212)).
  If item instances switch off after a stamped request is queued, it reports `Unavailable`, nothing taken.
- **A gem slot Kiln cannot read** (no verified `WeaponGemSlot` accessor in kiln.items' program on this server, a gem slot by
  the item's ItemState without the component, a component that is no item stack, a fault): `Refused`, nothing taken. A
  checked take never takes gear blindly: without the accessor (no kiln.world, or its optional gem-aware program refused)
  every piece of gear is refused; plain stacks are still taken.
- A plain stack has no gem slot and is taken as `TakeSlot` takes it. `dryRun` runs every check and rolls back.
- `Items.CheckedTakesAvailable`: kiln.items, and a kiln.items that takes checked takes (status2 bit
  `KILN_ITEMS_HAS_CHECKED_TAKE`); an older Kiln: false, and `TakeChecked` is `Unavailable` ("update Kiln") without sending
  anything. `Take` and `TakeSlot` are unchanged.
- C: a take with `KILN_ITEMS_TAKE_CHECKED` (0x8000) and `KILN_ITEMS_EXACT_SLOT` (a slot required; `DRY_RUN` allowed), as a
  plain `KilnItemsRequest` (the gem slot only) or a `KilnItemsCheckedTakeRequest` (`kiln_items.h`, 48 bytes: the request,
  then `stamp`, the stamp `pide` must still have, 0 = none, and `reserved` 0; a stamp needs `pide`, and is
  `KILN_ERR_UNAVAILABLE` while item instances are off). The status `KILN_ITEMS_GEM_SOCKETED` (11) is a checked take's only.
  An older kiln.items refuses the flag with `KILN_ERR_INVALID_ARGUMENT`. Tests: `move_test.cpp` mode `checked-take` (a gem
  socketed after the request, an empty gem slot, none, a stamp mismatch, item instances switching off before execution,
  unreadable and faulting gem slots, no accessor, plain stacks with either no-entity word, the plain take unchanged, the
  request check), `Kiln.Items.Tests/TakeCheckedTests.cs`. Not seen in a real game yet (the game calls are those of a take
  and of the replacement's gem slot read).

## Move marks: taking only what has not moved (since 0.2.0-dev.32.12)
An item a player takes out of a chest and puts back into the same slot (A -> B -> A) keeps its item entity, its stamp and
its slot, so in 0.2.0-dev.32.11 a `TakeChecked` of the slot as read before that round trip still took it. Since
0.2.0-dev.32.12 kiln.items keeps a **move history**: every item entity has a move mark that changes whenever the item
moves, and stays the same while it does not.

- **What counts as a move:** every move the game's inventory commit makes (`items/InventoryCommit`, the hook of
  [items received](#items-received-since-020-dev3211)): a player's drag (also to another slot of the same chest and back),
  quick stack, move all, the sort, equip and unequip, loot-all, another mod's or another loader's move through the game's
  transaction, and Kiln's own (`Move`, `MoveChecked`, `MoveWithin`, equipment sets, layouts). "Moved" means moved at all,
  not only into another holder: a move inside one chest and back is a round trip too. Not seen: a loader that writes the
  game's inventory memory directly, bypassing the game's transaction.
- **`InventorySlot.MoveMark`** (`ulong`): the item's mark at this read (`Items.Read`). Gear only: 0 for an empty slot, a
  plain stack, and whenever marks are not available. Only equality means anything: reads outside a commit give the same
  mark until the item moves or the history is invalidated (so an unmoved slot normally reads as an equal record); a moved
  one, even back in the same slot, gets another. A read overlapping a commit gets an always-stale, nonzero mark; read again.
- **`Items.TakeChecked`** sends the slot's mark when it has one: kiln.items checks, in the take's own transaction right
  before the removal (with the stamp, before the gem slot), that the item's mark is still the read's. Moved since:
  `SlotChanged`, nothing taken; read the slot again to take it. A slot without a mark is checked as in 0.2.0-dev.32.11. A
  slot with a mark while kiln.items keeps no history any more: `Unavailable`, nothing sent.
- **`Items.MoveMarksAvailable`**: kiln.items, and a kiln.items that keeps the history here (status2 bit
  `KILN_ITEMS_HAS_MOVE_MARKS`). False on an older Kiln, a game build whose inventory commit Kiln does not know (feature
  `items.received` off), or after the history turned itself off.
- **It fails closed.** The history starts with the first read on the server (it places the commit hook then, if items
  received has not). Whatever it cannot be sure of makes every mark handed out so far stale, never fresh: a commit whose
  op list cannot be read whole, more than 65536 moved items remembered, a world that closes or starts, entity ids that
  start again. A take naming a stale mark is `SlotChanged`; read again. A commit the game then rolls back may count as a
  move. After 8 faults reading the commit the history turns off until a restart (kiln.log says why): reads give mark 0
  and `MoveMarksAvailable` is false.
- `Take`, `TakeSlot` and `Replace` are unchanged. `Replace` follows its item by `Ref` wherever it is when called (kiln.items
  checks slot, item entity, stamp and gem slot in its transaction), so there is no "slot as read" for it to keep.
- C: `read_marked(entity, info, slots, marks, capacity, out_count)` (appended to `KilnItemsApi` at 400; the table is 408
  bytes) is `read` plus `marks[i]`, the move mark of slot i's item entity (0: empty, plain stack, history off). It is taken
  as `min(mark, sequence before the read)`, so a move during the read can only make a mark stale. A read overlapping an
  original commit gets a nonzero, always-stale mark instead: recording the ops before the original commit is not proof
  that its moves have finished. This also covers an unreadable op list and nested commits; read again after the commit.
  Allocation failure while remembering moves invalidates all earlier marks rather than escaping into the game. A take with
  `KILN_ITEMS_TAKE_CHECKED | KILN_ITEMS_EXACT_SLOT | KILN_ITEMS_TAKE_UNMOVED` (0x10000) and a `KilnItemsUnmovedTakeRequest`
  (56 bytes: the `KilnItemsCheckedTakeRequest`, then `mark`, not 0, for `pide`, which is required) is `KILN_ITEMS_SLOT_CHANGED`
  when the item moved since, `KILN_ITEMS_UNAVAILABLE` when the history stopped after it was queued. At submit: the flag
  without a checked take, without the whole request, without `pide` or with mark 0, or a mark without the flag:
  `KILN_ERR_INVALID_ARGUMENT`; the history not running: `KILN_ERR_UNAVAILABLE`. An older kiln.items refuses the flag
  (`KILN_ERR_INVALID_ARGUMENT`) and has no `read_marked` (check `header.size`). No new sigdb name: the op kinds, item entity
  offset and commit are feature `items.received`'s.
- Tests: `move_test.cpp` mode `take-unchanged` (the history's rules; Kiln's own round trip A -> B -> A refused; an
  untouched item taken; the game's own transaction out and back, and inside one chest and back, refused; the stamp and gem
  checks with a good mark; a faulting or too long op list, a world reset; the request check; the history off after 8
  faults: `Unavailable`, marks 0, the plain checked take still works), `Kiln.Items.Tests/TakeUnchangedTests.cs`. Not seen
  in a real game yet (the game calls are items received's commit hook, lab-checked in 0.2.0-dev.32.11, and a take).

## Moves like a pickup (since 0.2.0-dev.32.11)
`MoveOptions.AsPickup` makes a move commit the way the game's own loot-all does: with the game's pickup notice. The game then
sends its PickupEvent with `to` as the receiver and `from` as the source (what Kiln.Gameplay's `ItemPickupEvent`, other mods
and other loaders read), the player's game shows the "+N" popup, and a player gets item-obtained knowledge, as for a pickup.

```csharp
if (Items.PickupMovesAvailable)
    await Items.Move(chest, slot.Slot, player, 0, MoveOptions.AsPickup);   // gear arrives as if the player had looted it
```

- Everything else is the plain move's: the same destination rules, ledger, statuses and rollback. Kiln arms the notice only
  after it decided to commit, right before the commit: a move that does not commit (`Refused`, `NoRoom`, `SlotChanged`, a dry
  run) sends nothing. `Partial`: the notice for what moved. Items never move differently, so nothing is duplicated or lost.
- Works for `Move`, `QuickStack` and `MoveAll` (not `MoveChecked`) into a player; a move into anything else (a chest) commits
  as a plain move, as `GiveOptions.Notify` does (the game never names a chest as a PickupEvent's receiver). The default
  `Move` is unchanged: no notice.
- `Items.PickupMovesAvailable`: moves work and this kiln.items arms the notice on this build (capability `items.move.pickup`,
  the sigdb feature; status2 bit `KILN_ITEMS_HAS_PICKUP_MOVE`). Otherwise the move is `Unavailable` and nothing moves (an older
  Kiln: "update Kiln"). C: `KILN_ITEMS_MOVE_AS_PICKUP` (0x20) on a move request.
- Not seen in a real game yet: the popup on a player's screen (no game client in a lab); the PickupEvent itself and
  Kiln.Gameplay's `ItemPickupEvent` are (the lab below).

### Lab results: items received and moves like a pickup (lab `dev32-itemsreceived-s1`, server 27054986 `d6037fd6…`, a lab bot)
The published 0.2.0-dev.32.10 server pack with this lane's kiln.items, `mods/tests/items-received-test` and one lab bot
player (tools/labbot); 34 PASS, 0 FAIL (`/mnt/Dongus/kiln-wave/dev32/out/items-received/lab/s1/lines.txt`):
```
PASS A: one ItemsReceivedEvent per item the loot-all moved, with its count (1 event(s))
PASS A: each from the container (Inventory), with the game's pickup notice, not a mod's
PASS A: the game's PickupEvent (ItemPickupEvent) for the wood, source = the container
PASS B: one ItemsReceivedEvent of 5 from the container (... Inventory from 2372141516, by items-received-test)
PASS B: a default move sends no pickup notice
PASS B: no ItemPickupEvent for a default move (0)
PASS C: the event says the game's pickup notice was sent
PASS C: the game's PickupEvent: 1 ItemPickupEvent(s), source the container, 5 in all
PASS C gear: one event with the same item entity 4967, Pickup, from the container
PASS C gear: level 5, rarity Rare
PASS D: Items.Give with Notify: Pickup (16 received 2 x Wood Logs (0x2b0cf1d5) Created, pickup, by items-received-test)
PASS E: neither sent an event or a pickup notice
PASS E: a move out of the player into another container: no event for the player
```
Not seen there: the game's walk-over pickup of a loose item (`Spawn.Item` at the bot's feet; the game did not collect it
within 250 steps: a bot only moves when moved), crafting output and trades into a player, a hosted world.

## From a joined client (since 0.2.0-dev.32.13)
`Items` reads and moves the **server's** inventories, so it needs Kiln on the server. `ClientItems` is for a mod that runs
on a **player's game client**: a player who joined someone else's world, on any server (with Kiln or without it), or a
hosting player's own client. It reads the inventories the server sent this client, and it sends the local player's item
moves the way the game's own inventory and chest windows send them. The server checks and runs each move as the player's
own drag, split or quick stack, and changes nothing it refuses. Kiln never writes a client inventory and never goes around
the server. Native: `kiln.items.client` v1 (`native/core/abi/services/kiln_items_client.h`, in kiln-items.dll).

Credit: GreeneyeDS's mods [Quick Deposit](https://github.com/Greeneye0/enshrouded-quick-deposit) and
[Find](https://github.com/Greeneye0/find-enshrouded) (MIT) found the game's client request path, its command and its
layout. Kiln used them as a reference: it reads every value per game build (sigdb `client.d/client-item-moves.json`,
kiln.types by name) instead of compiling them in. Their licence is in [licenses/QuickDeposit-Find-LICENSE.txt](../../../licenses/QuickDeposit-Find-LICENSE.txt) (shipped in THIRD-PARTY-NOTICES.txt) and [CREDITS.md](../../../CREDITS.md).

```csharp
// On a client tick (the game's main thread)
if (ClientItems.ReadsAvailable && ClientItems.MovesAvailable && Client.HasLocalPlayer)
{
    foreach (var chest in ClientItems.FindInventories(InventoryKinds.Containers))
    {
        var at = ClientItems.Position(chest);                 // where it is, for "near me"
        var name = ClientItems.ContainerName(chest);          // a player's Rename, or null
        if (at is { } p && Near(p) && ClientItems.Read(chest) is { UsedSlots: > 0 })
        {
            var r = ClientItems.QuickStack(chest);            // the game's quick stack into it (the R key held)
            if (!r.Ok) Log.Info($"not sent: {r.Reason}");
        }
    }
}
```

**Reads** (`[ClientMainThread]`, capability `items.client_reads`). The client world's own copy: the chests, players and NPCs
near the player as the game replicates them, as fresh as its last update (typically within a second of a change on the
server).
- `ClientItems.Read(entity)`: the inventory as `InventoryContents` (as `Items.Read`), or null (no such entity here, no
  inventory, no client world). Its slot ids are the ones `Move` takes. `Ref` is always `ItemInstanceRef.None` and
  `MoveMark` 0: item instances and move marks are the server's.
- `ClientItems.FindInventories(kinds)`: the entities with an initialized inventory (containers by default; players, NPCs,
  non-empty). Players' storages are not in a client world: `PlayerStorage` alone gives an empty list. Empty without a
  client world.
- `ClientItems.ContainerName(entity)`: a renamed container's name from the client world's `CustomPlayerStringsSystem`, or
  null (no name, or a client world without that table).
- `ClientItems.Position(entity)`: the entity's position in the client world, or null.
- Off on a dedicated server (`WrongSide`), and on a game build where kiln.items' reads (`items.read`) did not resolve;
  `FindInventories` also needs `items.scan`. Other threads: `InvalidOperationException`.

**Moves** (any thread, capability `items.client_moves`). Each call queues one request of the local player and returns at
once: `ClientMoveResult` (`Ok` = queued, never "moved"; otherwise `Reason` and `Refusal`).
- `ClientItems.Move(from, to, count = 0)`: one stack from slot to slot (a drag; `count` 1 to 65535 is a split).
- `ClientItems.QuickStack(chest)`: the game's quick stack from the local player into the chest (the server picks the stacks
  the chest already holds).
- `ClientItems.MoveAll(chest)`: the game's move all from the local player into the chest.
- `ClientItems.Transfer(ClientTransfer)`: any request with the game's own fields, the same `ClientTransfer` that
  `Items.Transfers.ParseAction` reads on the server. At most one of `RefillStacks`, `MoveAllStacks` and `Gifting` (the
  game's command carries one flag; two: `ArgumentException`). `Destroy` and `Gifting` are the game's own and are passed as
  they are; what the server does with them was not looked at.
- **Pacing:** one move per `ClientItems.MoveGapMilliseconds` (100 ms, Quick Deposit's pace) and per two client steps,
  all mods together, so 40 moves take about four seconds. The game's input carries one transfer at a time.
- **Follow a move:** `ClientMove.State` is `Queued`, then one of `Sent` (the game took the command; the server decides),
  `Cancelled` (`ClientMove.Cancel()` while queued, or the mod unloaded), `TimedOut` (still queued after 10 s: no frame
  ran, a loading screen) or `Dropped` (the client world stopped, the session changed, the local player went away, or the
  game's path faulted). Nothing comes back from the server for one move: read the inventories again to see what happened.
- **Refusals:** `Busy` (`MaxQueuedMoves`, 256, are queued), `Stale` (no client world or local player: the main menu, a
  loading screen), `ModUnloaded`, `Rejected` (a field outside its rule, or an amount or flag this game build does not
  name). `KilnUnavailableException` when `items.client_moves` is off: a dedicated server, an older Kiln, a game build whose
  request path sigdb or the build's reflection does not confirm, or after a fault.
- **How it works:** at the first move Kiln checks the game's `TransferItemToInventoryEvent` layout and its action and flag
  values by name against the build's reflection, and hooks the game client's UI command loop (`clientitems/UiCommandLoop`).
  At the start of a frame it builds at most one queued move into the UI command the inventory windows build (the
  transfer command id is read from the dispatcher's jump tables on each build: 0x2c on 26430625, 0x30 on 27054636 and
  27063612) and hands it to the game's UI dispatcher, which posts the event; the game's input writer sends it as the
  player's input. If the game client's world is not Kiln's client world, or a call faults, moves turn off until the game
  restarts (`ClientItems.Status.Detail` says why).
- C: `status`, `read`, `find_inventories`, `container_name`, `position`, `submit(owner, expected_session, move, id)`,
  `move_status`, `cancel`. `KilnItemsClientMove` (40 bytes): `amount` (`KILN_ITEMS_CLIENT_AMOUNT_*`: ONE, HALF, ALL, COUNT,
  DESTROY), `source_slot`/`target_slot` (KilnSlotId), `source`/`target` (entities), `count` (with AMOUNT_COUNT only),
  `flag` (`KILN_ITEMS_CLIENT_FLAG_*`: NONE, REFILL_STACKS, MOVE_ALL_STACKS, TO_ACTIONBAR, TO_BACKPACK, GIFTING). The C
  flags ToActionbar and ToBackpack have no C# shape (`ClientTransfer` has no field for them).
- Tests: `native/services/items/tests/client_items_test.cpp` (the command's layout check, the command id from the jump
  tables, the move's rules, the command a move becomes, the queue, the pacing, cancel, expiry, owners),
  `Kiln.Items.Tests/ClientItemsTests.cs` (the mirrors, what each shape sends, the refusals),
  `tools/sigport/tests/test_client_item_moves.py` (sigdb against the three client builds and their reflection).
- **Not seen in a game yet.** Everything above is checked statically (sigdb resolves on 26430625, 27054636 and 27063612;
  the captured event offsets equal each build's reflection; the command ids come from the jump tables) and offline. No
  move has been sent from a real client, and no client-world read, name or position has been seen in a game.

## Renaming a container (v9, since 0.2.0-dev.30.3)
`Items.SetContainerName(entity, name)` renames a chest or other container the way a player's Rename button does: on the
server, through the game's own rename, so the name replicates to every player, is in the next save, and shows in the
game's Rename screen and in `Items.ContainerName` like one a player typed (GitHub issue #112, thanks Fuzen777). Capability
`items.rename` (sigdb feature of the same name); `Items.ContainerRenameAvailable` adds the session: true only where the
server world runs. Since mod API 0.2.13. The guide: [modding/inventory.md](../modding/inventory.md#container-names).

```csharp
if (Items.ContainerRenameAvailable && await Items.SetContainerName(chest, "Ores")) Log.Info("renamed");
await Items.SetContainerName(chest, "");                        // clears the name
```

**Name rules**: the game's Rename field's (client 26430625, docs/re/items.md section 14): at most 48 characters (Unicode
code points: `Items.ContainerNameMaxChars`, the game data's `FbUiBundle.maxInputLengthForLabelledEntities`) and 64 bytes
of UTF-8 (`Items.ContainerNameMaxBytes`, the field's buffer); no control character but tab (U+0000-U+001F other than
U+0009, and U+007F: the field drops them); any script and emoji; kept as given, no trimming, whitespace-only allowed; no
profanity filter (the game has none on names; a player's client may filter what it shows). Kiln refuses where the field
would cut or drop instead of storing something a player could not have typed, and refuses text that is not well-formed
(a lone UTF-16 surrogate). "" clears the name: the server's rename does that, though the Rename field never sends an
empty name.

**What it does**, the steps of the game's rename handler (the message dispatcher's case for
`CustomPlayerStringClientMessage`), in the next Pre on the tick thread: the entity is checked again (it exists, it has an
initialized inventory that is neither a player's nor an NPC's); the world's tracked write of the object's
`CustomPlayerString` (replication, the save) marks it written and gives its old id, as the handler's first call does;
`set_string(old id, text)` stores the text in the world's string table, which releases the old name's record and queues
the new one for every client; the id (FNV-1a 64 of the text) then goes into the component or, for an object never named
before, a new component (`AddComponent`). Nothing that can fail runs between `set_string` and storing the id. A name the
object already has changes nothing. The string table holds at most 1024 different names (its record pool, and its map
when that is smaller); a rename that would need a new record past that is refused before `set_string`, which would
otherwise release the old name first.

**Outcomes**: refusals at the call throw: `ArgumentNullException` (null), `ArgumentException` (no entity, an entity that
does not exist or is not a container, a name too long, not valid text or with a control character; the message names the
rule), `InvalidOperationException` (a game client joined to another machine's world, or in its menu: no server world in
this process), `KilnUnavailableException("items.rename")` (an older Kiln, a game build whose rename is not known). The task
completes on the tick thread in the next step: `true` when the game took the name (also when the container already had
it), `false` when it could not run there (the entity went away or stopped being a container before the step, the string
table was full, the server world closed or did not step for 10 s); the reason is in kiln.log (`rename ticket ...`).

C (header size >= `sizeof(KilnItemsApi)` of v9, 384; feature `items.rename`): `container_rename(owner,
KilnItemsRenameRequest*, done, user, &ticket, &refusal)` checks the request (and on the tick thread the entity), fills
`refusal` (`KILN_ITEMS_RENAME_*` and a message) when it refuses, and queues the rename; `done` gets a
`KilnItemsRenameResult` in the next Pre (status, `changed`, `cleared`, `game_error`, steps, message). `rename_status`
(any thread): available, the feature, a server world here, counters. Renames run up to 64 per step, in order;
`cancel` / `cancel_owner` drop the callback, not the rename. The rules without game memory:
`native/services/items/rename_logic.h` (host test `tests/rename_test.cpp`: the text check and the steps against a fake
string table); the queue: `rename.cpp`; the game calls: `names.cpp`.

Symbols: `items/WriteComponentTick` (captured at the rename handler's own call, `@items/RenameHandler.site`),
`items/StringsInsert` and its two limits (`@items/StringsInsert.site`, `.fields`), with items.names' `items/SetString`
and `items/AddComponent` (`sigdb/symbols/server.d/items.json`; client and server builds).

## Item instances (v4): one particular item
Capability `items.instances` (sigdb feature of the same name: kiln.items v4 is there and its reads resolved). When it is
off (an older Kiln, an unknown game build: no offset is guessed), every member below throws
`KilnUnavailableException("items.instances")`, and the `Ref` fields of results and reads are `ItemInstanceRef.None`.
`Items.Held`, `Items.Equipped` and `Location` carry `[RequiresCapability("items.instances")]`.

The row comes from sigdb; Kiln.Items only lowers it, at its start (kiln.items decides the feature once, when it resolves):

| kiln.items has | The row | `Capabilities.Why("items.instances")` says |
|---|---|---|
| no table | unavailable, the reason of `kiln.items` (usually `service-missing`) | `items.instances is unavailable: kiln.items is unavailable: <why kiln.items is not there> (<reason>, from capabilities).` |
| a table without v4 | unavailable, `service-older` | `items.instances is unavailable: kiln.items v<n> has no item instances (update Kiln) (service-older, from capabilities).` |
| v4 with the feature turned off | unavailable: the reason of `items.read` with `needs items.read: <why>` when the inventory reads are what is off, else `faulted` with kiln.items' status detail (unless sigdb said why already) | `items.instances is unavailable: <that text> (<reason>, from capabilities).` |
| v4, on | sigdb's row stands | `items.instances is available.` |

The feature also goes off if kiln.items ever ran out of stamps (2^32 - 1 item entities in one process); the row does not
follow that, the members throw.
Reads only: nothing here writes a game component, so a client without Kiln sees nothing new.

| Member | Side, thread | What |
|---|---|---|
| `InventorySlot.Ref` | any (a value) | the item in the slot with the stamp of this read; `None` for an empty slot, a plain stack (no item entity), or the capability off |
| `ItemChange.Ref` | any (a value) | the item a give created or a take destroyed, with the stamp of its commit (a take's ref is not alive afterwards); `None` for a plain stack or a dry-run give |
| `MoveChange.Ref` | any (a value) | the item entity that moved; equal to its `Ref` in a read before and after |
| `Items.Held(player)` | `[ServerOnly][TickThreadOnly]` | the item in hand: what the running action uses, else the selected action-bar slot; `None` when empty, a plain stack, or not a player |
| `Items.Equipped(player, EquipmentSlot)` | `[ServerOnly][TickThreadOnly]` | the item in one of the 20 equipment slots of the game's `SlotSelection` (`EquipmentSlot` has the values of Kiln.Players' `PlayerEquipSlot`) |
| `item.Location()` (`ItemInstanceExtensions`) | `[ServerOnly][TickThreadOnly]` | `ItemLocation?`: where the item is now; null when it is gone or the ref is stale |
| `ItemLocation(Holder, Slot, Link, FlatSlot)` | value | `IsPlaced`, `IsSavedSlot`; see "Flat slots" |
| `ItemMovedEvent` (`Item`, `From`, `To`, `Cause`, `Step`) | `[ServerOnly]`, tick thread | a followed item moved; posted only while it has subscribers |
| `ItemMoveCause` | value | `Transaction` (Kiln's own stack move), `Transfer` (a quick stack or move all), `Observed` (the per-step read) |

`Held` and `Equipped` read `SlotSelection` by the game's own field names (`kiln.types`), as kiln.players does; without the
reflection they throw `items.instances` too. The data calls on an item (`Get`, `Set`, `Has`, ...) are in Kiln.Saves; Kiln.Saves
also decides which items are followed. Lab-only members (hidden, `[Experimental("KILNX001")]`): `Items.LabFollow(item, gone)`,
`Items.LabMoveUnseen(from, slot, to)` (a move kept from the tracker), `Items.LabInstancesStatus`.

```csharp
InventorySlot s = Items.Read(chest)!.Slots.First(x => !x.Ref.IsNone);
ItemInstanceRef sword = s.Ref;                          // this sword, not "a sword"
ItemLocation? where = sword.Location();                 // holder, slot, link, flat slot; null once it is gone
MoveResult m = await Items.Move(chest, s.Slot, other);
bool same = m.Changes[0].Ref == sword;                  // true: the item entity moved whole, stamp and all
ItemInstanceRef inHand = Items.Held(player);
```

### The stamp, and why it is enough
Every item entity (the "pide" of a stack of gear, a tool, a can) gets a 32-bit sequence number, never 0, new for every
item entity the process sees, delivered where the item entity is delivered: `KilnItemsSlot.reserved` (captured at the
read), `KilnItemsChange.reserved` and `KilnItemsMoveChange.reserved` (captured at the commit). An `ItemInstanceRef`'s
serial is that number in the Items place of `EntityRef` (`IdentitySources.Stamp(Items, n)`). Instance data is keyed by
(entity id, stamp), and every access compares both.

The requirement: when an item entity is destroyed and its id is given to another item entity, no caller may ever see
the old stamp for the new one. Evidence (server 26430253, exe `f0d824be…`; the same on 26404334), static:
- **One counter hands out every non-player id.** `createEntity` (`0x623ce0`) called with id 0 takes the next id with
  `lock xadd dword [storage + 0x498], 1` (`0x6247c3`). The job command queues' queued create (`0x5fb340` → `0x5fb3d0`),
  which createPide (`0x1b1920`, `call` at `0x1b1e9d`) uses for every new item entity, takes its id at queue time with
  `lock xadd` through the queue's pointer `+0x38` (`0x5fb49e`); the storage's setup stores `&storage[0x498]` into every
  queue's `+0x38` (`0x62d556`, `0x62d5a2`). The record loader (`0x7abd60`) creates item entities through `0x620ce0`,
  createEntity with the read-only id `0` at `0x1301130`. sigdb captures `0x498` from both places and refuses to start the
  feature unless they agree (`items/storage.next_id`, 2 votes; `items/queue.next_id`, 2 votes).
- **The counter only grows in a running world.** Its only writers in the ECS code are the storage constructors
  (`0x5f6ce8`: `:= 1023`) and `deserializeEntityGrid` (`0x613f8c`: `:= 1023`, or the value of the snapshot it loads at a
  world's set-up). Nothing that destroys an entity touches it (`destroyEntity` `0x63e8a0` removes the record only).
- **Explicit ids** come only from player slots (`0x628e20`: id = slot + 1, players 1..1023), the network's create message
  on a client (`0x677ba8`), the queued creates' own pre-taken ids (`0x6bf473`), and an engine sub-range with bit 31 set
  (`0x66e94e`). kiln.items never stamps an id below 1024 or with bit 31 set.

So within one world an id never names a second entity. The stamp table is keyed by id, forgotten when a server world
closes or starts, and also forgotten if the counter (read every Pre) is ever seen to go down. A take's commit leaves a
tombstone: the id reads as gone from then on, in the same step and the next. An id whose `ItemState` names another item
than its entry is treated as another item entity (a new stamp). The case nothing in kiln.items could see by itself (the
game frees an id and gives it to another item entity of the same item in the same world, with no signal) is the one the
counter rules out; the host test shows what the table would do then. Lab evidence: "Lab results: item instances" below.

### Reads
`read_instances` reads N item entities in one call (tick thread, Pre or Post): found or not, stamp, item id, holder
(the entity whose `InventorySetup` links the inventory), slot, link, flat slot, count, and the fields the game's record
builder (`0x72a9b0`) writes into the item's save record, read the same way: level (the `Level` attribute; the record keeps
its low byte), durability current and max, fuel current and max (through the attribute registry, the block must have
values and the attribute's group), dye (`ColorPaletteItem`), perks available and unlocked (`PerkContainerNew`, else the
older `PerkContainer`, counted up to its first empty perk), gem item and level (`WeaponGemSlot`; the level is the gem's
own item entity's `Level`). `KILN_ITEMS_READ_LOCATION` skips the record fields. `read_holder` reads every item entity of
one holder in flat-slot order. `instances_status` counts stamps, resets and mismatches and shows the id counter.

### Flat slots
The world and character savers (`0x72a520`, `0x72c6eb`) walk the 16 links of a holder's `InventorySetup`, save only
**Generic** (4) links, and number their slots `(Generic links before this one) x 8 + index`: a chest of three Generic
links has slots 0-23, link 1 index 5 is slot 13. That is `ItemLocation.FlatSlot` 0-255 (`IsSavedSlot`). A slot in a link
the savers do not number this way (equipment, currency, customization, a Virtual link's nested inventories) gets
`256 + (its inventory's position in the link tree) x 8 + index`: unique in the holder, stable while the links are, but not
a number the game saves.

### Following items: what the hooks see, and what only the per-step read sees
Kiln follows the items Kiln.Saves gives data (and `Items.LabFollow` in labs); nothing is read per step while nothing is
followed. In order:
1. Kiln's own `Items.Move` (a stack) names the item entity in its result: cause `Transaction`. A take that destroys a
   followed item reports it gone at once.
2. A transfer report (the game's quick stack or move all, also `Items.QuickStack` / `Items.MoveAll`) makes the tracker
   read again at once the followed items whose holder is the report's from or to: cause `Transfer`. A followed item makes
   the tracker register one report listener, which installs kiln.items' two transfer hooks (never removed; chained).
3. The per-step read catches the rest, within a budget: cause `Observed`, reported when two reads in a row agree, so a
   hooked report of the same move wins. 1 and 2 are not limited by the budget.
4. A fresh read through Kiln.Items' internal face (Kiln.Saves reads every item with data at each save) brings a followed
   item's location up to date (as an `Observed` move when it changed): the tracker is never older than the last such
   read. Kiln.Saves learns of such a move inside the read; mods get its `ItemMovedEvent` at the start of the next
   step, so no mod handler runs in the middle of a save's staging.

A followed item that is gone (not found, or the id holds another item entity) is reported once with its last placed
location and is no longer followed. A read that finds an item entity that exists but sits in no holder's slot changes
nothing: no move, no candidate, the last placed location stays. That is what a holder's teardown looks like: the holder
(a player leaving, a chest destroyed) goes in one call and its item entities one step later (the leave-order
investigation, `out/instances/t3/leave-order.md`), so the gone that follows carries the location in that holder.

#### The budget
Each step the per-step read reads, in one native call, the next **64** followed items of a rotation (in the order they
were followed) and, outside the rotation, up to **64** items a read found somewhere new one step earlier, until each is
reported or back where it was. Only a read that finds an item somewhere new adds such an item, so the rotation adds at
most 64 a step, and a step reads at most 128 items, whatever the number followed (lab cost below). With N items
followed:
- every item is read at least once every ceil(N / 64) steps;
- a move no hook names is reported at most **ceil(N / 64) + 1** steps after the step it happened in (the rotation's read
  that sees it, then the confirming read; it waits a step longer only when more than 64 items keep moving every step);
- a gone item is reported at most **ceil(N / 64)** steps after it went (no confirmation is needed).

| Followed | Read every | A move reported within | A gone item within | the move, at 20.9 steps/s (lab) | the move, at 60 steps/s (a hosted world) |
|---|---|---|---|---|---|
| 64 or fewer | 1 step | 2 steps | 1 step | 0.1 s | 0.03 s |
| 1,000 | 16 steps | 17 steps | 16 steps | 0.8 s | 0.3 s |
| 10,000 | 157 steps | 158 steps | 157 steps | 7.6 s | 2.6 s |

A dedicated server without players steps at about 21 to 25 steps a second. Nothing a save writes depends on this lag:
the store reads every item with data and every holder's item list fresh at each save (below).

Moves only the per-step read sees (they reach the inventories through the game's slot transfer `0x1b4550`, take/put
`0x1b9620` / `0x1b7100`, or its equip path, none of which kiln.items hooks; docs/re/items.md section 13 and the item
lifecycle notes):
- a player's single drag and drop, swap, split (half, one, a custom amount) between any two slots: the client's
  `inventoryTransferAction` without the RefillStacks / MoveAllStacks flags (`0x19f077`);
- a move between backpack and action bar (the ToActionbar / ToBackpack flags, `0x19f15c`);
- a player's own equip and unequip, and swapping the equipment set (`equipment_actions` `0x1472c0` → equipItem `0x1b4e70`
  → moveStack; `swap_equipment_set_actions` `0x147ee0`), except the move all equipItem runs itself (`0x1b5457`,
  `0x1b548a`), which the hook reports. Kiln's own `Items.Equip` / `Items.Unequip` name the item entities in their result
  (cause `Transaction`);
- a gift to another player (the Gifting flag; the same slot transfer);
- death: the items that go to the tombstone (`player_items_loot` `0x1aa7a0`, take and put per slot);
- the slot transfer the actor interaction code calls (`0x7ca86`);
- another loader's or plugin's own transaction (EMF's moveStack, shroudlink's `move_stack` outside quick stack).
Not moves: trash, destroy, crafting use, a player leaving (the item entity is destroyed: gone), a pickup, a join and a
world load (new item entities).

### Lab test
`mods/tests/instances-test/` (PASS / FAIL lines, "instances-test done: N PASS, M FAIL"): deploy it into a lab with a
copied world and no player, start, read kiln.log. Check 5 needs a restart: the first boot leaves
`kiln/data/instances-test/boot1.done` and waits for an autosave; stop and start the lab; the second boot compares.
`KILN_LAB_NO_ENTITY_SOURCES=1` starts the server without the entity sources (to see the identity checks fail).

## Equip and unequip (v5, since 0.2.0-dev.27)
Put an item a player has on, or take one off, through the game's own equip and unequip: the two functions its
`equipment_actions` program runs for a player's equip action, with all their checks. Capability `items.equip` (sigdb
feature of the same name; Kiln.Items lowers it when the table is older than v5, kiln.world is not loaded, or kiln.items
switched equip off). Evidence: docs/re/items.md section 16.

```csharp
InventorySlot ring = Items.Read(player)!.Slots.First(s => s.Item == ringId && !s.IsEquipped);
EquipResult on = await Items.Equip(player, ring.Slot, EquipmentSlot.Ring1);   // a named slot
EquipResult own = await Items.Equip(player, ring.Slot);                       // the slot the item names (null)
EquipResult off = await Items.Unequip(player, EquipmentSlot.Glider);         // into a free backpack slot
if (!on.Ok) Log.Info($"not equipped: {on.Reason}");                          // the one error rule: IKilnResult
```

| Member | Side, thread | What |
|---|---|---|
| `Items.Equip(player, from, slot = null, options = None, itemEntity = default)` → `Task<EquipResult>` | `[ServerOnly][TickThreadOnly]` | the stack in `from` (a slot of the player's own inventories) goes into `slot`, or into the item's own slot; what the slot held comes off as the game swaps it. `itemEntity`: the item entity the slot must still hold |
| `Items.Unequip(player, slot, options = None)` → `Task<EquipResult>` | `[ServerOnly][TickThreadOnly]` | what the slot holds goes into a free Generic (backpack) slot |
| `EquipOptions.DryRun` | value | run the game's call and roll it back: the result says what would happen |
| `EquipChangedEvent` (`Result`, `Player`, `Slot`, `Before`, `After`, `BeforeItem`, `AfterItem`) | `[ServerOnly]`, tick thread | once per committed change of `Equip` / `Unequip`, when its result arrives; also for two instances of one item type, and when the mod that asked unloaded before the change completed; none for a refusal or a dry run |
| `EquipResult` (`IKilnResult`) | value | `Ok`, `Reason`, `Status`, `Player`, `Slot` (for the item's own slot: where it went), `Unequipped`, `Item`, `ItemEntity`, `Ref`, `From`, `To`, `Replaced`, `ReplacedEntity`, `ReplacedRef`, `ReplacedTo`, `Message`, `GameError`, `Steps`, `DryRun` |

The one error rule:
- **refused** (a result, `Ok == false`, nothing changed): `SlotChanged` (the slot is not one of the player's, is empty, or
  holds another item entity; an unequip of an empty slot), `NoInventory` (no player character with that id in the
  world), `NoRoom` (an unequip with no free backpack slot: the game also shows the player its "inventory full" notice, as
  for their own unequip), `Refused` (the game refused: the item's EquipmentSlotType is not the slot's, `GameError` 0x11;
  or Kiln refused: the player is dead right before the transaction, or 1024 requests are waiting), `Unavailable` /
  `Dropped` (equip went off, or the server world closed, after the call); a request whose player left before it ran comes
  back `NoInventory` (the next player in the slot gets the same entity id: a request runs only for the session it was
  made for);
- **bad argument** (`ArgumentException`): player or slot none, a value outside `EquipmentSlot`;
- **bad argument** also: option bits other than `DryRun`;
- **capability off** (`KilnUnavailableException("items.equip")`): an older Kiln, a game build without the two functions,
  no kiln.world or kiln.players, no death check on this build (`Actor.currentState` and `StateFlag.Dead` by the game's
  reflection), equip switched off after a fault, or a game client with no server world (its menu, or joined to another
  machine's world, or a world that stopped: the row is then unavailable for the session, reason `session`, and comes back
  when a server world runs here again), or the core's session query that does not answer (its tick delivery faulted:
  nothing would complete a request, so the row goes off).

How it runs:
- The game's equip takes the player from the running program's **current entity**, not from an argument, so it can only
  run in a program that iterates the player. kiln.items registers a second program through kiln.world,
  `kiln_items_equip` (an entity program over every entity with `PlayerInput`, with kiln_items' accessors), and builds
  the transaction there as `equipment_actions` does. Without kiln.world there is no equip.
- A request runs in the next sim step; its task completes on the tick thread one step later. At most 4 requests of one
  player run per step, 1024 wait at most; a request that has not run after 10 s comes back `Dropped`.
- **With the player's own input**: the game's `equipment_actions` runs first in a step, `kiln_items_equip` later. Both
  happen, the player's first; a request whose slot the player just emptied comes back `SlotChanged`. Kiln never writes
  the player's input (`PlayerInput`, `ServerConsumedPlayerInput`), so no action of the player is held, skipped or run
  twice.
- A refusal rolls the whole transaction back: the inventory is as it was.
- The change reaches players through the game's own replication; equipment is not predicted by a client
  (`equipment_actions` is host only), so a player's game shows the server's equipment. `EquipChangedEvent` reports each
  committed change of Kiln's exactly; Kiln.Players' `PlayerEquipmentChangedEvent` is the poll that also sees the
  player's own changes (every four steps, by item type: it misses one ring replacing another of the same type, and an
  equip and unequip between two polls). Kiln.Saves' followed items see the move at once (cause `Transaction`).
- A dead player: refused right before the transaction, from the iterated player's `Actor` (a declared read of
  `kiln_items_equip`; the game's own equip has no such check). The C table does the same.
- The session: a request for a player entity (1..1023) captures the player's session at the call (kiln.players: the
  connection handle with the slot's generation) and is checked in the Pre of the step it runs in against the game's own
  player record of that slot, read then (kiln.players' scan of that step may come later): the same handle, in game, the
  same entity. A request runs only in a step whose Pre checked it. A build where the records cannot be read refuses
  such requests (`Refused`); a player who left comes back `NoInventory`.
- A mod that unloads while its request waits: the request still runs, and its change is reported (`EquipChangedEvent`,
  Kiln.Saves' followed items); only the mod's task is never completed. kiln.items holds the request under Kiln's own
  owner, so releasing the mod's owner does not drop the report.
- The vanity slots take armour of the same body part (the game's table); the four building-material values of the game's
  `EquipmentSlot` are not equipment slots (`SlotSelection.equipment` has 20 entries) and are not offered.

C (v5, header size >= `sizeof(KilnItemsApi)` with `equip`): `equip(owner, KilnItemsEquipRequest*, done, user, &ticket)`
(`equipment_slot` is the game's `keen::EquipmentSlot`: 0-16, 21 HookShot, 22 Glider, 23 Backpack, or
`KILN_ITEMS_EQUIP_ANY`; flags `KILN_ITEMS_EQUIP_UNEQUIP`, `KILN_ITEMS_EQUIP_DRY_RUN`), the callback gets a
`KilnItemsEquipResult` on the tick thread in Pre; `equip_status` says whether it runs and why not. `cancel(ticket)` and
`cancel_owner` drop the callback.

Lab: `mods/tests/items-test` (`EquipTest.cs`, on a spawned `1_Player` character; `kiln/data/items-test/equip-only` runs it
alone): unequip, equip into a named slot, a swap, the item's own slot, a dry run, `PlayerEquipmentChangedEvent` after each,
and every refusal above leaving the inventory as it was, counts and item entities included; `EquipChangedEvent` once per
change (two rings of one type, an equip and an unequip of one slot in one step, both run in order) and never for a
refusal or a dry run; a full queue; a player killed after the call and before the transaction, refused: 41 PASS on server
26430253 (lines in docs/re/items.md section 16). Not checked in a lab: a slot reused by a new connection (no second client
there; the host test checks the rule), a remote client, a request queued when the core's tick delivery faults.
A dry run into the item's own slot cannot name the slot (`Slot` null): the game writes the selection only at its commit.
What a player sees is the guided checks `items.equip` and `items.unequip` (mods/tests/client-pass, session 1).

## Equipment sets (v6, since 0.2.0-dev.29)
A player's 20 equipment slots changed in **one inventory transaction**: every slot a set names changes, or none does,
with one exception, `InvariantFailure`: the game's transaction left the inventory neither as asked nor as before, or the
game faulted inside it (then the inventory may be in an unknown state, and sets and single equips go off until the server,
or the hosting player's game, restarts; "The transaction" below).
`Items.CaptureSet` reads what a player wears as an `EquipmentSet`, a mod builds a subset (or keeps the capture),
`Items.PlanSet` checks it against a snapshot taken now, and `Items.EquipSet` applies it: one request, one
`PlayerEquippingEvent` for the whole set, one transaction inside `kiln_items_equip`, one result. Capability
`items.equip_sets` (sigdb feature of the same name over the game's equip functions and the commit's own rollback
guards; Kiln.Items lowers it when the table is older than v6, `items.equip` or `items.instances` is off, kiln.decisions or
kiln.window_clock is not here, this build's component layouts are not the ones the snapshot reads, or kiln.items switched
sets off after an invariant failure, until the server, or the hosting player's game, restarts). Chapter 10 of the dev.28 dossier is the contract.

```csharp
EquipmentSetCaptureResult day = Items.CaptureSet(player);         // all 20 slots, empty ones as EmptyEquipment
var rings = day.Set! with { Entries = day.Set!.Entries.Where(e => e.Slot is EquipmentSlot.Ring0 or EquipmentSlot.Ring1).ToArray() };
EquipmentSetResult r = await Items.EquipSet(player, rings);       // only the two ring slots; the rest stays as it is
if (!r.Ok) Log.Info($"{r.Status}: {r.Reason}");                   // a refusal is a result: nothing changed
using var plan = Items.PlanSet(player, rings).Plan;              // the steps, without changing anything
```

| Member | Side, thread | What |
|---|---|---|
| `Items.CaptureSet(player)` → `EquipmentSetCaptureResult` | `[ServerOnly][TickThreadOnly]` | the 20 slots as a set: `InstanceEquipment` (an item with its own entity), `StackEquipment` (a plain stack: arrows, bait), `EmptyEquipment`; scoped to this process, server world and session of the player. Reads only, holds no snapshot |
| `Items.PlanSet(player, set)` → `EquipmentSetPlanResult` | `[ServerOnly][TickThreadOnly]` | a snapshot taken now and the plan: the game's equip and unequip calls in order (`Steps`), the free backpack slots they need (`RequiredFreeSlots`), `ValidThroughStep`. The plan holds the snapshot until it is applied, disposed, 250 steps pass, the mod unloads or the world stops |
| `Items.EquipSet(player, set, options)` → `Task<EquipmentSetResult>` | `[ServerOnly][TickThreadOnly]` | a fresh snapshot and plan, then the set in one transaction |
| `Items.EquipSet(plan, options)` → `Task<EquipmentSetResult>` | `[ServerOnly][TickThreadOnly]` | the plan's set against the plan's snapshot (used up: a plan applies once) |
| `EquipmentSetResult` (`IKilnResult`) | value | `Status`, `Reason` (it starts with its code: `NoRoom: ...`), `Player`, `Ticket`, `Decision`, `DryRun`, `Committed`, `MayHaveMutated`, `FailedOperation`, `GameError`, `Changes` (one `EquipmentSlotChange` per slot a commit changed) |
| `EquipmentSetChangedEvent` (`Player`, `Ticket`, `Outcome`, `Changes`) | `[ServerOnly][TickThreadOnly]` | once per committed set, when its result arrives, also when the asking mod unloaded first; not for a dry run, a refusal or a cancel |
| `EquipmentSetFaultedEvent` (`Result`) | `[ServerOnly][TickThreadOnly]` | an invariant failure: the inventory is neither as asked nor as before, or the game faulted (`MayHaveMutated`: it may be in an unknown state; without it, a fault in a read before the transaction, nothing was changed); sets and single equips are off until the server, or the hosting player's game, restarts, other item calls still run. Posted after an `EquipmentSetChangedEvent` of the same ticket when the changes could still be read: the two are not exclusive (chapter 10 §4.4 asks for both) |
| `EquipmentSetJson.Serialize(set)` / `Deserialize(json)` | any | the session JSON (schema 1): a round trip for this session and for logs, never a saved loadout |

| `EquipmentSetStatus` | `Ok` | Means |
|---|---|---|
| `Done` | yes | every named slot changed, committed in one transaction |
| `NoChange` | yes | every named slot held what the set asks already (or no entries): no decision, no transaction, no event |
| `Simulated` | yes | a dry run: the transaction ran, was rolled back and the snapshot compared equal; `Changes` is empty (the plan's steps say what it would do) |
| `Canceled` | no | a `PlayerEquippingEvent` handler canceled the set: nothing ran |
| `StaleSnapshot` | no | another process, server world or session of the player, or the inventory changed since the snapshot (also by a decision's handler): nothing ran |
| `Refused` | no | refused before or during the transaction (`NoRoom`, `UnsupportedCycle`, `UnsupportedBackpack`, `OmittedSlotWouldChange`, `StackMerge`, `SlotType`, `NotHere`, `SnapshotBudgetExceeded`, the game refused a step: `FailedOperation`, `GameError`); after a transaction it was rolled back and compared equal |
| `CommitRolledBack` | no | the game's commit rolled the transaction back by itself; compared equal to the snapshot |
| `Dropped` | no | never ran: the world stopped, the asking mod unloaded before it ran, it waited 250 steps |
| `InvariantFailure` | no | neither as asked nor as before, or the game faulted inside it (`MayHaveMutated`) or in a read before it (nothing changed); sets and equips go off until the server, or the hosting player's game, restarts |
| `Unavailable` | no | sets went off after the call was accepted |

The one error rule: a bad argument (`ArgumentException`): a null or zero scope, a null entry or selection, a slot named
twice, a value outside `EquipmentSlot` (the building materials and the main hand are not equipment slots), one item or
one stack selected twice, an item ref without a kiln.items stamp, a stack without its item, slot or a positive count, a
player that is not the set's, unknown options. Capability off: `KilnUnavailableException("items.equip_sets")`. Everything
else is a result.

The rules (chapter 10 §4.2-4.5):
- **Omitted means unchanged.** A set names the slots it changes; `EmptyEquipment` takes off what a slot holds (into the
  first free Generic backpack slot); an empty slot asked empty is no change. `StackEquipment.ExpectedCount` is a guard
  (the stack must still hold that many), not a split: the whole stack moves.
- **Session only.** A set's scope is the process nonce (kiln.window_clock), the server world's epoch and the player's
  identity (kiln.decisions' `EventEntityKey`: the connection session of a player slot, the spawn time of anything else).
  A set from another process, world or session comes back `StaleSnapshot`; nothing in it is re-resolved. Keep sets in
  memory for the current session and forget a player's when they leave; nothing is saved (the session JSON is for logs and
  this session).
- **The snapshot.** Canonical copied bytes, compared byte for byte, never a revision counter or a hash: the player's
  InventorySetup tree (the root and every Virtual node it reaches: their ordered links and counts), every leaf inventory
  (eight `{item, count, item entity}`, empty stacks all zero), `SlotSelection`'s 20 equipment slots and two action bars,
  every item entity's kiln.items stamp, `ItemState` slot and item and `OwnerRelationship` owner. Left out: the selected
  hotbar slot, the item in hand, the materials, durability, fuel, perks and level. A tree beyond 64 setups, Virtual links
  below depth 3 or 32 inventories, a cycle or a link that cannot be read is a refusal (the inventory reads elsewhere stop
  there silently; a set never runs on a cut tree). 256 snapshots live at most, 16 per mod; a full budget refuses
  (`SnapshotBudgetExceeded`), it never evicts another mod's plan.
- **The plan.** Items into equipment slots that are empty first, in numeric slot order; then the slots to be emptied;
  then items into slots that hold another item (the game's equip swaps: what the slot held goes to the source slot);
  plain stacks (arrows, spells, bait, which the game equips where they lie) last. Each source is found again by its item
  entity after the steps before it. At most 128 steps. Refused before anything is touched: no free backpack slot for an
  unequip (`NoRoom`), **more than one slot that holds an item getting another one, or a slot emptied after such a swap**
  (`UnsupportedSwaps`: on this game build the commit then points the swapped slot at the item that came off; the
  rollback matrix below; apply it as two sets), a backpack change (`UnsupportedBackpack`: its contents move with it), an
  item worn in a slot the set leaves out, a stack of the item type its slot already holds (the game could merge them
  instead of swapping), an item that does not fit its slot. Two worn items exchanged between their slots (a cycle) go
  through a free backpack slot (`UnsupportedCycle` without one). A backpack change stays refused until its rollback matrix
  has run.
- **The decision.** In the Pre after the call kiln.items files one kiln.decisions request of kind 18 for the set; Kiln's
  dispatcher posts one `PlayerEquippingEvent` with a `SetEquipmentChange` (the ticket, the snapshot, the set, `DryRun`).
  Cancel: `Canceled`, nothing runs. A handler that changes the inventory makes the set `StaleSnapshot` at its check.
  Without a decision consumer, with a full queue, a timeout or a released capability the set goes on (kiln.decisions
  fails open). Subscribing to `PlayerEquippingEvent` needs `events.equip`.
- **The transaction.** In the Pre of the step it runs in the player's session and identity are checked again; inside
  `kiln_items_equip` the snapshot is read again through the program's own accessors and compared before the
  transaction, the plan is made again from it (a caller's steps are never replayed), every step is staged on one
  transaction set up as the game's `equipment_actions` sets up its own, and the terminal state is checked against the
  request and the snapshot: a refusal rolls back once and compares, a dry run rolls back once and compares (never
  commits), the commit's own rollback conditions (flags bit 0x40, no InventoryEmptyState accessor with touched
  inventories) refuse before the commit, the commit is called once and never followed by a rollback, the arrays are freed
  once. "As it was" after a refusal, a dry run or a commit that rolled back by itself is two comparisons in the same
  program update: the canonical snapshot, and every byte of the seven components the program declares (Fuel,
  Inventory, InventoryEmptyState, InventorySetup, ItemState, OwnerRelationship, SlotSelection) of the player, every
  setup node, every inventory and every item entity, read before the transaction opened; a difference in either (an
  item's fuel, its level or rarity byte, an empty-state flag) is `InvariantFailure`. A part this build's program does not
  declare is not compared (it cannot write it either): kiln.log says which once, at the first set, and the capability
  row's text carries it; a component that cannot be read whole before the transaction refuses the set before anything
  changes, and one readable before and not after the rollback is `InvariantFailure`. Durability, level and perks are
  other components (Durability, Level, PerkContainer), which the program cannot write; Kiln does not compare them (the
  lab's rollback series did). After a set that succeeded: every named slot as asked, every slot left out as it was, and
  every stack, item entity, stamp and owner, the tree and the action bars conserved (an item may move); nothing else is
  compared after a commit. A mismatch or a fault: `InvariantFailure`, sets (and equip) go off; nothing is repaired.
- **A fault inside the transaction is not rolled back.** The game's rollback replays the operations its transaction
  recorded; a structured exception inside its equip, unequip or commit may have left that record half written, so asking
  for a rollback could undo a write that never happened or miss one that did. No lab probe has shown the rollback safe
  after a fault (the dev.28 dossier proved commit and rollback for staged equips only), so kiln.items stops: no further
  engine call, no read, no free. The result is `InvariantFailure` with `MayHaveMutated` and a reason that says the
  inventory may be in an unknown state; `EquipmentSetFaultedEvent` carries it; kiln.log has an error line with the
  player, the server step and the set's step; the capability row `items.equip_sets` keeps that reason until the server,
  or the hosting player's game, restarts (on a hosted world the process is the game), and single equips are off too. A
  fault in one of the set's reads before the transaction opened is reported the same way (the event, the log line, sets
  and equips off), without `MayHaveMutated`: nothing was changed.
- **What stays on after a fault.** Moves, gives, takes and fuel writes (`Items.Move`, `Give`, `Take`, `Items.Fuel`) keep
  running after an "unknown state" fault: the player can still move their own items by hand, and Kiln's own jobs are no
  riskier than that (owner's decision, 2026-11-15). The reason text says so ("sets and equips are off ...; other item
  calls still run").
- **Order.** FIFO by request with the player's single `Equip`/`Unequip` requests (setorder.h, host test
  `setorder_test.cpp`): at most one set per player and step, and only the player's oldest set (a later set that is ready
  waits for an earlier one still being decided); a single request waits for every set of the player asked before it; a
  set waits for every single request asked before it. 256 sets queued at most (`Refused`, try again).
- **Ownership.** Kiln.Items submits under Kiln's own owner and names the asking mod as the snapshot's owner, so a
  committed set is reported (`EquipmentSetChangedEvent`) even when the mod unloads first; a mod's sets that did not start
  end `Dropped` at its unload; its tasks are left alone. A result kiln.items never sends within 400 steps ends the task
  `Dropped` and switches sets off (a lost result must not hang a mod).
- **What runs for a server whose mods use no set:** `kiln_items_equip` is equip's program (registered when equip is on);
  sets add an atomic check to it and to equip's Pre, and nothing else: no hook, no snapshot, no decision.
  kiln.window_clock, kiln.decisions and the component layouts (kiln.types) are looked up once, at the first status
  query of `items.equip_sets` (Kiln.Items' capability refresh asks at boot and on its heartbeat) or the first set call,
  whichever comes first; this happens on every server, also when no mod uses a set.

C (v6, header size >= the member's end): `set_capture(owner, player, KilnSetSnapshotV1*)` (world thread, Pre or Post),
`set_release_snapshot(owner, token)`, `set_status(KilnSetStatusV1*)`, `set_plan(owner, token, entries, count,
KilnSetPlanV1*)`, `equip_set(owner, KilnSetRequestV1*, KilnSetDoneV1, user, &ticket)` and `set_cancel(ticket)`; the
entries are kiln.decisions' `KilnSetOpV1`. `done` runs once, on the tick thread in Pre (or on the thread that stops the
world), with a `KilnSetResultV1` valid during the call. A native caller other than Kiln names itself (or 0) as the
snapshot's owner; `cancel_owner` drops its queued sets.

Lab: see "Lab results: equipment sets" below. What a player sees (one decision, both rings and the helmet at once, no
in-between state on the player's own screen) is the guided check `10-items.equip-set`, and what a second player sees
`10-items.equip-set.observer` (mods/tests/client-pass; it needs a second player in a hosted world). Both prepare a
supported set (the three target slots emptied first) and put the player's own gear back with fresh plans, asserted.

### Lab results: equipment sets (lab `dev29-10`, server 26430253 `f0d824be…`, the standard lab save, no player)
`mods/tests/equipment-sets-test` on a spawned `1_Player` character: a stand-in for a player, so these rows show Kiln's
machinery on the game's own transaction, not what a player's client shows. With `kiln/control/systems.parallel` (the
game's programs forced onto its workers, players mask 0x8000) 12 of the 16 sets of the full run ran on a worker thread
and 4 on the world thread (each result's log line says which). `kiln/data/kiln.items/sets-lab` injects faults into
real runs.

- Full run: 28 PASS, 0 FAIL: SET-CAPTURE (20 unique slots, the scope), SET-EMPTY / NOCHANGE (no decision, no
  transaction), SET-OMITTED (one Ring0 entry, the other 19 slots and the hand unchanged), SET-EMPTY (an explicit empty),
  SET-SINGLE-DECISION (one `SetEquipmentChange` for three slots; a cancel leaves everything), SET-DRY, SET-ROLLBACK (the
  game's equip refused at the first, a middle and the last step: Refused, kiln.items' snapshot compared equal after the
  rollback), SET-COMMIT-ROLLBACK (the commit's rollback bit: refused before the commit; committed anyway: the game's
  commit rolled back by itself, `CommitRolledBack`, no second rollback), three slots in one transaction, a single swap,
  SET-SWAPS (three occupied slots refused before mutation), SET-SNAPSHOT (a give after the plan: StaleSnapshot before the
  transaction; a plan applies once; a disposed plan is stale), SET-CALLBACK (a cancel before it ran: Dropped once; the
  copied changes still right three steps later), SET-SESSION-ONLY (a JSON round trip applies; another process, world or
  life: StaleSnapshot), SET-CYCLE (two worn rings exchanged through a free slot, and the same refused at its last step),
  SET-BACKPACK (refused), SET-INVARIANT last (a faked mismatch after a real commit: `InvariantFailure`, the real change
  reported, one `EquipmentSetFaultedEvent`, sets off and `CaptureSet` throwing afterwards).
- The rollback matrix (`kiln/data/equipment-sets-test/matrix` with `kiln/data/kiln.items/sets-matrix`, one fresh character
  per form). First run, the order of 0.2.0-dev.29's first build (swaps in numeric order): 11 of 14 forms committed exactly;
  **a swap followed by another equip, by a second swap or by a removal left the swapped slot's selection pointing at the
  backpack slot the old item went to** (`InvariantFailure`; a swap alone, an equip into an empty slot followed by a swap,
  arrows after a swap and the cycle were exact; arrows are equipped where they lie). Second run, with the order above
  and `UnsupportedSwaps`: 15 of 15 forms as expected (the three forms that failed are reordered and exact, two swaps are
  refused before mutation; a removal then a swap, two equips into empty slots then a swap then arrows, the cycle: exact).
- After the review (merged tree, 2026-11-15; logs `out/10/lab-r3-series-kiln.log` .. `lab-r6-matrix-kiln.log` of the dev.29
  wave): full run 29 PASS, 0 FAIL (the rows above and SET-FIFO: a set's dry run, the same set and a single equip asked in
  one step: Simulated, Done, Done); the matrix again 15 of 15 forms as expected, now with the commit's conservation check.
- **The rollback series** (`kiln/data/equipment-sets-test/series`, `mods/tests/equipment-sets-test/Series.cs`): one
  stand-in with items that carry their own data (two shields with a level, a rarity and unlocked perks, a sword with a
  level and a perk, a grappling hook and a pickaxe with lowered durability, a watering can with its fuel set). For each
  form a plan can take on this build (empty targets: a shield, a hook, a ring and a helmet; removals; the one swap; plain
  stacks; arrows in place; the cycle through a free slot; a form mixing a removal, an empty target, the swap and arrows) a
  failure at every operation (the game's equip refused at step k), after the last one (the commit's rollback bit), at the
  commit (the game's commit rolling back by itself) and a dry run: 38 rollbacks, each Refused, CommitRolledBack or
  Simulated with kiln.items' full comparison equal (every byte of the program's seven components of every entity of the
  tree, in the same program update) and the test's own read of every byte of those components and of Durability, Level,
  PerkContainer, PerkContainerNew, NetworkDurability, NetworkFuel, NetworkLevel and ItemEquippedLifetime equal. Each form
  then committed: Done, as asked, and every item's own bytes as before. Equipping changes two fields of an item on
  purpose: ItemState's equipped bit (0x08 of `itemState`) and OwnerRelationship, which names **the inventory that holds
  the item** (the backpack's or an equipment page's), not the player. The first version of the commit's conservation check
  (the review's) read the owner as identity and failed every set that moved an item between the backpack and an
  equipment page; it now requires the owner to follow the item's inventory (or stay what it was when it named anything
  else). 48 PASS, 0 FAIL. Every form a plan can take stays on.
- **A save and a restart cannot be shown in a lab:** the game does not load a spawned `1_Player` from a dedicated server's
  world save (a character is its client's own), so SERIES-RESTART found no character. After a rollback the program's
  components are byte for byte what they were, so a later save writes what it would have written without the set; what a
  committed set leaves after a save and a reload of a real character is the guided checks `10-items.equip-set.persist` and
  `10-items.equip-set.persist.after`.
- Not run: a backpack change (refused), a set while a player is in the world (the lab has no client), a set whose server
  world stops while it waits, the 250-step timeout, a set from a native caller, derived stats and set bonuses read per
  program boundary (chapter 10 §8: no attribute snapshot was taken), a fault of the game inside the transaction (only the
  host test injects one).

## Equipment layouts (kiln.items.layout, since 0.2.0-dev.32.1)
A player's worn gear **and** the player's own backpack and [PlayerStorage](player-storage.md) cells changed together in
**one inventory transaction**: a saved loadout swapped in one action, also with a full backpack, every removed piece
going to an exact cell you name, the same item entities (gems, durability, level, perks) moving. Either every slot and
cell is as the layout says, or nothing changed; the one exception is `Indeterminate` (below). Thanks **Enhok**
([#168](https://github.com/frostdev-ops/kiln/issues/168), on top of #128's storage). Capability `items.equip_layouts`
(Kiln.Items' row: `items.equip_sets` plus the layout table; the game's selection removal and slot transfer, feature
`items.give_equip`). C: `native/core/abi/services/kiln_items_layout.h` (`kiln.items.layout` v1, `apply`, `status`).

```csharp
var book = spellbook;                                     // a PlayerStorage of this mod
var scope = Items.ScopeOf(player)!;                       // this session of the player
var r = await Items.EquipLayout(player, new GearLayout(scope, [
    // the worn helmet returns into the cell the crown comes from (an exchange), the second ring likewise
    GearLayoutSlot.Replace(EquipmentSlot.ArmourHead, helm, book.Slot(player, 0), crown, book.Slot(player, 0)),
    GearLayoutSlot.Replace(EquipmentSlot.Ring0, ringA, book.Slot(player, 1), ringB, book.Slot(player, 1)),
    GearLayoutSlot.Clear(EquipmentSlot.Shield, shield, book.Slot(player, 7)),   // an explicit clear into a free cell
]));
if (r.Indeterminate) Log.Warn($"read the gear back first: {r.Reason}");
else if (!r.Ok) Log.Info($"{r.Status}: {r.Reason}");         // nothing changed
```

| Member | Side, thread | What |
|---|---|---|
| `Items.EquipLayout(player, layout, options)` → `Task<GearLayoutResult>` | `[ServerOnly][TickThreadOnly]` | checks the layout now, queues it; the transaction runs a step or two later (`EquipOptions.DryRun`: run and roll back) |
| `Items.ScopeOf(player)` → `EquipmentSetScope?` | `[ServerOnly][TickThreadOnly]` | this process, server world and session of the player (also for a set built by hand) |
| `GearLayoutSlot.Replace / Fill / Clear / Empty` | value | a gear slot: what it holds now (`Worn`, none: empty) and where that goes (`ReturnTo`), what it gets (`Incoming`, none: left empty) and from where (`Source`); `Empty` is an expectation only |
| `GearLayout(scope, slots, expectEmpty)` | value | up to 20 gear slots and up to 32 cells that must be empty now; `Ranged` optionally adds a staff/bow change (then `slots` may be empty) |
| `GearLayoutResult` (`IKilnResult`) | value | `Status`, `Reason` (it starts with its code: `Stale: ...`, `NoRoom: ...`, `Filtered: ...`, `NotHere: ...`), `Ticket`, `Decision`, `DryRun`, `Committed`, `FailedStep`, `GameError`, `Slots` (one `EquipmentSlotChange` per slot a commit changed), `Cells` (one `GearLayoutCellChange` per backpack or storage cell), `Ok`, `Indeterminate` |

| `GearLayoutStatus` | Ok | Means |
|---|---|---|
| `Done` | yes | every slot and cell as asked, in one committed transaction |
| `NoChange` | yes | every entry is an expectation only, and holds |
| `Simulated` | yes | a dry run: run, rolled back, compared equal |
| `Canceled` | no | a `PlayerEquippingEvent` handler canceled it |
| `Stale` | no | a slot or cell does not hold what the layout expects (a **stale cell**), the inventory or a storage changed between the check and the transaction, or the scope is another session's |
| `Refused` | no | `NotHere` (a cell that is not the player's own backpack or storage, an equipment page, the action bar), `SlotType`, `Filtered` (a storage's filter refuses what would land there), `NoRoom` (an exchange and no free named cell to pass through), `UnsupportedInventory`, `TooManySteps`, the game refused a step (`FailedStep`, `GameError`), the commit's guards; after a transaction: rolled back and compared equal |
| `CommitRolledBack` | no | the game's commit rolled back by itself; compared equal |
| `Dropped` | no | never ran (the world stopped, the mod unloaded first, 250 steps) |
| `Indeterminate` | no | **the indeterminate result**: neither as asked nor as before after the transaction, or the game faulted inside it. Read the gear and the storages back before retrying; sets, layouts and single equips are off until the server, or the hosting player's game, restarts (`EquipmentSetFaultedEvent`) |
| `Unavailable` | no | nothing changed: layouts went off after the call, the game faulted in a read before the transaction (sets and layouts then off), or a storage the layout names cannot be changed now |
| `Unsupported` | no | the requested ranged extension is unavailable on this native service or its capability is off; nothing was submitted |

The rules:
- **Gear entries name gear slots only.** Vanity, armour, the rings, the shield, the hook, the glider. The ranged weapon
  uses the separate `GearLayout.Ranged` intent described below, not `GearLayoutSlot`. Arrow, spell and bait slots still
  use `Items.Equip` or `PlayerStorage.Activate`; the backpack is not a layout slot (its contents move with it). A slot
  outside the gear-entry set is an `ArgumentException`. Every item is one with its own item entity, named
  by its `ItemInstanceRef` with its kiln.items stamp (`Items.Read`, `Items.Equipped`, a storage read, a capture).
- **Explicit expectations.** Each named slot must hold its `Worn` item (or nothing), each `Source` cell its `Incoming`
  item, each `ReturnTo` cell must be empty or be the `Source` of an item the layout equips, each `ExpectEmpty` cell empty.
  They are checked at the call and again inside the transaction's program against the state it starts from, together with
  a byte comparison of the player's inventory tree and every storage the layout names; any difference is `Stale` and
  nothing runs. Slots the layout leaves out and cells it does not name stay as they are (checked after the commit).
- **Cells.** A backpack cell (a Generic page of the player's own inventory tree, the worn bag's pages included; not an
  equipment page, not an action bar) or a cell of one of the player's own storages (`PlayerStorage.Slot`), never a cell an
  equipment slot selects (an arrow, spell, bait or ranged weapon selected where it lies, also a spent stack's empty cell:
  what lands there would be what that slot holds; `NotHere`). A ranged intent releases only the expected slot-12 selection's
  own cell; any other slot selecting that cell still protects it. What lands in a storage cell must pass that storage's filter,
  as every add into storage. A storage that cannot be changed now (player storage persistence unavailable, or the storage
  going away) is `Unavailable`, checked at the call and again inside the transaction's program, as a single equip from a
  storage cell; cells of more than 8 storages: `Refused` (`UnsupportedInventory`).
- **Exchanges.** An item that returns into the cell its replacement comes from (the A -> B -> A case) passes through one
  free cell the layout names: an `ExpectEmpty` cell, or a `ReturnTo` cell that is still empty because its own item comes
  last. That cell is empty again (or holds its own item) at the end. Without one: `NoRoom`, before anything changes.
- **The steps are the game's own** (docs/re/items.md section 24): a removal is what the game's unequip does (its selection
  removal, then its slot transfer), only into the named cell instead of the first free backpack cell; a fill is the game's
  equip into a slot that is empty at that moment (never a swap, which is what an equipment set must refuse after another
  step); a pass through a cell is the game's slot transfer. Slots empty at the start are filled first, cycles of exchanges
  run before the plain moves.
- **The transaction** is an equipment set's (above): one `PlayerEquippingEvent` for the whole layout (`SetEquipmentChange`
  with what each slot gets), FIFO with the player's equips and sets, the player's session checked again, every step staged on
  one transaction, the terminal state compared. After a refusal, a dry run or a commit that rolled back by itself: the
  canonical model of the player's tree and storages, and every byte of the equip program's seven components of every entity
  of them (the storage holders, pages and items included). After a commit: every named slot and cell as asked, everything
  else as before, every stack, item entity, stamp and owner conserved. A committed layout posts `EquipmentSetChangedEvent`
  with the slots it changed and is noted to the Gate (inventoryState `equip` / `unequip` per slot, source
  `Items.EquipLayout`, under the asking mod).
- **Saving together.** The worn gear is saved with the character; a storage's contents by Kiln.Saves, each copy paired with a
  witness (xxh3-64) of the character's inventory captured in the same save. Both halves of a layout are in the game's state
  from the same step on, so the next save captures them together. To verify after a rejoin: `PlayerStorage.Status` ->
  `Paired` true means the storage copy chosen matched the character the game loaded (`Revision` names the copy); false is
  the unpaired fallback the [player storage](player-storage.md) page describes (an old backup, an offline edit). Kiln does
  not hold the game's save open for a layout.
- **Session only.** The scope is this process, this server world and this life of the player; a layout of another is `Stale`.

### Staff/bow selection in layouts (since 0.2.0-dev.32.2)

`GearLayout.Ranged` takes a `RangedLayout`: the expected selected item and raw cell, the incoming stamped item and source
cell, an explicit final **linked backpack** cell, and an optional old-weapon return cell. Staffs and bows use the game's
ranged slot **12** and are selected **in place**, not moved into an equipment page. **Wands use main hand (25), not this
ranged slot**, so this extension does not change wand/action-bar selection. Capability `items.equip_layouts.ranged` follows
layouts and requires a native table that advertises the ranged request tail. An older service, or an off capability,
returns `Unsupported`; Kiln never silently applies only the gear part of a requested ranged layout.

```csharp
// These item refs and cells come from current inventory/storage reads; scratchCell must be empty.
var layout = new GearLayout(Items.ScopeOf(player)!, [], [scratchCell]) {
    Ranged = RangedLayout.Select(oldStaff, selectedCell, newStaff, storedStaffCell,
        selectedCell, storedStaffCell),
};
var result = await Items.EquipLayout(player, layout);
```

The old selected staff goes through the named empty scratch cell; the new one moves from storage into the declared
backpack cell; the old one returns into the vacated storage cell. Even with a full backpack, this is **one transaction**:
**deselect first → explicit cell moves → select last**. A missing free named scratch cell is `NoRoom`. Selecting a weapon
already in its final backpack cell needs no inventory move. `RangedLayout.Clear(selected, selectedCell, returnTo)` clears
the raw selection to zero and optionally moves the old weapon; omitting `returnTo` leaves it in place. The final selected
cell must never be a PlayerStorage or action-bar cell. The other selection protections, storage filters, snapshot/session
checks, rollback comparison and indeterminate-result policy still apply.

`GearLayoutResult.RangedCell` is the selected ranged cell after a `Done` layout, guaranteed by the executor's final check.
On `Simulated` it is the **requested** final cell; the dry run was rolled back, so that is not the actual current selection.
It is default for other outcomes, a clear, or no ranged intent. It is derived from the request, **not a new native result
field**. The existing slot-change list reports a changed ranged selection as slot 12.

Native callers keep `KilnLayoutSlotV1` gear-only. Set `KILN_LAYOUT_REQUEST_RANGED` and pass `KilnLayoutRangedV1` through the
request's pointer tail at offset 112 (`size >= 120`); `slot_count` may then be zero. Both old and incoming identities use
entity/item/stamp checks. The original 112-byte request remains accepted; without the flag no tail is read. First check
that the table header is at least 32 bytes and `request_size >= 120`. The callback result layout is unchanged.

What a real game must still show (not run in a lab): the layout on a real player's character (the gear on the model, the
HUD), a joined client's view of it, the save after it and the storage pairing after a rejoin, and the game's commit of
removals into storage cells (the static reading of section 24, not a lab's rollback matrix).

## Gear: rarity, enhancements, level (v8, since 0.2.0-dev.30)

The game keeps an item's rarity as its number of **enhancement slots** (its `PerkContainerNew` component: Common one ..
Legendary five), and every unlocked slot is one level (docs/re/items.md section 19). Kiln.Items reads and writes these in
place: the same item entity, so its item data (`InstanceData`), affixes and gem stay on it. The writes run in the next
sim step inside kiln.items' serial program `kiln_items_gear` through the game's tracked writes, so players and the save
get them like the game's own; the game derives the shown rarity (colour), the "LEVEL x/y" line and the damage itself in
its next step.

```csharp
var item = Items.Held(player);                         // or a slot's Ref, a give result's Changes[i].Ref
GearState? g = Items.GearOf(item);                     // null: gone, or the id names another item now
// g.Rarity, g.Enhancements (slots), g.Unlocked, g.Level, g.BaseLevel, g.MaxLevel ("LEVEL x/max"), g.MaxRarity (the
// type's last perk slot), g.Durability / DurabilityMax, g.HasSocket, g.Perks[0..4] (Available, Unlocked, TypeHasSlot),
// g.ShownRarity / ShownLevel (what the game derived and sends: a step behind a change)
ItemRarity? r = Items.RarityOf(item);

GearResult up = await Items.SetRarity(item, ItemRarity.Epic);          // one more slot, locked: unlocked at the workbench
if (!up.Ok) Log.Info($"not changed: {up.Reason}");                     // NoSlot, Stale, OutOfRange, ...
await Items.SetEnhancements(item, 2);                                   // unlock two; the level moves with them
await Items.SetLevel(item, 12, new GearWriteOptions { Durability = DurabilityRule.Repair });

Events.On<GearRarityChangedEvent>(e => Log.Info($"{e.Item}: {e.From} -> {e.To} ({e.Source} by {e.Origin})"));
Events.On<GearEnhancedEvent>(e => Log.Info($"{e.Item}: unlocked {e.From} -> {e.To}"));   // also a player's workbench unlock
```

- `GearOf(item)` / `RarityOf(item)` (server, tick thread; capability `items.gear.read`). The ref must carry kiln.items'
  stamp (`Items.Held`, `Items.Equipped`, `InventorySlot.Ref`, `ItemChange.Ref`): another ref is an `ArgumentException`.
  `MaxRarity` is the highest rarity the type has a perk slot for: 487 of 497 weapons and 653 of 863 equipment items with an
  item entity fill all five (the equipment dossier); tools stop at Rare or Epic.
- `SetRarity(item, rarity, options)`, `SetEnhancements(item, unlocked 0..5, options)`, `SetLevel(item, level 1..255,
  options)` → `Task<GearResult>` (server, tick thread; capability `items.gear.write`). A higher rarity adds slots,
  locked; a lower one takes slots away, unlocked ones among them, and the level comes down by as many (as the game's own
  -1 does). `SetLevel` sets the level the game shows, unlocked slots included; the base (level - unlocked) must be in the
  type's level range, since the game sets anything else back when the world loads (`OutOfRange`), unless
  `GearWriteOptions.AnyLevel`: Kiln then keeps the level and writes it again after each load (see "Per-instance values"). The task completes on the tick thread one step after the write.
- `GearWriteOptions`: `Durability` (`KeepRatio`, the default: the game computes max durability again at the new rarity
  and level in its next step and the item keeps its share; `Keep`: max stays; `Repair`: as `KeepRatio`, and full; both
  need `items.gear.durability`), `AllowEmptySlot` (default false: a rarity whose slot the type has no perk for is refused
  `NoSlot`; with it the slot exists and unlocks a level, but no perk acts), `RefuseEquipped` (default false: an equipped
  item changes in place too), `DryRun`.
- `GearResult` (`IKilnResult`): `Status` (`Done`, `Stale`, `NotGear`, `NoSlot`, `OutOfRange`, `Equipped`, `Unavailable`,
  `Dropped`, `Refused`: kiln.items' own values), `Before` / `After` (`GearState`; null when it never ran), `Changed`
  (`Enhancements`, `Level`, `Durability`, `DurabilityRefresh`), `Message`, `Steps`, `DryRun`. `Done` also when nothing
  needed a change. A refusal changes nothing; bad arguments throw; an off capability throws `KilnUnavailableException`.
  1024 writes waiting is a `Refused` result.
- Events (server, tick thread; through the change-notice queue of docs/kiln/modding/contract.md "Change events", so a
  handler that writes again gets its event in a later step, never inside the dispatch): `GearChangedEvent` (every change of
  slots, unlocked, level or, a repair, durability; `Changed`), then `GearRarityChangedEvent` (`From`, `To`) and
  `GearEnhancedEvent` (`From`, `To` unlocked) where they apply. All carry `Before`, `After`, `Source` (`Code`,
  `Upgrade`, `Game`) and `Origin` (the mod's id, "kiln", or "game"). Kiln's own writes post when their result arrives,
  only when something changed (not a dry run, not a refusal). **The game's own changes** (a player's unlock at the workbench,
  the game's free +1 / -1) are found by Kiln.Items' gear watch: while one of the three events has subscribers, it reads one
  player's items per step (kiln.items' inventory read, then its gear read of each item entity) and compares them with the
  last read, so a change shows within as many steps as players are in game. The first read of an item is its baseline (no
  event); items outside players' inventories (chests) are not read; wear is not a gear change; Kiln's own writes are never
  reported again as the game's. Gear writes are not reported to kiln.component_changes, which is why this is a poll.
- Capabilities: `items.gear` (sigdb, the core; kiln-items.dll lowers it, see [caps.md](caps.md)), and Kiln.Items' own rows
  `items.gear.read` (kiln.items v8 and `items.gear`), `items.gear.write` (the read row and kiln.items says
  `kiln_items_gear` can run: `faulted` with its detail when it was refused or switched off), `items.gear.durability` (with
  the write row). Followed every 25 steps; a call checks `items.gear` live. `Items.GearReadAvailable`,
  `Items.GearWriteAvailable`.
- Not confirmed in a real game yet: that a client shows the new rarity, enhancement list and level without re-joining (vanilla
  and Kiln clients), that the workbench then offers the new unlock at its cost, an equipped item's perks after a change, and
  the durability bar after a refresh. Lab (package P1's self-test, server 26430253, no player): the writes, the derived
  rarity within 10 steps, the refreshed max durability with its ratio, and a save and restart keeping them.
- Test kit: every piece of gear the fake kiln.items makes has enhancement slots, a level, a durability of 100 and a stamp;
  `HarnessItems.SetPerkSlots(item, n)` sets a type's filled perk slots, `HarnessItems.SetGear(ref, ...)` plays the game's
  own change ([unit-tests.md](../modding/unit-tests.md)).

## Upgrading rarity (v8, since 0.2.0-dev.30)

`Items.UpgradeRarity` raises an item's rarity by one step of a rule, paid for: the item gets its next enhancement slot in
place (locked: the player unlocks it at the workbench as usual, for its cost, and gets a level and the perk), and the
step's cost comes out of the player's inventories (or a chest) in the same server step as the change, all or nothing. The
rule is a C# record or a block (`RarityUpgradeBlock`, `rarityUpgrades` in `blocks/*.json`:
[item-blocks.md](../modding/item-blocks.md#rarity-upgrades-rarityupgradeblock)). A station that runs it when a player uses it is
`InteractBlock.Upgrade`, and from code `UpgradeStation.Use` / `UpgradeStation.Offer`
([../modding/world-blocks.md](../modding/world-blocks.md#upgrade-stations)).

```csharp
var rule = new RarityUpgradeRule
{
    Items = ["Weapon_*", "Armor_*"],                    // none: every item with enhancement slots
    Steps =                                             // by the rarity each step reaches
    {
        [ItemRarity.Uncommon]  = new UpgradeStep { Cost = { ["Material_T1_Metal_Scraps"] = 10 } },
        [ItemRarity.Rare]      = new UpgradeStep { Cost = { ["Material_T1_Metal_Sheets"] = 5 }, Chance = 0.9 },
        [ItemRarity.Epic]      = new UpgradeStep { Cost = { ["my-mod:ember-shard"] = 3 }, Chance = 0.75, OnFail = UpgradeFail.KeepItemLoseCost },
        [ItemRarity.Legendary] = new UpgradeStep { Cost = { ["my-mod:ember-shard"] = 8 }, Chance = 0.5, LevelScale = 0.1 },
    },
};
UpgradeResult r = await Items.UpgradeRarity(player, Items.Held(player), rule);
if (!r.Ok) Chat.Tell(player, $"Not upgraded: {r.Reason}");               // Failed, CantPay, NoSlot, AtMax, ...
await Items.UpgradeRarity(player, item, "standard-upgrades");            // a block of this mod, or "other-mod:name"
await Items.UpgradeRarity(player, item, rule, new UpgradeOptions { PayFrom = chest });  // a chest pays
```

- **What it checks, in order** (each a result, nothing paid): the item is gone (`Stale`), has no enhancement slots
  (`NotGear`), the rule does not take it or has no step to its next rarity (`NotAllowed`), it is at the rule's `Max` or
  Legendary (`AtMax`), its type has no enhancement slot for the next rarity (`NoSlot`, unless `AllowEmptySlot`), a cost
  item the game does not have or that is no plain item (`Refused`), a `GearUpgradingEvent` handler canceled it
  (`Canceled`), the payers hold too little (`CantPay`), a payer that is another player or an NPC (`Refused`). A rule that
  is malformed (a chance outside 0..1, a count outside 1..100000, more than 8 cost items, a step below Uncommon) throws.
- **The cost.** Item names as everywhere in blocks: game names, `"other-mod:name"`, or the rule's own mod's item by block
  name. Plain items only (materials, runes): an item with an entity of its own (gear, a gem) cannot be a cost, so the item
  being upgraded is never spent. `LevelScale` grows the cost with the item's level: `count × (1 + LevelScale × (level - 1))`,
  rounded up. `PayFrom`: a container your mod vouches for pays instead of the player (each payer pays what it has, in
  order; kiln.items takes up to 8). `Free`: nothing is paid.
- **The roll** is the server's (a cryptographic random number; a player's game has no part in it). `Chance` 1 (the
  default) rolls nothing; `UpgradeOptions.Guaranteed` always succeeds. A failed roll does what the step's `OnFail` says:
  `KeepItemLoseCost` (the default: the item stays, the cost is spent), `KeepItemKeepCost` (nothing paid), `Downgrade` (the
  cost is spent and the item drops a rarity; a Common item stays). An upgrade never destroys an item. The result says
  `Failed`, with `Rolled` and `Chance`.
- **One step, all or nothing.** kiln.items' program `kiln_items_gear` checks the item's stamp, plans the write, counts the
  costs in the payers, takes them on one inventory transaction of its own, counts again after the commit (a commit that
  rolled back by itself ends `Refused`, nothing written), and only then writes the enhancement slots. Two upgrades of one
  item in the same step: the second finds the slots it was priced for changed and is `Refused`, paying nothing.
- **Options of the rule:** `Max` (default Legendary), `Durability` (default `KeepRatio`: max durability computed again at
  the new rarity, the share kept; it needs `items.gear.durability`), `Socket` (default `Keep`; `GameChance`: a weapon
  without a socket rolls one with the unchanged game's chances for new weapons, 0 / 5 / 25 / 50 / 100 % from Common to
  Legendary, and a won socket re-creates the weapon in its slot as `Gems.AddSocket` does, a new item entity that
  `UpgradeResult.After` names; not for an equipped weapon, and a pack's changed chances are not read), `AllowEmptySlot`.
  `UpgradeStep.Unlock` also unlocks one more slot at once (one level, one more perk acting) instead of waiting for the
  workbench.
- `UpgradeResult` (`IKilnResult`; `Ok` only for `Done`): `Status`, `Player`, `Item`, `From`, `To`, `Before`, `After`
  (`GearState`), `Paid` (by item), `Chance`, `Rolled`, `Message`, `Rule` (a block's id), `DryRun`, `SocketAdded`.
  `UpgradeOptions.DryRun` checks, counts and plans, pays and changes nothing, rolls nothing: `Paid` and `After` say what a
  success would cost and make.
- **Events** (server, tick thread): `GearUpgradingEvent` (cancelable) inside the call, after the checks and before
  anything is paid or rolled, for every upgrade (code or a station's interaction; not a dry run): `Player`, `Gear`, `From`,
  `To`, settable `Cost` (by item id, already level-scaled) and `Chance`, `Rule`, `Origin`. `GearUpgradedEvent` when the
  result arrives, for a success or a failed roll (`Succeeded`, `Result`). The rarity change itself is also a
  `GearRarityChangedEvent` (and `GearChangedEvent`) with `Source` `Upgrade`.
- Capability `items.gear.upgrade` (Kiln.Items' row: the write row, kiln.items' `gear_upgrade` and the inventory
  transaction); `Items.UpgradeAvailable`.
- **Players without Kiln:** the write is the game's own state on the server (enhancement slots), so a vanilla client should
  show it like any server change; not seen in a real game yet (the equipment wave's client checks).
- Test kit: the fake kiln.items runs upgrades with kiln.items' rules (pay and write together, payers, refusals);
  `HarnessItems.SetUpgradeRolls(0.9, 0.1)` names the rolls of the upgrades that follow.

## Per-instance values: power, armour, max durability, levels outside the range (v8, since 0.2.0-dev.30)

One item can be stronger or weaker than others of its type, and keep it wherever it goes: its power (the damage it deals),
its armour, its max durability and a level outside its type's range. The game stores none of these per item, so Kiln does
it: multipliers in kiln.items' table, applied where the game computes the item's power and armour on the server, and the
values the game sets back at a load (the level, max durability) kept with the item as Kiln's own item data and written
again after each load (docs/re/items.md section 20).

```csharp
var sword = Items.Held(player);
GearValuesResult p = Items.SetPower(sword, 1.25);             // this sword deals a quarter more, wherever it goes
Items.SetArmor(Items.Equipped(player, EquipmentSlot.ArmourUpperBody), 1.5);
await Items.SetDurabilityMax(sword, 900);                     // lasts longer; a half-worn sword stays half worn
await Items.SetLevel(sword, 60, new GearWriteOptions { AnyLevel = true });   // past its type's levels
GearValues? v = Items.ValuesOf(sword);                        // Power, Armor, KeptBaseLevel, KeptDurabilityMax, Kept
Items.SetPower(sword, 1);                                     // its own power again
await Items.SetDurabilityMax(sword, null);                    // the game's own max again
```

- `SetPower(item, scale)` / `SetArmor(item, scale)` → `GearValuesResult` at once (server, tick thread; capabilities
  `items.gear.power`, `items.gear.armor`). Scale 0.01 to 100; 1 removes it. **Power:** the game computes a used item's power
  when an impact of it starts (a swing, a shot, a cast; `items/ItemPower`) and multiplies the impact's damage distribution by
  the weapon's power plus its ammunition's; Kiln multiplies that one item's power, so armour, block, crit and the attacker's
  attributes still act after, as for the game's numbers. An arrow's or a spell's own power is that item's. **Armour:** the
  game sums each worn piece's armour (its type's armour at its level plus each unlocked enhancement's) into the wearer's
  armour values; Kiln multiplies what that one piece adds. Both act on the server world only; the first scale of a kind
  installs its hooks (a server that never uses them hooks nothing). `Status` `Done`, `Stale`, `Full` (8,192 items with a
  multiplier in this world).
- `SetDurabilityMax(item, max, options)` → `Task<GearResult>` (capability `items.gear.write`): the max in place, current
  at the same share (`DurabilityRule.Repair`: full). `null` hands the item back to the game's own max (computed again in its
  next step, the share kept). `Refused` while the game has not computed the item's durability yet (its first step);
  `NotGear` without durability.
- `SetLevel(item, level, new GearWriteOptions { AnyLevel = true })`: a level whose base (the level without the unlocked
  enhancements) lies outside the type's range; the base must still be 1 or more. Without `AnyLevel` such a level is
  `OutOfRange`, as before. A level inside the range ends a kept one.
- **Kept through saves and restarts.** `GearValuesResult.Kept` / `GearResult.Kept` say Kiln keeps the value: item data of
  Kiln's own (owner `kiln-gear`, key `values`), so it follows the item through moves, saves, restarts and a restored backup
  by item data's rules ([../modding/inventory.md](../modding/inventory.md)). After a load the game sets the level back into the
  range and computes max durability again, and kiln.items' multipliers start empty; a pass of Kiln.Blocks about once a second
  writes every kept value again wherever the item differs (also after a rarity change that made the game compute max
  durability again). Item data recognises the item by the level as a load gives it back, so the record still finds it. The
  pass starts only once a value was kept on this install (`<kiln>/data/kiln-gear/used`), so a server that never uses this
  does not start item data for it. `Kept` false: item data is off, and the value lasts until the server world closes.
- **What players see.** Every value acts on the server for everyone. The game's tooltip computes damage and armour from the
  item type on each player's own game, so a vanilla client shows the type's numbers; on Kiln clients with the tooltip values
  on (`ui.tooltip.values`, [ui.md](ui.md)) Kiln shows the item's main number times its multiplier (the value synced to
  players near the item). The level and the durability bar come from the game's own replicated components: every client
  should show them; not yet seen in a real game.
- Test kit: the fake kiln.items keeps the multipliers (no damage or armour is computed) and writes levels and max
  durability with kiln.items' rules; the keeping is Kiln.Blocks' (a mod's test registers no keeper unless Kiln.Blocks
  started).
- Lab (server 26430253, a copy of a real world, no player; docs/re/items.md section 20): the writes, the hooks installing at
  the first scale with the server running on, and after a save and restart every value back within about three seconds;
  with the keeper's pass off the same load showed the game's level clamp and its own max durability.
- Not confirmed in a real game (guided checks `equip-p7.power`, `equip-p7.armor`, `equip-p7.tooltip`, `equip-p7.reload`): the damage a player deals with a multiplied
  weapon, the damage a player takes in multiplied armour, a Kiln client's scaled tooltip number and a vanilla client's
  unchanged one, the level and durability bar after a load on both.

## Tool wear per debit (since 0.2.0-dev.28)
`Items.SetToolWearPerDebit(tool, n)` (or `ToolBlock.WearPerDebit` in a block) sets what one of the game's wear debits
costs a tool: `n` instead of the game's 1, 0 to 32767. Native table `kiln.toolwear` (`kiln_toolwear.h`), published by
kiln-items.dll; capability `items.tool_wear_debit`.

- **Per debit of the game, not per swing.** The game debits a tool in two places a rule reaches: when a hit debits the
  attacker's weapon (the game's own hit-counter cap still decides whether it does), and after a projectile was spawned
  with the tool as the used item. Two debits in one swing spend twice the cost; a swing with no debit spends nothing.
- **Which tools take a rule:** a tool that is gear with an item of its own (an item entity): the game's axes (category
  Tools) and pickaxes (category BuildTools). A torch (its durability burns down by another path), a rake and the
  other tools without an item entity answer `Ok = false`, `Reason` `UnsupportedTool: …`.
- **What stays the game's:** the skill roll that can save a debit, the clamp at 0 (a cost larger than what is left ends
  at 0), the break notice, save, reload and repair. The armor a hit debits and a torch's burn-down are never touched.
  Only the authoritative server world of the process is acted on (a dedicated server, or the host's own game).
- **Which game builds:** where the build record of the running exe qualifies `items.tool_wear_debit` (its `qualified`
  entry, [sigport.md "Qualified on this build"](../sigport.md#qualified-on-this-build), since 0.2.0-dev.32.15; before, a
  list of exe hashes in `wear.h`): the two debit sites read compiler-specific frames, so matching signatures are not
  enough. Today: servers 26430253, 27054986 and 27094742 (lab, `toolwear-test` below) and client 26430625 (static).
  Elsewhere the capability is off with `policy` and "this game build (...) has no approved description of the debit's
  frames". A new build is a record entry after the frames are read and the lab passes, no code change.
- **Hooks:** installed when a mod first sets a valid tool-wear rule, before the rule is published, rather than at startup; they remain installed until process exit even after all rules are removed. The host’s prediction and joined players still use the game’s own wear rate locally: this service does not reconcile their bars with the server, so early breaks, correction timing and repair display remain unconfirmed. Check `16b-g` currently covers the host only and does not require wearing the tool to zero.
- **Rules:** the calling mod's. Setting it again replaces it (same `ToolWearRule`); across mods the latest set is in
  effect, and disposing it reveals the one before. A rule goes when its mod unloads. Rules last for the process: they
  are not saved (durability itself is the game's and is saved as usual). 256 tools can have had a rule in a process.
- **Results** by Kiln's error rule: a refusal is `Ok = false` with `Reason` `UnsupportedTool`, `NoAuthoritativeWorld`,
  `UnknownItem`, `PendingContent` or `TooManyRules`; `Reason` is `""` (not null) when `Ok`. A cost outside 0..32767 or
  no item throws `ArgumentException`; the capability off throws `KilnUnavailableException` naming
  `items.tool_wear_debit`. `Items.ToolWearStatus(tool)` says the cost in effect, whose rule it is, and why not.
- **The registry field `items.toolWear`** (since 0.2.0-dev.32, [items.md](../modding/registries/items.md)): a data pack's or a
  registry edit's value per tool sits above these rules (the cost in effect, what `ToolWearStatus` reports, under the edit's
  mod; a data pack's value reports no mod). A relative edit of a mod built for the Gate computes on a rule's cost, an older
  mod's on the game's 1. Its uses are counted under the edit's owner (the Gate's `event:ToolWear`). A registry value does not
  raise `ToolWearRuleChangedEvent` (the rules' history is the rules').
- **Events** on the server tick: `ToolWearRuleChangedEvent` once per change of the cost in effect or of whose rule it
  is (an identical replay raises none), in the order the changes were made, whoever made them: a mod (raised before its
  call returns), a native plugin through `kiln.toolwear` or a plugin's owner going away (raised on the next tick). Its
  `Generation` grows by one per change, so five changes within one tick are five events even when the last state equals
  the first. `ToolDurabilityChangedEvent` once per debit that changed the value (a cost of 0 or a debit the skill saved
  raises none), with the item instance as it was at the debit, also under a native plugin's rule.
- **Native plugins:** `define`, `remove`, `changes` and `status` as `kiln_toolwear.h` says; `rule_changes` (appended in
  0.2.0-dev.28: check `header.size`) reads the rule changes after a generation, oldest first, as
  `KilnToolWearRuleChange` records (item, cause `DEFINED`, `REMOVED` or `RETIRED`, cost, owner, rule handle and mod id
  before and after, generation). Reading takes nothing away: each reader keeps its own cursor, so a plugin's reads do
  not cost Kiln's managed events. The service holds the last 1024 changes and says how many a reader that fell behind
  missed (`*lost`); Kiln.Items logs such a gap as a warning. `changes` (durability) is different: it takes the records
  away, and Kiln.Items drains it every tick from the first one, so a plugin that drains it too takes records from the
  managed `ToolDurabilityChangedEvent`s.

### Lab test
`mods/tests/toolwear-test` (with its second rule owner `toolwear-test-b`; how to run it is in its project file) drives
the game's own debits of a real pickaxe in a lab: HitEvents through a declared program, and a projectile spawn. On server
26430253 (lab `dev28-16b-tool-durability`, 2026-11-14), 11 of 11 PASS: a torch refused; one hit at cost 7 spends 7, two
hits 14, a hit over the game's cap 0; the armor a hit debits loses the game's 1 while the weapon loses 7; a projectile
spawn spends 7 at cost 7 and 0 at cost 0; another mod's rule on top (3) and its removal (back to 7, no event for an
identical replay); forced parallel mode (the lab switch) with exact debits; the clamp at 0. Since the fix round
(lab `dev28-16b-tool-durability-events`, 2026-11-14, 12 of 12 PASS) a native rule owner as well (`native/`,
kiln-toolwear-test.dll in `kiln/plugins`): its define, its replacement, a second native owner's define and remove, all
in one tick, then its retirement: five `ToolWearRuleChangedEvent`s in order with consecutive generations, a hit under
its rule spends 6 with its durability event, and the mod's rule is back after the retirement.
On server 27054986 (d6037fd6, lab `dev32-gurp-wear`, 2026-12-01) the same run, native owner included, is 12 of 12 PASS: the
debit's frames read again statically first (`ToolWearUpdate` the same code but for addresses, `ActorSpawnUpdate` the same
frames, every `items/spawn.*` capture equal, the two programs' contracts unchanged in `sigdb/programs/server/d6037fd6…`),
then its build record qualifies the debit as well (before 0.2.0-dev.32.15: `wear.h` approved it);
`native/services/items/tests/wear_catalog_test.py` checks every build whose record qualifies it against its program
catalog.
On server hotfix 27094742 (3eda8e4e, lab `dev32-gu2709-wear` on the SteamCMD copy, 2026-12-03) the same run is 12 of 12
PASS as well, native owner included: statically `ToolWearUpdate` and `ActorSpawnUpdate` are 27054986's code at the same
addresses and `sigdb/programs/server/3eda8e4e…` equals d6037fd6's program catalog but for the build ids, then its
build record qualifies it.

**Limits (not run):** worker threads: the two programs whose debits a rule changes (`durability_loss`,
`actor_spawn_entity`) run on the world thread also in parallel mode, by their flags, so the hooks ran on one thread;
the torch's burn-down (the only debit on worker threads) was not driven. The game's own armor: the armor items tried
have no durability of their own, so an axe with a rule stood in as the armor a hit debits. Not run: save and reload,
repair, a world change dropping queued changes (a host test proves it), a debit the skill saved, the world's durability
setting off, the game client (on since 0.2.0-dev.29; check `16b-g` still needs to confirm the predicted bar in a hosted and a joined game).

## The Gate: itemState and inventoryState (since 0.2.0-dev.32)

kiln.items is the binder of two of the Gate's instance registries (docs/kiln/services/gate.md; the pages
docs/kiln/modding/registries/itemState.md and inventoryState.md): `itemState[ie:<item entity>.<stamp>]` (durability,
durabilityMax, level, rarity, enhancements as gear writes; powerScale, armourScale at once; fuel; read-only fuelMax, gem,
gemLevel, dye, equipped) and `inventoryState[h:<holder>]` (the slots view; the actions give, take, move, equip, unequip,
rename, each PENDING until the program ran it, with a receipt). Kiln.Gate: `ItemState.Durability`, `InventoryState.Give(...)`,
keys `GateKey.Of(ItemInstanceRef)` and `GateKey.Holder(EntityId)`.
A hold or once write on an item is saved with the world under the item's instance record (`i:<record id>`, Kiln's
`kiln:gate` mark in the instance bundles) and comes back on the same item after a restart, once InstanceData has found
it again; a holder is saved by its place or its player's character ([saves.md](saves.md#the-gates-records-020-dev32)).
A player who leaves takes the items along: their holds stay armed (the key is away while InstanceData keeps the item's
record waiting for the character), are saved, and hold the item again when the player is back, in the same session or after
a restart. An item in a chest whose area unloads keeps them the same way until the area loads again.

The table's members keep their behaviour for every caller and tell the Gate what a call did once it finished: gear writes,
upgrades, scales and fuel are the caller's ONCE values (owned, journaled, reverted at the mod's removal when the item still
holds the value it wrote, in Conflicts); give, take, move, equip and rename are the caller's noted actions (counted per action
and mod, never reverted). Two members are new: `KILN_ITEMS_GEAR_DURABILITY` (a gear write of current durability, the
request's `durability` word) and `gear_scale_by` (gear_scale with the caller's owner; the unowned gear_scale is told under
kiln.items' own owner). Not told yet: fuel_keep's refills, equipment sets, player storage, the forge's gem actions, socket
rolls and the transfer handlers' decisions (the lane G8 report).

## C (native plugins and services)
```c
const KilnItemsApi* it = api->service((KilnStr){"kiln.items", 10}, 1);   /* in on_ready */
KilnItemsRequest r = { sizeof r, KILN_ITEMS_LEVEL | KILN_ITEMS_RARITY, chest, 0x43108313u, 1, 20, 3 };
uint64_t ticket;
it->give(owner, &r, on_done, user, &ticket);       /* on_done(const KilnItemsResult*, user): tick thread, Pre */
```
There is no native `DisplayName`. `Items.DisplayName` on a dedicated server returns the English string from the managed
assembly's embedded item catalog (`items.tsv`), because that server's game data has no loca texts. On a client it is
the game's loca text for the current language, read in the background, with a kiln.content text for a mod item. A
native reader of the game's loca table would return null on a dedicated server where `Items.DisplayName` returns the
shipped English name, and a second copy of that catalog inside kiln-items would drift from the managed one.

`give`/`take` (any thread; refused at once with `KILN_ERR_INVALID_ARGUMENT` / `KILN_ERR_UNAVAILABLE`), `cancel`,
`cancel_owner`, `read` / `find_inventories` (tick thread, Pre or Post), `item_count` / `item_at` / `item_info` /
`find_item` / `item_id_of_guid`, `status`. v2 (check `header.size`): `fuel` (a `KilnItemsFuelRequest`: `SET`, `FILL` or
`ADD`, `INVENTORIES`, `DRY_RUN`, `limit`; the callback gets a `KilnItemsFuelResult`), `fuel_read` (tick thread),
`fuel_keep` (a refill policy: `FILL`, or `ADD` with `units` per second; an optional callback with what it refilled, once
per Pre) / `fuel_keep_end`. v4 (header size >= `sizeof(KilnItemsApi)` of v4; feature `items.instances`):
`read_instances(items, count, item_size, flags)` and `read_holder(holder, out, capacity, item_size, &count, &initialized)`
fill `KilnItemsInstance` records (stamp, item, holder, slot, link, flat slot, count, the save record's fields; tick thread),
`instances_status` (any thread); the stamps are in the `reserved` fields of `KilnItemsSlot`, `KilnItemsChange` and
`KilnItemsMoveChange` (0 from an older service). v8 (since 0.2.0-dev.30; feature `items.gear`): `gear_write` queues a
`KilnItemsGearRequest` for one item entity named with its stamp (`AVAILABLE` sets the enhancement slots, so the rarity;
`UNLOCKED` the unlocked enhancements, Level moving with them; `LEVEL`; `DURABILITY_REFRESH` / `DURABILITY_REPAIR`;
`DRY_RUN`; `FORCE_SLOT`; `NOT_EQUIPPED`), run in the next step inside the serial program `kiln_items_gear` through the
game's tracked writes; the callback gets a `KilnItemsGearResult` (status, what changed, before and after). `gear_read`
(tick thread) and `gear_status` (any thread). The game derives the shown rarity and level in the next step; evidence in
docs/re/items.md section 19. v8, package P5 (feature `items.gear.rolls`): `rarity_rolls(owner, rolls, count, size)` sets an
owner's `KilnItemsRarityRoll` rules (item type, `KILN_ITEMS_ROLL_CRAFT` / `LOOT` / `GIVE`, five weights) and
`roll_status` counts what they did; a mid hook where createPide loads the rarity its caller asked for replaces it with a
weighted roll among the rarities the type has a perk slot for, so the game makes the item at that rarity (docs/re/items.md
section 10, "Rarity rolls at creation"). Managed: `RarityRollBlock` ([item-blocks.md](../modding/item-blocks.md#rarity-at-creation-rarityrollblock)).
v8, package P3 (feature `items.gear` and the inventory transaction): `gear_upgrade` queues a `KilnItemsUpgradeRequest`: the
item (a gear request, with `KILN_ITEMS_UPGRADE_WRITE` the write to make), up to 8 costs (plain items), up to 8 payers in
order (the player, or containers) and `expect_available` (the enhancement slots it was priced for); `kiln_items_gear`
counts the costs, takes them on one inventory transaction of its own, counts again after the commit, and only then makes
the write, all or nothing. `DRY_RUN` plans without paying. The callback gets a `KilnItemsUpgradeResult` (status, what
each cost took, what the payers held, the gear result). kiln.items never rolls: a failed roll is the caller's request
without `WRITE`. Managed: `Items.UpgradeRarity` ("Upgrading rarity" above). v9 (since 0.2.0-dev.30.3; feature
`items.rename`): `container_rename` and `rename_status` ("Renaming a container" above).
Details and every field: the header.

## How it runs
- A system ECS program `kiln_items` (other-write Inventory, InventorySetup, InventoryEmptyState, ItemState,
  OwnerRelationship, SlotSelection, Fuel; the item, balancing and attribute registries; the knowledge queue;
  InventoryFull and PickupEvent out) is registered through kiln.world, or by kiln.items itself when kiln.world is not
  loaded (`KILN_ITEMS_PROGRAM=auto|own|world` overrides). At its first update it checks every accessor against the
  world's component map; until then, and after any failed check or fault, give/take answer `Unavailable`.
- Requests queue (max 1024), run 16 per step inside the program, and their callbacks run in the next Pre. A request
  that has not run after 10 s comes back `Dropped`. Water requests have their own queue (64 per step) and run before
  give/take in the same update; keep-full entries run every update while any exist.
- Water writes: `WriteOther` on the program's other-write `Fuel` accessor with the job's tracker, the new value, then the
  attribute's formulas (`AttrChanged`), only where the value changes.
- Give to a player sets the operator to that player (PickupEvent receiver, knowledge unlocks); containers get neither.
- Reads use `GetComponent` on the tick thread; `FindInventories` uses kiln.world's `find` (or the service's own scan
  of the entity map).

## For Kiln.Admin
| op | Kiln |
|---|---|
| `inventory {entity}` → `{inventories:[{link, entity, category, slots:[{item, count, pide}]}], generic, available}` | `Items.Read(entity)`: group `Slots` by `InventorySlot.Link` (an index into `Inventories`, whose entries have an `Inventory` and a `Category`), `GenericSlots`, `AvailableSlots`. Names: `Items.Get(slot.Item)?.Label` |
| `give_item {entity, item, count 1..100000, maxStack}` → `{given, requested, stacks}` | `await Items.Give(entity, new ItemId(item), count, gear, GiveOptions.Notify)` → `{given = r.Done, requested = r.Requested, stacks = r.Changes.Count}`. `maxStack` is no longer needed (the game knows it); gear works: pass `new Gear(level, rarity)`; `Partial` / `NoRoom` say when the backpack is full |

## Client checklist (needs a joined player; not verifiable in a player-free lab)
1. Give a stack to a player with `Notify`: the item shows in the backpack, "+N item" popup appears, PickupEvent fires.
2. Give a blueprint / first-time item to a player: the knowledge unlock (recipe) appears.
3. Give gear (`Gear(level, rarity)`) to a player: it shows the level (clamped to the item's range; a new item unless it opts in to
   rolled loot has one level) and rarity, perks match the rarity, a weapon lands
   where the game puts new weapons (hotbar or backpack); with "prioritize backpack" set in the client settings the game's
   own pickups go to the backpack, kiln.items does not apply that setting (yet).
4. Fill a player's backpack and give more: `Partial` / `NoRoom`, nothing lost, no ghost items in the client UI.
5. Take from a player: from the held action-bar slot first; taking an equipped piece of gear unequips it and the item
   disappears for the client; stats (armor, weapon) update.
6. `Items.Read(player)`: backpack, action bars, equipment links and categories look as in the client.
7. Disconnect while a request is queued: the result is `NoInventory` (or `Done` if it ran first); no crash.
8. Give to a player still loading in: `NoInventory` "not initialized yet".
9. Container renames (v9): the list in [modding/inventory.md](../modding/inventory.md#client-checklist-needs-a-player) (items 10 to 15).

## Lab results: water (a lab with a copied world, no player)
`mods/tests/fuel-test`, three boots: boot 1 30 PASS, boot 2 5 PASS, boot 3 6 PASS, 0 FAIL.
```
PASS Set(can, 1234): Done: 1 of 1 container(s) changed, now 1234/6400 (19.3/100 charges)
PASS players are sent it (NetworkFuel 1234)
PASS FillAll(chest, can) fills only cans: ...; can 6400/6400, pouch 0/1280
PASS drained 20 times, full again at the next step 20 times
PASS 10 charges a second for ~1 s: ... units; it stops at its limit (1000) and fills only cans
PASS keep full up to 3200: can 3200/6400 (capped), pouch 1280/1280
PASS after the keep is disposed a drain stays: 100/6400
PASS written on loaded containers: can 4321 (tracked), pouch 777 (tracked), control 3000 (raw)
PASS the can kept the tracked write: 4321/6400 (67.5/100 charges)
PASS the pouch kept the tracked write: 777/1280 (12.1/20 charges)
PASS the control can lost the raw write, as the game's save skips untracked writes: 1000/6400 (raw 3000, saved 1000)
```
A container created in the same session is saved whole at the next save, raw writes included; the control proves the
difference only on a container a save already wrote, so the test writes in boot 2 and reads in boot 3.

## Lab results: item instances (lab `dev25-instances`, a copy of a real world, no player; server 26430253)
`mods/tests/instances-test`, two full runs (94 PASS, 0 FAIL in the second), check 5 across a restart (10 PASS, 0 FAIL).
- **Ids are never handed out twice.** 43 new entities in one run (30 creatures destroyed and spawned again in the same
  tick callback, tracked and untracked, plus item entities given, taken, and a take and a give in one step):
  "entity ids handed out again: 0 of 43 new entities". Every old ref was not alive at once and `EntityRef.Of(old id)` was
  none; the stamps of the new ones differed. The SpawnTime of a respawn in the same callback was never the old one's
  (the old one was spawned a step earlier).
- **A tracked spawn with a SpawnTime** reports the SpawnTime as its stamp, not its tracker serial: "tracked True,
  record serial 1, SpawnTime 24383333823", stamp unchanged over 30 steps.
- **One item, one ref:** the read's `Ref`, the give's and the move's are equal; `Location()` follows the move; a plain
  stack has none; after the take the ref is not alive and has no location.
- **Following:** `Items.Move` → `Transaction` (step 650), `Items.MoveAll` → `Transfer` (the next step), a move kept
  from the tracker → `Observed` (step 661, after the per-step read had seen it twice; the steps since 651 include the
  moves that put the move all back), the take → gone once with its last location; 3 events for 3 moves.
- **Flat slots across a restart:** three swords given into link 1 of three stations (flat slots 8, 8, 9); after a stop
  and a start the holders came back as other entities (1153 → 1156, 1150 → 1152), found by template and position, and
  each sword was at the same flat slot, as a new item entity in a new inventory entity. The world save written before the
  restart holds the swords' records with slot bytes 8, 8 and 9 (`entity_chunk00`), the numbers kiln.items reported.
- **What the per-step read costs**, with the budget (64 a step) and without (every followed item every step, the lab
  switch `Items.LabTrackerReadsPerStep = 0`): one native location read per step, µs, average of 64 steps and the worst
  step, two lab runs of two passes each (the lab at nice 19; the PC was busy: load average 20 to 31, other packages
  building). 10,000 item entities: 420 spawned 24-slot containers (`Prop_Decoration_T1_Storage_24`).

  | Followed | budget, average | budget, worst | without, average | without, worst |
  |---|---|---|---|---|
  | 10 | 6.1 to 22.6 | 9.1 to 706 | 6.8 to 36.9 | 10.3 to 1,022 |
  | 100 | 28.8 to 42.3 | 82 to 809 | 33.0 to 161.7 | 47 to 5,371 |
  | 1,000 | 25.2 to 72.0 | 36.5 to 2,535 | 291 to 380 | 1,266 to 2,381 |
  | 10,000 | 21.3 to 24.5 | 34.6 to 37.8 | 2,328 to 2,372 | 6,622 to 8,637 |

  With the budget a step reads 64 items (10 when fewer are followed) whatever the number followed; the worst steps above
  a few dozen µs are the scheduler (they appear without the budget at 10 items as well). Without it the cost grows with
  the number followed: 2.3 ms a step at 10,000.
- **The bound holds:** 1,000 followed, the last item of the rotation moved by a move the hooks do not see right after the
  rotation had read it: reported 18 steps after the step the move was asked in (it ran in the next one: 17 = ceil(1,000 /
  64) + 1).
- **A holder's teardown is not a move:** a container with 5 followed items destroyed (`Spawn.Destroy`): the next read
  found them placed nowhere and reported nothing; the read after that reported each gone once, with its last placed
  location in the container (destroyed at step 1634, gone at 1636; budget 0, so the one-step gap was read for sure).
- **Census** (ids 1 to 2681 after a start): 67 item stamps, 1,219 SpawnTime serials, 232 entities without a serial (save
  props and scatter, the linked inventory entities, stations, NPCs), 1,163 ids absent.
- With `KILN_LAB_NO_ENTITY_SOURCES=1` check 1 and check 2 fail ("no service supplies entity serials in this process").

## In a game client (hosted worlds)
- The own-registration fallback (RegisterAllPrograms hook) skips worlds whose kind is not 0 (a client's client and
  prediction worlds); with kiln.world the program goes into the server world only.
- When the game closes the server world, queued requests end as DROPPED ("the server world closed"), and the next
  world's first program run verifies its accessors and item registry again (they are per world).

## The contract in dev.27

Kiln.Items followed [the API contract](../modding/contract.md) since dev.26; dev.27 adds:

- the rows run on a `ServiceCapRows`: reported again under a new registry binding (the test kit's), a failure logged
  once; `items.pide_options` is lowered with the other rows when kiln.items is not loaded;
- `KilnUnavailableException` (a `NotSupportedException`, as before) naming `kiln.items`, `items.fuel` (an older
  kiln.items without water), `items.move` (without moves), `items.names` (`ContainerName`) or `items.transfer`
  (`Transfers`);
- `FuelResult` implements `IKilnResult` (`Reason` is its `Message` when not `Ok`);
- `[TickThreadOnly]` on every member that reaches a tick-thread check (`Read`, `Give`, `Take`, `Move`, the `Fuel`
  calls, ...).
- Tested offline: `managed/tests/Kiln.Contract.Tests/Group10ContractTests.cs` and the conformance rules.
- Since 0.2.0-dev.30.3: `items.rename` (`SetContainerName`, an older kiln.items without v9).

## Typed equipment decisions (since 0.2.0-dev.29)
`PlayerEquippingEvent`: a player's equipment input, one slot (`SingleEquipmentChange` with `InstanceEquipment`,
`StackEquipment` for a plain stack such as arrows, or `EmptyEquipment`) or the game's collection swap
(`CollectionEquipmentChange`, its contents as read in Pre), shares one verdict with the same input's
`PlayerClientActionEvent`: refused when either canceled. Kiln set requests (`SetEquipmentChange`) come with
10-equipment-sets. The set model (`EquipmentSet`, `EquipmentSetEntry`, `EquipmentSetSelection`, `InventorySnapshotToken`)
is declared here as chapter 10 has it. Capability `events.equip`. [decisions.md](decisions.md#equipment).
