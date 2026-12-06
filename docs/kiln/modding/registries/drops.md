# The `drops` registry

<!-- Generated from schema/registry/drops.json by tools/registrygen/registrygen.py. Do not edit. -->

The game's drop tables (default inventories): what a container, an enemy or a plant gives, with counts and chances.

Schema version 0.1.0, experimental (KILNX031: may change in any release until it is marked stable). C# entry type `Kiln.Registry.DropTableEntry`. What registries are, the stages, the conflict rules and how ids are made: [README](README.md).

Edits per call: 4,096. One `OnRegistry` callback (one phase of one entry point) or one `Registries.Change` takes at most this many edits of this registry; a call with more is refused whole, with the reason in kiln.log and registry.json, and nothing of it applies (the other calls do). The default for a registry whose schema declares none (4,096).

## Ids

- Game entries: `game:<stable name>`. Mod entries: `<mod id>:<name>`. All ids are lower case. The mod ids `game` and `kiln` are reserved: no mod's entries use them.
- Drop tables have no names in the game. A table that templates use is named after the first of them in name order, in lower case (game:lootcontainer_enemy_scavenger_melee01); a table no template uses is game:drops_<first 8 hex digits of its GUID>. When two tables would get the same name, the one that held it first keeps it and the other is game:<name>~<first 8 hex digits of its GUID>. A table's GUID also selects it (as data packs' drops section does today).
- Names: `DisplayName` (never empty; [display names](../display-names.md)) is the name of the template the table is named after (as for creatures); a table no template uses has a name made from its id.

## Fields

Applies: `now` = takes effect at the next use; `worldLoad` = takes effect when a world loads; `restart` = takes effect after a game restart. Ops: `number` = a value or the relative operations (mul, add, min, max, raiseOnly, lowerOnly); `set` = a value; `list` = clear, append, remove, replace; `indexed` = a list of fixed length, edited one element at a time (`xpPerLevel[2]`) with a value or a number operation. A field of a list's elements is named with [] in this table and with the element's index in an edit (`entries[3].chance`, or [*] for every element). Mapping: whether this Kiln maps the field onto the game; an unproven or unmapped field is refused per entry, with the reason, until a Kiln update maps it. Joined client: when a joined Kiln client consumes a server edit; see [README](README.md#what-a-joined-client-sees).

Groups of fields:

- `entries[].count`: How many of the item the entry gives: a number from min to max.

| Field | Type | Applies | Ops | Since | Mapping | Joined client | About |
|---|---|---|---|---|---|---|---|
| `entries` | list of entries, at most 4096 | now | list | 0.1.0 | mapped | serverOnly | The table's stacks in walk order (root group first, then its groups), then the stacks mods append, in the order they were appended. Index i in a field path (entries[3].chance) is that order. The game's stacks stay (their items and order); an append adds stacks at the end. |
| `entries[].item` | ref items | now | read-only | 0.1.0 | mapped | serverOnly | The item. Given when an entry is appended; read-only afterwards. |
| `entries[].count.min` | int 0..1000000 | now | number | 0.1.0 | mapped | serverOnly | The fewest the entry gives. |
| `entries[].count.max` | int 0..1000000 | now | number | 0.1.0 | mapped | serverOnly | The most the entry gives. |
| `entries[].chance` | float 0..1 | now | number | 0.1.0 | mapped | serverOnly | The chance the entry drops. |
| `entries[].weight` | float 0..1000000 | now | number | 0.1.0 | mapped | serverOnly | The weight of the entry in a group that picks one. |

## Entries

- Add (stage add, id `<your mod id>:<name>`): yes. GameStart only. A drop table of the mod's own: a copy of a game table (its stacks, with their counts and chances) under the mod's id, served to the game as a table of its own, so the game's table never changes. Its stacks are edited like any table's (counts, chances, weights; appended stacks). A crop's growth stage the mod clones through kiln.gamedata names it by its id (docs/kiln/services/gamedata.md, drop tables). A copy of another added table is refused (kiln#198). Since 0.2.0-dev.32.25.
- Add requires GameStart and an explicit present Kiln `like` id; clone chains end at a game entry. Kiln retains the stable identity and pins the structural base install-wide. Use a new id for an incompatible base.
- Remove: no. Drop tables are never removed: templates name them by GUID. Set a stack's chance to 0 instead.
- Raw game paths in edits (the Advanced tier): allowed.

## Edit it from a data pack

A table's id is named after the first template that uses it (`game:lootcontainer_enemy_scavenger_melee01`), or its GUID's first
digits (`game:drops_<8 hex>`). Its `entries` are listed in walk order (the root group first, then its groups), and an edit names
one by its index, or every one with `*`:

- `"field": "entries[3].chance"`, `"entries[*].count.max"`; each is a number operation. `entries[].item` is read-only.
- Append a stack: `"field": "entries", "list": {"append": [{"item": "game:material_t1_wood_logs", "count": {"min": 1, "max": 3}, "chance": 0.25}]}`
  (an element's struct is a nested object, as its C# type is; the older dotted leaves, `"count.min": 1`, still read, and naming
  one leaf both ways is refused; `kiln lint` checks every element). A leaf the append leaves out gives one of the item, always:
  `count` 1 to 1 (`max` is `min` when only `min` is given), `chance` 1, `weight` 1. The new stack goes into the table's root
  group (in a table that picks one stack by weight, it is one more to pick from), and its index is the one after the game's
  stacks: `entries[N]` for a table of N stacks, then `N + 1`, in the order the appends come, so an edit can name it like any
  other stack. Kiln's new-content back-end makes it (the one that puts new items into drop tables); a table that picks one of at
  most 64 entries takes no more, and the append is refused with that reason.
- A table keeps the game's stacks: an edit that takes one away, moves one or changes its item (`{"clear": true}`, a `remove`, a
  `replace` that is not the same stacks followed by new ones) is refused for that table, and the table keeps its values.
