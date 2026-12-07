# The `storage` registry

<!-- Generated from schema/registry/storage.json by tools/registrygen/registrygen.py. Do not edit. -->

What a base's containers give its crafting: which placed containers count as the base's crafting stock (the linked storage a station's fill and crafting from base storage take from), which of them take area deposits, and which placed things are its water sources; and the random loot the world's loot chests and loot containers give when they are opened (loot). Entries are the game's templates of containers (anything placed or spawned with an inventory: chests, production stations, villagers, loot containers) and of water sources. A crafting stock container counts for the base it stands in: the base's build zone is its reach (balance.buildzoneSizesPerAltarLevel).

Schema version 0.1.2, experimental (KILNX031: may change in any release until it is marked stable). C# entry type `Kiln.Registry.StorageEntry`. What registries are, the stages, the conflict rules and how ids are made: [README](README.md).

Edits per call: 4,096. One `OnRegistry` callback (one phase of one entry point) or one `Registries.Change` takes at most this many edits of this registry; a call with more is refused whole, with the reason in kiln.log and registry.json, and nothing of it applies (the other calls do). The default for a registry whose schema declares none (4,096).

## Ids

- Game entries: `game:<the template's stable name>`. Mod entries: `(none: entries are the game's templates)`. All ids are lower case. The mod ids `game` and `kiln` are reserved: no mod's entries use them.
- An entry has the id of its template: the template's debug name in lower case (the Magic chest Prop_Decoration_T1_Storage_24_Magic is game:prop_decoration_t1_storage_24_magic). A template without a name is game:template_<first 8 hex digits of its GUID>. When two templates would get the same name, the one that held it first keeps it and the other is game:<name>~<first 8 hex digits of its GUID>. The same id names the template in every registry (creatures share it).
- Names: `DisplayName` (never empty; [display names](../display-names.md)) is the name of the container's template, as for creatures: Kiln's catalog, else one made from the template's debug name.

## Fields

Applies: `now` = takes effect at the next use; `worldLoad` = takes effect when a world loads; `restart` = takes effect after a game restart. Ops: `number` = a value or the relative operations (mul, add, min, max, raiseOnly, lowerOnly); `set` = a value; `list` = clear, append, remove, replace; `indexed` = a list of fixed length, edited one element at a time (`xpPerLevel[2]`) with a value or a number operation. A field of a list's elements is named with [] in this table and with the element's index in an edit (`entries[3].chance`, or [*] for every element). Mapping: whether this Kiln maps the field onto the game; an unproven or unmapped field is refused per entry, with the reason, until a Kiln update maps it. Joined client: when a joined Kiln client consumes a server edit; see [README](README.md#what-a-joined-client-sees).

Groups of fields:

- `loot`: The random loot a container gives when a player opens it: the game's loot chests (game:lootchest_*) and loot containers (game:lootcontainer_*, such as the bodies and searchable objects placed in the world). A container rolls its random items once, the first time it is opened: one that was opened keeps what it held, and an edit reaches the containers that load after it (a start's edit, a data pack, reaches every container of the world). Every loot chest and loot container has a slots count, and so have the players' own chests (nothing rolls theirs: a placed chest of a player never gives random items); a container without one (a production station, a villager, an animal's feeder) has no value of these fields: it reads null and an edit of it is refused for that entry; select the ones that have it with "has": ["component:randomLootSlotCount"]. A container holds a fixed number of slots (8 on nearly all loot containers) and rolls no random items at all when slots.min is above that.
- `loot.slots`: How many random loot rolls opening the container gives: a number from min to max.

