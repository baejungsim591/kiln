// SPDX-License-Identifier: MIT
// The running game's answers to Crops (ICropWorld): kiln.world's component reads by name, kiln.types' field offsets by
// name, kiln.spawn's template names and kiln.assets' template resources (the stages' levels). Nothing here is a number of
// the game's; a name the build does not have turns the row off with that name in its reason.
using System.Buffers.Binary;
using System.Globalization;

namespace Kiln;

/// <summary>Where the crop parts are on this build, found by name in the game's type table (kiln.types). The growth root's
/// stage (<c>DynamicUpgrade.entityId</c>) and level (<c>spawnedLevel</c>) are required, and so is the type <c>Growth</c>
/// (kiln.world reads a template component only by a type kiln.types has: without it no root would ever read as a crop);
/// a stage's links back (<c>DespawnLink.parentEntityId</c>, <c>OwnerRelationship.ownerEntityId</c>) are each optional:
/// without one the roots' own stage names (the per-step index) still tell a stage.</summary>
/// <param name="Stage">Offset of <c>DynamicUpgrade.entityId</c> (four bytes).</param>
/// <param name="Level">Offset of <c>DynamicUpgrade.spawnedLevel</c>.</param>
/// <param name="LevelSize">Its size in bytes (1, 2 or 4).</param>
/// <param name="Size">The size of <c>DynamicUpgrade</c> as the type table has it.</param>
/// <param name="DespawnParent">Offset of <c>DespawnLink.parentEntityId</c>, or -1.</param>
/// <param name="Owner">Offset of <c>OwnerRelationship.ownerEntityId</c>, or -1.</param>
internal sealed record CropLayout(int Stage, int Level, int LevelSize, int Size, int DespawnParent, int Owner);

internal static class CropLayouts
{
    internal const string UpgradeComponent = "DynamicUpgrade", DespawnComponent = "DespawnLink", OwnerComponent = "OwnerRelationship",
        GrowthComponent = "Growth";

    // one look-up, swapped whole: the row's check (a subscription to CropStageEvent, on the subscribing thread) and the tick
    // thread's reads may both ask, and neither may see a look-up half made (a miss with no reason, a step marked as tried
    // with no layout yet)
    private sealed record Tried(CropLayout? Layout, string? Why, ulong Step, int Generation);
    private static Tried? _tried;

    /// <summary>The layout of this build, or null (<see cref="Why"/> says why). Found once; a miss is asked again in a later
    /// step (kiln.types may come late in a test kit, never in a game). Any thread.</summary>
    internal static CropLayout? Layout
    {
        get
        {
            var (step, generation) = (ServiceTick.Step, ServiceTick.Generation);
            if (Volatile.Read(ref _tried) is { } tried && tried.Generation == generation && (tried.Layout is not null || tried.Step == step))
                return tried.Layout;
            var (layout, why) = Resolve();
            Volatile.Write(ref _tried, new Tried(layout, why, step, generation));
            return layout;
        }
    }

    /// <summary>Why <see cref="Layout"/> is null.</summary>
    internal static string Why => Volatile.Read(ref _tried)?.Why ?? "the crop layout was not looked up yet";

    /// <summary>Forgets the layout (tests).</summary>
    internal static void Reset() => Volatile.Write(ref _tried, null);