- A table's GUID also selects it (the older `drops` data-pack section does the same).

An item removed through the [items](items.md) or [loot](loot.md) registries has its slots here set to chance 0 and weight 0, never
resized: removal wins over a later chance edit of the same slot.

## Edit it from C#

```csharp
registry.Alter(stage =>
{
    var table = stage.Drops["game:lootcontainer_enemy_skeleton_elite"];
    foreach (var entry in table.Entries) entry.Chance = entry.Chance * 0.5;
    table.Entries[0].Count.Max = 5;                      // one stack's most
    var bonus = table.Entries.AppendNew();               // a new stack: what you set on it goes into the append
    bonus.Item = new RegistryId("game:material_t1_wood_logs");
    bonus.Count.Min = 1; bonus.Count.Max = 3; bonus.Chance = 0.25;
});
```

`stage.Drops` is a `RegistryEntries<DropTableEntry>`; `Entries` is a list of `DropEntry` (`Index`, `Item`, `Count.Min`,
`Count.Max`, `Chance`, `Weight`). A table the game has not loaded yet reads the value it takes when it loads (its base and the
writers' layers), and an edit of it waits ([README](README.md#explicit-changes-and-ready)). A stack's item is given when the stack
is appended (`Entries.AppendNew()` in C#, as above, or a data pack's `append`) and read-only after: setting `Item` on a stack that
exists throws `ArgumentException`, since the item is the stack's identity.

### A table of the mod's own

Since 0.2.0-dev.32.25 (mod API 0.2.49, kiln#198) a mod adds a drop table of its own at GameStart: a copy of a game table
under the mod's id. The game's table never changes; the copy starts with the game table's stacks, and the mod edits them like
any table's (counts, chances, weights, appended stacks), in `configure` or in a later stage.

```csharp
if (Capabilities.Is("registry.drops.add"))  // adding a table has its own row (GameStart only)
    registry.Add(stage =>
    {
        // a copy of the gentian harvest's table (Food_T5_raw_herb_Gentian x2..3)
        stage.Drops.AddLike(new("nightcrops:lily_harvest"), new("game:scatter_loot_coldheights_yellow_gentian_c_01_harvest"), table =>
        {
            table.Entries[0].Chance = 0;                     // the copied gentian stack: never (a stack's item cannot change)
            var lily = table.Entries.AppendNew();            // the mod's harvest
            lily.Item = new RegistryId("nightcrops:midnight_lily");
            lily.Count.Min = 2; lily.Count.Max = 3; lily.Chance = 1;
        });
    });
```

A data pack does the same with an entry add, then appends to it by its id:

```json
{ "registry": "drops", "entry": "add", "id": "nightcrops:lily_harvest", "like": "game:scatter_loot_coldheights_yellow_gentian_c_01_harvest" }
```

- `like` is a game table's id (registry.json's `drops` list; a table is named after the first template, by name, that uses it,
  so the gentian harvest's table is `game:scatter_loot_coldheights_yellow_gentian_c_01_harvest`). A copy of another added
  table is refused, and so is a `like` this game build has no table for: the mod's entry is refused whole, with the reason, as
  any registry's `AddLike` is.
- The table keeps a stable GUID made from its id, so a world saved with it finds it again. A table is never removed: a mod that
  wants it gone sets its chances to 0.
- Nothing uses a new table until a template names it. Today that is a crop's growth stage the mod clones through
  [kiln.gamedata](../../services/gamedata.md#clones-add): its `DefaultInventory.defaultInventory` takes the table's id (or any
  game table's id). A game template keeps its own table: setting one there is refused.

## Views

`RegistryViews.Find("drops")` is the stable view (420 tables on the current server build). The tables' stacks are
`entries[0].item`, `entries[0].count.min`, and so on, readable with `Get<T>` ([views.md](views.md)).

## Worked example

Elite skeletons drop half as often:

```json
{
  "format": 1,
  "registry": {
    "alter": [
      { "registry": "drops", "select": { "id": "game:lootcontainer_enemy_skeleton_elite" }, "field": "entries[*].chance", "op": { "mul": 0.5 } }
    ]
  }
}
```

This is the edit `mods/tests/registry-stage-test` runs in a lab. It applies at the next kill.

### A crop with its own harvest (kiln#198)

The game's gentian is a chain of templates: the seedling item places the plant (`T5_Plant_Growth_Yellow_Gentian`), whose
`Upgrade.levels` grow it through `..._Seedling_0`, `..._Seedling_1` and `..._2_harvest`; each stage holds its own drop table.
A mod's crop clones the stage that is harvested, points it at the mod's table, and clones the plant to grow into it. The
registry edits (`content/registry.json`):

```json
{
  "format": 1,
  "registry": {
    "add": [
      { "registry": "drops", "entry": "add", "id": "nightcrops:lily_harvest", "like": "game:scatter_loot_coldheights_yellow_gentian_c_01_harvest" }
    ],
    "alter": [
      { "registry": "drops", "select": { "id": "nightcrops:lily_harvest" }, "field": "entries[0].chance", "op": 0 },
      { "registry": "drops", "select": { "id": "nightcrops:lily_harvest" }, "field": "entries",
        "list": { "append": [ { "item": "nightcrops:midnight_lily", "count": { "min": 2, "max": 3 }, "chance": 1 } ] } }
    ]
  }
}
```

and the template clones (`content/crop.json`, kiln.gamedata's `templates` section):

```json
{
  "format": 1,
  "templates": { "add": [
    { "guid": "<a GUID of your own>", "name": "Nightcrops_Lily_Harvest", "base": "T5_Plant_Growth_Yellow_Gentian_2_harvest",
      "fields": { "DefaultInventory.defaultInventory": "nightcrops:lily_harvest" } },
    { "guid": "<another GUID of your own>", "name": "Nightcrops_Lily", "base": "T5_Plant_Growth_Yellow_Gentian",
      "fields": { "Upgrade.levels[2].upgradeEntity": "Nightcrops_Lily_Harvest" } }
  ] }
}
```

The mod's seedling item (an item clone of `game:t5_seedling_gentian`) places `Nightcrops_Lily` (`equipment.placedEntity`).
The seedling stages can keep the game's (they drop the seedling back) or be cloned the same way. Gentian itself still drops
gentian.

## In multiplayer

Drops are the server's (`serverOnly`); a vanilla client sees no difference and a pack of drop edits is `clients: none`
([choosing clients](README.md#registry-only-packs-choosing-clients)). A table of the mod's own is the server's too (a client never rolls
one), but the template clones that name it are new templates every player needs: a crop mod declares `"clients": "kiln"`, as
any mod with clones does ([kiln.gamedata clones](../../services/gamedata.md#clones-add)).

## Known limits

- A table cannot be removed, and a table is added only as a copy of a game table (not of another added one). An element
  appended keeps the physical slot order after the existing ones.
- A table of the mod's own is used only where a template the mod clones names it (a crop's growth stage); the 100 mining-node
  stages (rocks, ore, some wild plants) drop through their own list, not a table, and take no table.
- Not yet seen in a real game: a mod's own table rolled at a harvest (kiln#198).
- The registry shows at most 64 entries per list in `registry.json` (the rest are counted in `resultEntriesLeftOut`).
- Not yet seen in a real game: a drop table edit on a joined server's real kill.