| Field | Type | Applies | Ops | Since | Mapping | Joined client | About |
|---|---|---|---|---|---|---|---|
| `craftingStock` | bool | now | set | 0.1.0 | mapped | now | The container counts as its base's crafting stock (its linked storage): a station's fill and crafting from base storage take from it. The game's Magic chests and the refilling fruit plants a player plants are; ordinary chests are not. Only a container can be made crafting stock (an entry without an inventory is refused). A change in the start's edits (a data pack) is made in the templates: every placed container of the entry follows from that start, also those in a saved world; one made crafting stock starts with area deposits off and areaDeposit turns them on; false takes any container out, the game's own Magic chests too: what it holds stays in it and a saved world loads as before, but a player's own deposit switch on such a container goes with it (once it is crafting stock again, it follows areaDeposit). A change after the start (a live change, a reloaded pack) applies at once to every placed container of the entry, through Kiln's own list of each base's crafting stock: one made crafting stock that way takes no area deposits and has no deposit switch until a start makes it crafting stock (its areaDeposit reads false and an edit of it is refused); where Kiln cannot do that on this game build, or another mod changed the same game code, such an edit is refused for that entry. A Kiln client follows a change after the start too (its crafting menu and fill buttons count it); a vanilla client counts the game's own stock, while the server decides every payment. |
| `areaDeposit` | bool | now | set | 0.1.0 | mapped | now | A crafting stock container takes area deposits (the quick stack station's deposit into the base's storage) unless a player switched them off on that container: a player's own switch on one container can only turn them off, never on (with this false the container takes none, whatever its switch says). Read at every deposit. Only crafting stock has the value: an entry that is not reads null and an edit of it is refused for that entry (make it crafting stock first). |
| `water` | bool | restart | read-only | 0.1.0 | mapped | serverOnly | The entry is one of its base's water sources while it holds water (the game's wells and water barrels): a seedling bed's or a recipe's water comes from it. |
| `loot.disabled` | bool | worldLoad | set | 0.1.2 | unproven: opening a loot chest or loot container does not read this flag, so an edit of it would change nothing: the game reads it when a creature is killed | serverOnly | Held on the current game builds: opening a container does not read this flag (the game reads it only when a creature is killed, creatures.loot.disabled), so an edit of it is refused as unproven and would change nothing. A container that gives no random items is the slot count's: see slots. |
| `loot.slots.min` | int 0..255 | now | number | 0.1.2 | mapped | serverOnly | The fewest random loot rolls. Above the container's slot count the container gives no random items at all, so a change that can pass it needs a ceiling ("op": {"mul": 2, "max": 8}). |
| `loot.slots.max` | int 0..255 | now | number | 0.1.2 | mapped | serverOnly | The most random loot rolls. In multiplayer the game may add rolls on top of it, never past the container's slot count. |
| `loot.slotsCap` | int 0..255 | now | read-only | 0.1.2 | mapped | serverOnly | The container's slot count (the inventory slots its template gives it): the most random items the game puts in it, and the number slots.min must not pass, or it rolls no random items at all (never a clamped few). 8 on 275 of the 312 templates that have a slots count, 4 on 13 quest lore objects, and 10 to 104 on the other 24 (the players' own chests and a few cheat and test chests); read-only, null for an entry without an inventory. kiln lint (KL409) can only judge a minimum against 8. |

## Traits

Selectors ask for these with `has` / `hasNot`.

| Trait | Means |
|---|---|
| `container` | has an inventory (chests, production stations, villagers, loot containers) |
| `station` | a production station (a kiln, a forge, a loom) |

## Components

Each entry is a template, so a selector's `has` / `hasNot` also name the components its template holds or lacks, as `component:<kind>` with the kind's Kiln name from the `template` view ([views](views.md)): `"has": ["component:inventoryCraftingStock"]`. A kind no template holds selects nothing (since 0.2.0-dev.32.1).

## Entries

- Add (stage add, id `<your mod id>:<name>`): no. Containers are the game's templates: a mod adds a new container as a template of its own (a kiln.gamedata template clone or a placeable block), and gives it crafting stock here by its id.
- Remove: no. A template is never removed: every container of it placed in a saved world needs it. Set craftingStock to false to take a container out of the base's crafting stock.
- Raw game paths in edits (the Advanced tier): refused.

