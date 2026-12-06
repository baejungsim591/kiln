// SPDX-License-Identifier: MIT
using System.Diagnostics.CodeAnalysis;
using System.Text.Json.Nodes;
namespace Kiln.Registry;

/// <summary>Entry creation and visibility, available only on the registries that support them.
/// GameStart intent is retained for each world; later entry points return RestartRequired.</summary>
/// <remarks>Since 0.2.0-dev.32 every mod-made entry goes through one definition path: an added entry is made by the same
/// back-end Kiln's older APIs use (a kiln.gamedata clone for creatures, impacts, buffs, perks and abilities, a kiln.skills node
/// for skills, a kiln.content definition for items and recipes), and what those older APIs and blocks define is a registry
/// entry too (registry.json lists it under its mod's Kiln id, and other mods' registry edits reach it).</remarks>
[Experimental("KILNX031"), RegistryThreadOnly]
public static class RegistryEntryOperations
{
    /// <summary>Adds a new item under the current mod's stable id, inheriting a stable entry's shape and values.
    /// Configure typed fields here; Kiln translates identifiers and never deletes existing saved copies.</summary>
    [RequiresCapability("registry.items.add")]
    public static void AddLike(this RegistryEntries<ItemEntry> entries, RegistryId id, RegistryId like, Action<ItemEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a recipe under the current mod's stable id, inheriting the source recipe's station and requirements.</summary>
    [RequiresCapability("registry.recipes.add")]
    public static void AddLike(this RegistryEntries<RecipeEntry> entries, RegistryId id, RegistryId like, Action<RecipeEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a recipe at a station: a game station, or one a mod adds (<see cref="AddLike(RegistryEntries{StationEntry}, RegistryId, RegistryId, RegistryId, Action{StationEntry})"/>,
    /// whose recipes are the recipes that name it). Its requirements start as the like recipe's.</summary>
    [RequiresCapability("registry.recipes.add")]
    public static void AddLike(this RegistryEntries<RecipeEntry> entries, RegistryId id, RegistryId like, RegistryId station, Action<RecipeEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries);
        if (station.Value is null) throw new ArgumentException("station is a stations Kiln id", nameof(station));
        entries.AddLikeCore(id, like, configure, new JsonObject { ["station"] = station.Value });
    }
    /// <summary>Adds a creature: a copy of a game creature's template under the current mod's stable id, with its components,
    /// behaviour and values; the fields set here are this entry's own. A copy of another added creature is refused.</summary>
    [RequiresCapability("registry.creatures.add")]
    public static void AddLike(this RegistryEntries<CreatureEntry> entries, RegistryId id, RegistryId like, Action<CreatureEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a buff: a copy of a game buff's record (its program, configs and look) under the current mod's stable id.</summary>
    [RequiresCapability("registry.buffs.add")]
    public static void AddLike(this RegistryEntries<BuffEntry> entries, RegistryId id, RegistryId like, Action<BuffEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a perk: a copy of a game perk under the current mod's stable id; items name it in their perks.</summary>
    [RequiresCapability("registry.perks.add")]
    public static void AddLike(this RegistryEntries<PerkEntry> entries, RegistryId id, RegistryId like, Action<PerkEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds an ability: a copy of a game ability's timed sequence under the current mod's stable id.</summary>
    [RequiresCapability("registry.abilities.add")]
    public static void AddLike(this RegistryEntries<AbilityEntry> entries, RegistryId id, RegistryId like, Action<AbilityEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds an impact: a copy of a game impact's template (a projectile or an area) under the current mod's stable id;
    /// it runs its like's program.</summary>
    [RequiresCapability("registry.impacts.add")]
    public static void AddLike(this RegistryEntries<ImpactEntry> entries, RegistryId id, RegistryId like, Action<ImpactEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a skill-tree node like a game node (its effect, kind, class and levels), linked as its like node is. The tree
    /// is built with it when the world loads; a character's save stays valid with or without the mod (a node that is gone is
    /// taken off before the game checks the tree). A node like a root of the tree is refused.</summary>
    [RequiresCapability("registry.skills.add")]
    public static void AddLike(this RegistryEntries<SkillNodeEntry> entries, RegistryId id, RegistryId like, Action<SkillNodeEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a skill-tree node like a game node, linked with <paramref name="links"/> (game nodes or nodes a mod adds): it
    /// can be unlocked once one of them is.</summary>
    [RequiresCapability("registry.skills.add")]
    public static void AddLike(this RegistryEntries<SkillNodeEntry> entries, RegistryId id, RegistryId like, IReadOnlyList<RegistryId> links, Action<SkillNodeEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); ArgumentNullException.ThrowIfNull(links);
        if (links.Count == 0 || links.Any(l => l.Value is null)) throw new ArgumentException("an added node needs at least one link, each a skills Kiln id", nameof(links));
        entries.AddLikeCore(id, like, configure, new JsonObject { ["links"] = new JsonArray(links.Select(l => (JsonNode?)JsonValue.Create(l.Value)).ToArray()) });
    }
    /// <summary>Makes an item the current mod adds drop as random loot like another item (its labels, rarities and where it
    /// drops), with the stack sizes set here. The id is the item's: the item must be added by the same mod.</summary>
    [RequiresCapability("registry.loot.add")]
    public static void AddLike(this RegistryEntries<ItemLootEntry> entries, RegistryId id, RegistryId like, Action<ItemLootEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Adds a crafting station of the mod's own, placed by <paramref name="item"/> (an item a mod adds); the recipes that
    /// name it as their station are its recipes.</summary>
    [RequiresCapability("registry.stations.add")]
    public static void AddLike(this RegistryEntries<StationEntry> entries, RegistryId id, RegistryId like, RegistryId item, Action<StationEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries);
        if (item.Value is null) throw new ArgumentException("item is an items Kiln id", nameof(item));
        entries.AddLikeCore(id, like, configure, new JsonObject { ["item"] = item.Value });
    }
    /// <summary>Adds a drop table of the current mod's own: a copy of a game drop table (its stacks, with their counts and chances)
    /// under the mod's stable id, so the game's table never changes. Its stacks are edited like any table's in
    /// <paramref name="configure"/> and later stages: counts, chances and weights, and stacks appended with
    /// <c>Entries.AppendNew()</c>. A crop's growth stage the mod clones through kiln.gamedata names it by its id in
    /// <c>DefaultInventory.defaultInventory</c>. A copy of another added table is refused.</summary>
    [RequiresCapability("registry.drops.add")]
    public static void AddLike(this RegistryEntries<DropTableEntry> entries, RegistryId id, RegistryId like, Action<DropTableEntry> configure)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.AddLikeCore(id, like, configure);
    }
    /// <summary>Hides matching items from loot, drops and recipes. Copies already in inventories, equipment or containers stay usable.
    /// Refused whole for an item when drop exclusion is unproven or would leave an unsafe all-zero group.</summary>
    [RequiresCapability("registry.items.remove")]
    public static void Remove(this RegistryEntries<ItemEntry> entries, string pattern)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.RemoveCore(pattern);
    }
    /// <summary>Hides matching recipes from station lists and the crafting menu; recipe data is retained.</summary>
    [RequiresCapability("registry.recipes.remove")]
    public static void Remove(this RegistryEntries<RecipeEntry> entries, string pattern)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.RemoveCore(pattern);
    }
    /// <summary>Disables matching random-loot entries without removing their items or existing copies.</summary>
    [RequiresCapability("registry.loot.remove")]
    public static void Remove(this RegistryEntries<ItemLootEntry> entries, string pattern)
    {
        ArgumentNullException.ThrowIfNull(entries); entries.RemoveCore(pattern);
    }
}
