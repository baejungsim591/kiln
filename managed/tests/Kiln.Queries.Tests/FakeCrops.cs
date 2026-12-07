// SPDX-License-Identifier: MIT
// A fake game for Crops (ICropWorld): growth roots with the stage they name, stages with their back-links, wild plants, a flame
// altar's level model (a root with no Growth), roots whose bytes cannot be read, and call counters for the per-step index.
using Kiln;

namespace QueriesTests;

internal sealed class FakeCrops : ICropWorld
{
    public CropsOff? Off;
    public ulong Step = 1, WorldStep = 1;
    public readonly HashSet<EntityId> Alive = [], Growth = [], Unreadable = [];
    public readonly Dictionary<EntityId, CropRoot> Upgrades = [];
    public readonly List<EntityId> Order = [];
    public readonly Dictionary<EntityId, List<EntityId>> Links = [];
    public readonly Dictionary<EntityId, int[]> StageLevels = [];
    public readonly Dictionary<EntityId, WorldPosition> At = [];
    public int RootsCalls, ReadCalls, GrowthCalls, ExistsCalls;

    public static EntityId E(uint id) => new(id);

    public CropsOff? Unavailable() => Off;
    public (ulong Step, ulong WorldStep) Stamp => (Step, WorldStep);

    public bool Exists(EntityId entity)
    {
        ExistsCalls++;
        return Alive.Contains(entity);
    }

    public CropRoot? ReadRoot(EntityId entity, out bool unreadable)
    {
        ReadCalls++;
        unreadable = Unreadable.Contains(entity);
        return !unreadable && Upgrades.TryGetValue(entity, out var r) ? r : null;
    }

    public bool HasGrowth(EntityId entity)
    {
        GrowthCalls++;
        return Growth.Contains(entity);
    }

    public IReadOnlyList<EntityId> BackLinks(EntityId entity) => Links.TryGetValue(entity, out var l) ? l : [];

    public IReadOnlyList<EntityId> Roots()
    {
        RootsCalls++;
        return [.. Order];
    }

    public IReadOnlyList<int>? Levels(EntityId root) => StageLevels.TryGetValue(root, out var l) ? l : null;

    public CropFacts Describe(EntityId entity)
    {
        var name = $"Scatter_Loot_Test_Plant_{entity.Value:00}";
        return new CropFacts(new Guid((int)entity.Value, 0, 0, new byte[8]), name, DisplayNames.FromDebugName(name), DisplayNameSource.Derived);
    }

    public WorldPosition? Position(EntityId entity) => At.TryGetValue(entity, out var p) ? p : null;

    // ---- the game ----

    /// <summary>A planted crop: a growth root naming <paramref name="stage"/> (0: none yet) of <paramref name="level"/>; the stage
    /// links back to the root unless <paramref name="back"/> is false (a game update that drops the links).</summary>
    public EntityId Crop(uint root, uint stage = 0, int level = 0, bool back = true, int[]? levels = null, WorldPosition? at = null)
    {
        Plant(E(root));
        Upgrades[E(root)] = new CropRoot(E(stage), level);
        if (levels is not null) StageLevels[E(root)] = levels;
        if (at is { } p) At[E(root)] = p;
        if (stage != 0)
        {
            Alive.Add(E(stage));
            if (back) Links[E(stage)] = [E(root)];
        }
        return E(root);
    }

    private void Plant(EntityId root)
    {
        Alive.Add(root);
        Growth.Add(root);
        if (!Order.Contains(root)) Order.Add(root);
    }

    /// <summary>The root names another stage (the game grew the crop, or made its stage again).</summary>
    public void Name(uint root, uint stage, int level, bool back = true)
    {
        Upgrades[E(root)] = new CropRoot(E(stage), level);
        if (stage == 0) return;
        Alive.Add(E(stage));
        if (back) Links[E(stage)] = [E(root)];
    }

    /// <summary>A plant nobody planted: no root names it, nothing links back.</summary>
    public EntityId Wild(uint id)
    {
        Alive.Add(E(id));
        return E(id);
    }

    /// <summary>The flame altar's level model: a root that has a DynamicUpgrade and no Growth, and a model that links back to it.</summary>
    public EntityId Altar(uint root, uint model)
    {
        Alive.Add(E(root));
        Alive.Add(E(model));
        if (!Order.Contains(E(root))) Order.Add(E(root));
        Upgrades[E(root)] = new CropRoot(E(model), 1);
        Links[E(model)] = [E(root)];
        return E(model);
    }

    /// <summary>A growth root whose DynamicUpgrade is there and cannot be read as the type table says.</summary>
    public EntityId Broken(uint root)
    {
        Plant(E(root));
        Unreadable.Add(E(root));
        return E(root);
    }
}