## Edit it from a data pack

A container's id is its template's: `game:prop_decoration_t1_storage_24` (an ordinary chest), `game:prop_decoration_t1_storage_24_magic`
(a Magic chest). Select by id, glob or trait (`"has": ["container"]`; `station` for the production stations).

- `"field": "craftingStock", "op": true` makes a container (any template with an inventory: a chest, a production station, a
  villager) part of its base's linked storage, so a station's fill and crafting from base storage take from it; `false` takes one
  out, the game's Magic chests too. The game decides which placed things are stock when it loads the templates: a change in the
  start's edits (a data pack, `GameStart`) is made in the templates and applies from that start, to every placed container of the
  template, also in a saved world. Since 0.2.0-dev.32.3 the field is `now`: a change after the start (a live change, a reloaded
  pack, `WorldLoad`) applies at once, through Kiln's own list of each base's crafting stock (the game's list, edited every frame
  after the game rebuilds it): a container made crafting stock that way takes **no** area deposits and has no deposit switch
  until a start makes it crafting stock (its `areaDeposit` reads false, an edit of it is refused for that entry). Where Kiln
  cannot do that on a game build, or another mod changed the same game code, such an edit is refused for that entry with the
  reason (with only the area deposit guard missing, taking a container out still works). What a container holds stays in it
  either way. An entry without an inventory (a well) is refused.
- `"field": "areaDeposit", "op": true`: a crafting stock container takes the quick stack station's area deposits (read at every
  deposit). A container newly made crafting stock starts with it **off**; a container that is not crafting stock has none (it reads
  `null` and an edit of it is refused for that entry), so make a container crafting stock and give it area deposits in one section
  (two edits). A player's own switch on one placed container can still turn its deposits off, never on: with `areaDeposit`
  false the container takes none, whatever its switch says.
- `water` is read-only: the wells and water barrels a base's seedling beds and recipes draw water from.
- `loot.slots.min` and `loot.slots.max` (whole numbers 0 to 255) set how many random items opening a **loot chest** or **loot
  container** gives (the game's `game:lootchest_*` and `game:lootcontainer_*` templates: the chests placed in the world, the
  bodies and searchable objects). Every loot template has the two numbers, and so has each of the players' own chests (a
  1 to 4 that nothing rolls: a chest a player placed never gives random items); a production station, a villager or an animal's
  feeder has none (`"has": ["component:randomLootSlotCount"]` selects the ones that do): it reads `null` and an absolute edit
  of it is refused for that entry alone, while a relative edit (`mul`, `add`) over a selection that includes one is refused
  whole, so select the loot containers first (their ids, `game:lootchest_*` and `game:lootcontainer_*`). A chest rolls once, when a player first
  opens it: one that was opened keeps its items. A change in the start's edits (a data pack, `GameStart`) is made in the
  templates before the world loads and reaches every container of it that has not rolled, also in a saved world; a change
  after the start (a live change, a reloaded pack) reaches the containers that load after it.