    private static (CropLayout?, string?) Resolve()
    {
        if (!GameTypes.Available) return (null, "kiln.types is not available: the game's growth data is found by name in the game's type table");
        var upgrade = GameTypes.Find("keen::ecs::" + UpgradeComponent);
        if (upgrade?.Field("entityId") is not { } stage || stage.Type.Resolved.Size != 4 || stage.Offset < 0 || stage.Offset + 4 > upgrade.Size)
            return (null, "kiln.types has no four-byte keen::ecs::DynamicUpgrade.entityId on this build");
        if (upgrade.Field("spawnedLevel") is not { } level || level.Type.Resolved.Size is not (1 or 2 or 4) || level.Offset < 0 ||
            level.Offset + level.Type.Resolved.Size > upgrade.Size)
            return (null, "kiln.types has no keen::ecs::DynamicUpgrade.spawnedLevel (one, two or four bytes) on this build");
        // the template component that makes a root a crop: kiln.world sizes a template read by kiln.types, so without the type
        // every root would read as "no Growth" and every planted crop as None, a wrong answer rather than an off row
        if (GameTypes.Find("keen::ecs::" + GrowthComponent) is not { Size: > 0 })
            return (null, "kiln.types has no keen::ecs::Growth on this build: a crop's root cannot be told from the flame altar's");
        return (new CropLayout(stage.Offset, level.Offset, level.Type.Resolved.Size, upgrade.Size,
            Link("DespawnLink", "parentEntityId"), Link("OwnerRelationship", "ownerEntityId")), null);
    }

    // the offset of a four-byte entity id field of a component, or -1: the field is optional
    private static int Link(string component, string field) =>
        GameTypes.Find("keen::ecs::" + component) is { } type && type.Field(field) is { } f && f.Type.Resolved.Size == 4 &&
        f.Offset >= 0 && f.Offset + 4 <= type.Size ? f.Offset : -1;
}

/// <summary>The running game's answers to Crops.</summary>
internal sealed class KilnCropWorld : ICropWorld
{
    internal const string JoinedText = "planted crops belong to the server world: a game joined to a server has none of its own";
    private const string WorldService = "kiln.world", SpawnService = "kiln.spawn", TypesService = "kiln.types";

    /// <summary>A game joined to a server (its world is the server's). Tests change it.</summary>
    internal static Func<bool> IsJoinedClient = static () =>
    {
        try { return Client.Available && Client.IsRemote; }
        catch (Exception e) when (e is InvalidOperationException or NotSupportedException or TypeInitializationException) { return false; }
    };

    // the stages' levels of a root template, found once per template and world generation
    private static readonly Dictionary<Guid, int[]?> LevelsOf = [];
    private static int _levelsIn = -1;

    internal static void Forget()
    {
        LevelsOf.Clear();
        _levelsIn = -1;
        CropLayouts.Reset();
    }

    public CropsOff? Unavailable()
    {
        if (IsJoinedClient()) return new CropsOff(CapabilityReason.WrongSide, JoinedText);
        if (!World.Available || !Capabilities.Is(WorldService))
            return new CropsOff(CapabilityReason.ServiceMissing, "kiln.world is not loaded");
        if (!Capabilities.Is("world.entities") || !Capabilities.Is("world.find"))
            return new CropsOff(CapabilityReason.ServiceMissing, "kiln.world cannot read or walk the entities on this build (world.entities, world.find)");
        if (!World.HasTemplateReads)
            return new CropsOff(CapabilityReason.ServiceOlder, "kiln.world reads no template values (older than 0.2.0-dev.32.9)");
        if (!Capabilities.Is(TypesService))
            return new CropsOff(CapabilityReason.ServiceMissing, "kiln.types is not loaded");
        return CropLayouts.Layout is null ? new CropsOff(CapabilityReason.SymbolMissing, CropLayouts.Why) : null;
    }

    public (ulong Step, ulong WorldStep) Stamp => (ServiceTick.Step, World.Status.WorldSteps);

    public bool Exists(EntityId entity) => World.Exists(entity);

