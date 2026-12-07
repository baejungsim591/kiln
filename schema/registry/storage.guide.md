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