- `loot.disabled` is held: the game does not read that flag when a container is opened (it reads it when a creature is killed,
  [creatures](creatures.md) `loot.disabled`), so an edit of it is refused with the reason (unproven) and would change nothing: a
  lab on 12-07 set it on the wood chests from the start and all six that were opened still gave their 2 or 3 random items. A
  container that should give none is the count's: a `loot.slots.min` above the container's slot count gives no random items (the
  game's rule; not tried in a lab).
- **Keep the minimum at or under the container's slot count.** A container holds 8 slots (nearly all of them: 275 of the 312
  templates that have a count) and rolls **no random items at all** when `loot.slots.min` is above that count, never a
  clamped few. A change that can pass 8 needs a ceiling: `"op": {"mul": 2, "max": 8}` doubles and stops at 8. Kiln sets
  no limit of its own beyond 0 to 255, and `kiln lint` only points at a minimum it can see is above 8 (KL409, an info).
  `loot.slotsCap` is the container's own slot count, read-only (`null` for an entry without an inventory, such as a well; 8 on a loot chest, 24 on a player's chest): what
  a minimum must stay at or under. A pack that raises a minimum without a ceiling can read it back from the registry (C#:
  `chest.Loot.SlotsCap`) and stay under it; a data pack cannot read a value, so it gives its change the ceiling 8 (the 24 others, 10 to 104 slots, are
  mostly the players' own chests, which roll nothing; the few cheat chests of 104 slots stop at 8 too).
- The count is a roll, not a promise: a range keeps the game's lean towards its minimum (1 to 4 gives 1.9 items on
  average, 2 to 8 gives 3.3), a fixed count (min equal to max) gives exactly that many, and in multiplayer the game may add
  rolls on top. Fixed drops and barrels, vases and other things that are smashed or picked up are not containers that roll a
  count: they give their one roll each and have no field here.
- A crafting stock container counts for the base whose build zone it stands in; the zone sizes are
  [balance](balance.md) `buildzoneSizesPerAltarLevel`.
- No entry add or remove: a new container is a template of its own (a kiln.gamedata clone or a block), made crafting stock here
  by its id. An older boot resource patch that copies the Magic chest's crafting stock onto a template (EMBER) is an older writer
  under `craftingStock`; kiln.gamedata's `templates` section's area deposit switch one under `areaDeposit`.

## Edit it from C#

```csharp
[RegistryEntryPoints(RegistryEntryPoint.GameStart)]
public sealed class ChestStock : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        if (!Kiln.Registry.Registries.Available) return;    // kiln.registry: the host's registry transport
        Kiln.Registry.Registries.For(context).Alter(stage =>
        {
            var chest = stage.Storage["game:prop_decoration_t1_storage_24"];
            chest.CraftingStock = true;                         // GameStart: in the templates (WorldLoad: Kiln's list)
            if (chest.CraftingStock) chest.AreaDeposit = true;  // a container without crafting stock has no switch
        });
    }
}
```

`stage.Storage` is a `RegistryEntries<StorageEntry>` (`CraftingStock` and `AreaDeposit` bools, `Water` read-only, `Loot` for a
loot chest or loot container: `Loot.Slots.Min`, `Loot.Slots.Max`, the read-only `Loot.SlotsCap` and the held `Loot.Disabled`). A chest that gives exactly two random items:

```csharp
[RegistryEntryPoints(RegistryEntryPoint.GameStart)]
public sealed class SilverChestTwo : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        if (!Kiln.Registry.Registries.Available) return;
        Kiln.Registry.Registries.For(context).Alter(stage =>
        {
            var chest = stage.Storage["game:lootchest_random_silver_nomultiplayerscaling"];
            chest.Loot.Slots.Min = 2;   // both numbers: a minimum above the maximum or the slot count gives nothing
            chest.Loot.Slots.Max = 2;
        });
    }
}
```