    public CropRoot? ReadRoot(EntityId entity, out bool unreadable)
    {
        unreadable = false;
        if (CropLayouts.Layout is not { } layout || World.ReadBytes(entity, CropLayouts.UpgradeComponent) is not { } bytes) return null;
        if (bytes.Length < layout.Stage + 4 || bytes.Length < layout.Level + layout.LevelSize)
        {
            unreadable = true;
            return null;
        }
        var span = bytes.AsSpan();
        var level = layout.LevelSize switch
        {
            1 => span[layout.Level],
            2 => BinaryPrimitives.ReadUInt16LittleEndian(span[layout.Level..]),
            _ => BinaryPrimitives.ReadInt32LittleEndian(span[layout.Level..]),
        };
        return new CropRoot(new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(span[layout.Stage..])), level);
    }

    public bool HasGrowth(EntityId entity) => World.TryReadTemplate<byte>(entity, CropLayouts.GrowthComponent, out _);

    public IReadOnlyList<EntityId> BackLinks(EntityId entity)
    {
        var links = new List<EntityId>(3);
        if (CropLayouts.Layout is not { } layout) return links;
        Add(links, Link(entity, CropLayouts.DespawnComponent, layout.DespawnParent));
        Add(links, Link(entity, CropLayouts.OwnerComponent, layout.Owner));
        try
        {
            if (Capabilities.Is(SpawnService) && Spawn.Inspect(entity) is { } info) Add(links, info.Parent);
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException or NotSupportedException)
        {
            // the first two links, or the index, decide
        }
        return links;
    }

    private static void Add(List<EntityId> links, EntityId link)
    {
        if (!link.IsNone && !links.Contains(link)) links.Add(link);
    }

    private static EntityId Link(EntityId entity, string component, int offset) =>
        offset >= 0 && World.ReadBytes(entity, component) is { } bytes && bytes.Length >= offset + 4
            ? new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(offset)))
            : EntityId.None;

    public IReadOnlyList<EntityId> Roots() => World.Find(CropLayouts.UpgradeComponent);

    public IReadOnlyList<int>? Levels(EntityId root)
    {
        try
        {
            if (!ReflectedResources.Available || !Capabilities.Is(SpawnService) || Spawn.Inspect(root)?.Template is not { } template) return null;
            var generation = ServiceTick.Generation;
            if (_levelsIn != generation)
            {
                LevelsOf.Clear();
                _levelsIn = generation;
            }
            if (!LevelsOf.TryGetValue(template, out var levels)) LevelsOf[template] = levels = ReadLevels(template);
            return levels;
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException or NotSupportedException)
        {
            return null;
        }
    }

    // the levels of the Upgrade component of a root template, ascending; null when the template has none or cannot be read
    private static int[]? ReadLevels(Guid template)
    {
        try
        {
            if (ReflectedResources.Get(template, "keen::ecs::TemplateResource") is not { } resource) return null;
            for (var i = 0; i < resource.Count("components"); i++)
            {
                var part = $"components[{i}]";
                if (resource.VariantType(part)?.QualifiedName != "keen::ecs::Upgrade") continue;
                var levels = new int[resource.Count(part + ".levels")];
                for (var j = 0; j < levels.Length; j++)
                    levels[j] = Convert.ToInt32(resource[$"{part}.levels[{j}].level"], CultureInfo.InvariantCulture);
                Array.Sort(levels);
                return levels;
            }
            return null;
        }
        catch (Exception e) when (e is ArgumentException or InvalidDataException or KeyNotFoundException or InvalidCastException
                                      or FormatException or OverflowException or ResourcePathMiss or InvalidOperationException or NotSupportedException)
        {
            return null;
        }
    }

    public CropFacts Describe(EntityId entity)
    {
        try
        {
            if (!entity.IsNone && Capabilities.Is(SpawnService) && Spawn.Inspect(entity) is { Template: not null } info)
                return new CropFacts(info.Template, info.TemplateName, info.DisplayName, info.DisplayNameSource);
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException or ArgumentException or NotSupportedException)
        {
            // named below
        }
        return new CropFacts(null, null, DisplayNames.Derived(null, entity.IsNone ? "plant" : $"plant_{entity.Value:x8}"), DisplayNameSource.Derived);
    }

    public WorldPosition? Position(EntityId entity) => World.Position(entity);
}