The complete mods: [RegistryEdits sample](../../../../mods/samples/RegistryEdits/RegistryEditsMod.cs) (C#) and
[BaseStorage sample](../../../../mods/samples/BaseStorage/content/base-storage.json) (a data pack).

## Views

`RegistryViews.Find("storage")` is the stable view (608 templates on the current server build: 595 with an inventory, 13 water
sources). The advanced view `template` lists every template and reports `CoveredBy` where this registry maps the member
([views.md](views.md)).

Since 0.2.0-dev.32 an entry's `Template` is its template in that view, every component readable by kind
(`stage.Storage[id].Template.Get<JsonNode>("components[3]")`; [views.md](views.md#kinds-of-value-a-templates-components)). A component path this registry maps one to one names the
field (`CoveredBy`, or `Covers` for one index), and `stage.View("template")[id].Set(path, value)` edits it as this registry's field
(at WorldLoad, HotReload or in `Registries.Change`; never inside GameStart, where views are not open yet).

## Worked example

Every storage chest becomes part of its base's linked storage and takes area deposits:

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "storage", "select": { "id": "game:prop_decoration_t*_storage_*", "has": ["container"] }, "field": "craftingStock", "op": true },
      { "registry": "storage", "select": { "id": "game:prop_decoration_t*_storage_*", "has": ["container"] }, "field": "areaDeposit", "op": true }
    ]
  }
}
```

This is [`mods/samples/BaseStorage`](../../../../mods/samples/BaseStorage/content/base-storage.json)'s pack.

Every loot chest and loot container gives twice the random items, never past its 8 slots (a minimum over them would give
none): `has` keeps the pack to the containers that roll, `max` is the ceiling.

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "storage", "select": { "id": "game:lootchest_*", "has": ["component:randomLootSlotCount"] }, "field": "loot.slots.min", "op": { "mul": 2, "max": 8 } },
      { "registry": "storage", "select": { "id": "game:lootchest_*", "has": ["component:randomLootSlotCount"] }, "field": "loot.slots.max", "op": { "mul": 2, "max": 8 } },
      { "registry": "storage", "select": { "id": "game:lootcontainer_*", "has": ["component:randomLootSlotCount"] }, "field": "loot.slots.min", "op": { "mul": 2, "max": 8 } },
      { "registry": "storage", "select": { "id": "game:lootcontainer_*", "has": ["component:randomLootSlotCount"] }, "field": "loot.slots.max", "op": { "mul": 2, "max": 8 } }
    ]
  }
}
```

The creatures' random loot (what an enemy, an elite or a boss leaves) is [creatures](creatures.md) `loot.slots`: its own
fields on the creature, so a pack that wants both edits both registries. The elites' container takes **the creature's**
count, so that count needs the same ceiling.

## In multiplayer

`craftingStock`'s start value is made in the templates on each side at its own start, so **every player needs the mod**
(`side: both`, `clients: mod`), and the join compares it (`kiln.registry.boot`). A change after the start is the server's
sent to Kiln clients (`joinedClient: now`): the server sends each Kiln client the templates its list adds and takes out
(kiln:craftstock) at its join and on a change, and the client's own list follows, so its crafting menu and fill buttons count
the same chests; a hosting player's own game follows in process. A vanilla client counts the game's own stock (the server
still decides every craft and fill). `areaDeposit` is `now`: the content sync carries it to Kiln
clients, whose inventory screen shows the switch. `water` is read-only
([choosing clients](README.md#registry-only-packs-choosing-clients)).

`loot.*` is the server's alone (`joinedClient: serverOnly`): the server's fill decides what a container gives when a player
opens it, and a client only shows the items. A pack that sets only these fields is `side: server` with `clients: none`:
players install nothing, and a vanilla client can join.

## Known limits

- A player's own deposit switch on a container taken out of crafting stock is not kept: put back, it follows `areaDeposit` again.
- Taking the Magic chests out is allowed (every chest keeps its items, a saved world loads as before).
- Not yet seen in a real game: a Kiln client's crafting menu and fill button counting a chest made crafting stock, a quick stack
  station depositing into it, a vanilla client joining a server whose crafting stock differs, and a change after the start (Kiln's
  list of a base's crafting stock: the server's fills and crafts take from the chest; a container made crafting stock that way
  takes no area deposits).
- `loot.*`: a container that already rolled keeps its items (nothing re-rolls it). Not proven in a real game: whether a change
  after the start (a live change, a reloaded pack) reaches a container already loaded in the world (a start's edit is made
  before the world loads, and was counted on a fresh world), a multiplayer server (the game adds rolls for the players there),
  and what an enemy's kill gives (the creatures registry's side: a lab-spawned enemy rolls no items). Barrels, vases and the
  other things that are smashed or picked up roll once and have no count to change.
