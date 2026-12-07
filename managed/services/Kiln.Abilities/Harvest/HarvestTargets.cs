// SPDX-License-Identifier: MIT
// Harvest's parts (since 0.2.0-dev.32.17): which entity a hit lands on (HarvestTargets, pure over IHarvestWorld), the
// running game's answers to it (KilnHarvestWorld), and the capability row abilities.harvest (HarvestCaps).
// Everything game-specific is read from the running game: MiningNode and DynamicUpgrade by kiln.types' names and
// offsets, the "Skill" weapon category from the item registry by its type's name, the program from Kiln's own .kimp.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>An entity as Harvest describes it: its template and the name players see.</summary>
internal readonly record struct HarvestEntity(Guid? Template, string? TemplateName, string DisplayName, DisplayNameSource Source);

/// <summary>What Harvest asks of the running game (a seam: tests answer it themselves).</summary>
internal interface IHarvestWorld
{
    /// <summary>A game joined to a server (its world is the server's).</summary>
    bool IsJoinedClient { get; }

    /// <summary>Why <c>abilities.harvest</c> is not available now (the row decided again), or null when it is.</summary>
    string? Unavailable();

    /// <summary>The entity is a player in the game; <paramref name="cannotTell"/> says why that cannot be known here.</summary>
    bool IsPlayer(EntityId player, out string? cannotTell);

    /// <summary>The entity's template and name, or null when it is not in the server world.</summary>
    HarvestEntity? Describe(EntityId entity);

    /// <summary>The entity is a creature or a character (the game's Actor).</summary>
    bool IsActor(EntityId entity);

    /// <summary>The entity is a resource node (the game's MiningNode, on its template or on itself), and what it gives;
    /// null when that cannot be read here.</summary>
    bool? Node(EntityId entity, out HarvestResource resource);

    /// <summary>The growth stage a growing plant has now (the game's DynamicUpgrade.entityId; None: none yet), or null
    /// when the entity is not a growing plant (or that cannot be read).</summary>
    EntityId? Stage(EntityId entity);

    /// <summary>The entity is a planted crop's growth stage or the crop itself (the crop answer, <see cref="Crops.IsPlanted"/>);
    /// null when that cannot be told here.</summary>
    bool? IsPlanted(EntityId entity);

    /// <summary>The entity offers an interaction (gathered by hand, with E).</summary>
    bool HasOffer(EntityId entity);

    /// <summary>Sends one harvesting hit from <paramref name="player"/> at <paramref name="target"/>; null when it went,
    /// else why not (nothing was hit).</summary>
    string? Hit(EntityId target, EntityId player, out EntityId impact);
}

/// <summary>Which entity a harvesting hit lands on. Pure over <see cref="IHarvestWorld"/>.</summary>
internal static class HarvestTargets
{
    internal const string ByHandText =
        "it is gathered by hand (with E), not with a hit: Gameplay.Inject.Loot gives what it holds";
    internal const string NotANodeText = "not a plant, bush, tree, rock or ore vein, and not a growing plant";
    internal const string GrowingText = "the crop's current growth stage gives nothing to a hit (it is still growing)";
    internal const string ActorText = "a creature or a character: hit those with Combat, not Harvest";
    internal const string UnreadableText = "the game's resource-node data cannot be read on this build";

    internal static HarvestResult Resolve(IHarvestWorld w, EntityId entity)
    {
        if (entity.IsNone) return new HarvestResult(HarvestStatus.NotLoaded, entity, "no entity");
        if (w.Describe(entity) is not { } self)
            return new HarvestResult(HarvestStatus.NotLoaded, entity, $"{entity} is not in the server world");
        if (w.IsActor(entity)) return No(HarvestStatus.NotHarvestable, entity, self, ActorText);
        switch (w.Node(entity, out var resource))
        {
            case null: return No(HarvestStatus.Unavailable, entity, self, UnreadableText);
            // a node asked about as it is: a wild one, or a planted crop's stage given as the stage itself (the crop answer decides)
            case true: return Found(entity, entity, self, resource, planted: w.IsPlanted(entity) == true);
        }
        if (w.Stage(entity) is not { } stage)
            return No(HarvestStatus.NotHarvestable, entity, self, w.HasOffer(entity) ? ByHandText : NotANodeText);
        if (stage.IsNone) return No(HarvestStatus.NotHarvestable, entity, self, "the growing plant has no growth stage now");
        if (w.Describe(stage) is not { } staged)
            return No(HarvestStatus.NotLoaded, entity, self, $"its growth stage {stage} is not in the server world");
        if (w.IsActor(stage)) return No(HarvestStatus.NotHarvestable, entity, self, ActorText);
        switch (w.Node(stage, out resource))
        {
            case null: return No(HarvestStatus.Unavailable, entity, self, UnreadableText);
            case true: return Found(entity, stage, staged, resource, planted: true);
        }
        return No(HarvestStatus.NotHarvestable, entity, self, w.HasOffer(stage) || w.HasOffer(entity) ? ByHandText : GrowingText);
    }

    private static HarvestResult Found(EntityId entity, EntityId target, HarvestEntity d, HarvestResource resource, bool planted) =>
        new(HarvestStatus.Ok, entity, null)
        {
            Target = target, Planted = planted, Resource = resource, Template = d.Template, TemplateName = d.TemplateName,
            DisplayName = d.DisplayName, DisplayNameSource = d.Source,
        };

    private static HarvestResult No(HarvestStatus status, EntityId entity, HarvestEntity d, string why) =>
        new(status, entity, why) { DisplayName = d.DisplayName, DisplayNameSource = d.Source };
}

/// <summary>The running game's answers to Harvest: kiln.world, kiln.spawn, kiln.players, kiln.types and
/// kiln.abilities.</summary>
internal sealed class KilnHarvestWorld : IHarvestWorld
{
    public bool IsJoinedClient => HarvestCaps.IsJoinedClient();

    public string? Unavailable()
    {
        AbilitiesCaps.Ensure();
        HarvestCaps.Refresh();  // the world may have come or gone since the last refresh
        var row = Capabilities.Get(Harvesting.Capability);
        if (row.State == CapabilityState.Available) return null;
        return row.ReasonText.Length > 0 ? row.ReasonText
            : row.State == CapabilityState.Pending ? $"{Harvesting.Capability} is pending" : $"{Harvesting.Capability} is not available";
    }

    public bool IsPlayer(EntityId player, out string? cannotTell)
    {
        cannotTell = Players.Available ? null : "kiln.players is not loaded";
        return cannotTell is null && !player.IsNone && Players.IsPlayer(player);
    }

    public HarvestEntity? Describe(EntityId entity) =>
        Spawn.Inspect(entity) is { } i ? new HarvestEntity(i.Template, i.TemplateName, i.DisplayName, i.DisplayNameSource) : null;

    public bool IsActor(EntityId entity) => World.Has(entity, "Actor") || World.ReadTemplateBytes(entity, "Actor") is not null;

    public bool? Node(EntityId entity, out HarvestResource resource)
    {
        resource = HarvestResource.Other;
        if (HarvestCaps.NodeField() is not { } f) return null;
        var bytes = World.ReadTemplateBytes(entity, HarvestCaps.NodeComponent) ?? World.ReadBytes(entity, HarvestCaps.NodeComponent);
        if (bytes is null) return false;
        if (f.Offset < 0 || f.Type.Resolved.Size is not (1 or 2 or 4) || f.Offset > bytes.Length - f.Type.Resolved.Size)
            return null;  // a node with unreadable data is not permission to send a destructive hit
        resource = HarvestCaps.ResourceOf(bytes, f);
        return true;
    }

    public EntityId? Stage(EntityId entity)
    {
        if (HarvestCaps.StageField() is not { } offset) return null;
        var bytes = World.ReadBytes(entity, HarvestCaps.StageComponent);
        if (bytes is null || offset < 0 || offset + 4 > bytes.Length) return null;
        return new EntityId(BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(offset)));
    }

    public bool? IsPlanted(EntityId entity)
    {
        try
        {
            return Crops.IsPlanted(entity);
        }
        catch (Exception e) when (e is KilnUnavailableException or InvalidOperationException)
        {
            return null;  // queries.crops is off: unknown reads as not planted, as before it existed
        }
    }

    public bool HasOffer(EntityId entity) => World.Has(entity, "InteractionOfferRuntime");

    public string? Hit(EntityId target, EntityId player, out EntityId impact)
    {
        impact = EntityId.None;
        if (HarvestCaps.SkillCategory() is not { } skill) return HarvestCaps.NoSkillText;
        if (World.Position(target) is not { } at) return $"{target} has no position";
        if (HarvestCaps.EnsureProgram() is { } why) return why;
        var task = Abilities.RunProgram(Harvesting.Program, at, new ImpactOptions
        {
            Root = player,
            Configs = new ImpactConfigs { [Harvesting.TargetVariable] = target, [Harvesting.CategoryVariable] = skill },
            Tag = "harvest",
        });
        if (task.IsFaulted) return $"the hit was not sent: {task.Exception?.GetBaseException().Message}";
        impact = task.Result;
        return null;
    }
}

/// <summary>The capability row <c>abilities.harvest</c> (managed, session) and the game data Harvest reads, each found
/// in the running game by name.</summary>
internal static class HarvestCaps
{
    internal const string JoinedText = "harvesting belongs to the server: a game joined to a server hits nothing of its own";
    internal const string NoSkillText = "the game's item registry has no weapon category of type Skill on this build";

    // The game's names Kiln reads by (kiln.types' reflection): the components and fields, the item registry's
    // weapon categories and the category type Harvest's hit carries.
    internal const string NodeComponent = "MiningNode", StageComponent = "DynamicUpgrade";
    private const string NodeType = "keen::ecs::MiningNode", StageType = "keen::ecs::DynamicUpgrade";
    private const string ItemRegistryType = "keen::ItemRegistryResource", SkillName = "Skill";

    internal static Func<bool> IsJoinedClient = static () =>
    {
        try { return Client.Available && Client.IsRemote; }
        catch (Exception e) when (e is InvalidOperationException or NotSupportedException or TypeInitializationException) { return false; }
    };

    private static Guid? _skill;
    private static bool _skillSearched;
    private static string? _refused;
    private static byte[]? _blob;

    /// <summary>Decides the row again and reports it (ServiceCaps writes it only when it changed). Never throws.</summary>
    internal static void Refresh()
    {
        try
        {
            var buffs = AbilitiesCaps.BuffsNow();
            // found: true; looked in the registry and not found: false; the registry not read yet: null (a wait)
            bool? skill = (buffs.State == CapabilityState.Available ? SkillCategory() : _skill) is not null ? true : _skillSearched ? false : null;
            var (state, reason, text) = Decide(IsJoinedClient(), buffs, Players.Available, World.Available, World.HasTemplateReads,
                NodeField() is not null && StageField() is not null, ReflectedResources.Available, skill, _refused);
            ServiceCaps.Report(Harvesting.Capability, state, reason, text);
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or NotSupportedException
                                      or TypeInitializationException or FileNotFoundException or FileLoadException)
        {
            ModLog.Warn($"kiln.abilities: {Harvesting.Capability} was not reported: {e.Message}");
        }
    }

    /// <summary>The <c>abilities.harvest</c> row. The hit is an Impact program run at the target (what
    /// <c>abilities.buffs</c> needs: kiln.abilities' natives, programs and instance hooks, kiln.spawn with components),
    /// credited to a player (kiln.players), aimed by the game's data (kiln.world's template reads, kiln.types' MiningNode
    /// and DynamicUpgrade, the item registry's Skill category through kiln.assets' resources). <paramref name="skill"/>:
    /// the Skill category was found (null: not looked for yet). <paramref name="refused"/>: why kiln.abilities refused
    /// Kiln's program. Pure.</summary>
    internal static (CapabilityState State, CapabilityReason Reason, string Text) Decide(bool joined,
        (CapabilityState State, CapabilityReason Reason, string Text) buffs, bool players, bool world, bool templateReads,
        bool types, bool resources, bool? skill, string? refused)
    {
        if (joined) return (CapabilityState.Unavailable, CapabilityReason.WrongSide, JoinedText);
        if (buffs.State == CapabilityState.Unavailable)
            return (CapabilityState.Unavailable, buffs.Reason, buffs.Text.Length > 0 ? buffs.Text : "needs abilities.buffs");
        if (!players) return (CapabilityState.Unavailable, CapabilityReason.ServiceMissing, "kiln.players is not loaded");
        if (!world) return (CapabilityState.Unavailable, CapabilityReason.ServiceMissing, "kiln.world is not loaded");
        if (!templateReads)
            return (CapabilityState.Unavailable, CapabilityReason.ServiceOlder, "kiln.world reads no template values (older than 0.2.0-dev.32.9)");
        if (!types)
            return (CapabilityState.Unavailable, CapabilityReason.SymbolMissing,
                "the game's types do not describe MiningNode.resourceType and DynamicUpgrade.entityId on this build (kiln.types)");
        if (!resources)
            return (CapabilityState.Unavailable, CapabilityReason.ServiceMissing,
                "needs kiln.assets' resource reads (assets.resources) to find the game's Skill weapon category");
        if (refused is not null) return (CapabilityState.Unavailable, CapabilityReason.Faulted, $"Kiln's harvest program was refused: {refused}");
        if (skill == false) return (CapabilityState.Unavailable, CapabilityReason.SymbolMissing, NoSkillText);
        if (buffs.State == CapabilityState.Pending || skill is null) return (CapabilityState.Pending, CapabilityReason.Session, AbilitiesCaps.WaitingText);
        return (CapabilityState.Available, CapabilityReason.None, "");
    }

    /// <summary>MiningNode's resourceType field (its offset and enum type), or null when kiln.types does not have it.</summary>
    internal static GameField? NodeField() => Field(NodeType, "resourceType");

    /// <summary>The offset of DynamicUpgrade.entityId, or null when kiln.types does not have it.</summary>
    internal static int? StageField() => Field(StageType, "entityId") is { } f && f.Type.Resolved.Size == 4 ? f.Offset : null;

    private static GameField? Field(string type, string field)
    {
        try
        {
            return GameTypes.Available ? GameTypes.Find(type)?.Field(field) : null;
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or NotSupportedException)
        {
            return null;
        }
    }

    /// <summary>What a MiningNode value gives: its resourceType named by the enum's own value names (Wood, Stone).</summary>
    internal static HarvestResource ResourceOf(byte[] node, GameField field)
    {
        var type = field.Type.Resolved;
        if (field.Offset < 0 || type.Size is not (1 or 2 or 4) || field.Offset + type.Size > node.Length) return HarvestResource.Other;
        long v = type.Size switch
        {
            1 => node[field.Offset],
            2 => BinaryPrimitives.ReadUInt16LittleEndian(node.AsSpan(field.Offset)),
            _ => BinaryPrimitives.ReadUInt32LittleEndian(node.AsSpan(field.Offset)),
        };
        return ResourceNamed(type.EnumValues, v);
    }

    /// <summary>The enum value's name as a <see cref="HarvestResource"/>. Pure.</summary>
    internal static HarvestResource ResourceNamed(IReadOnlyList<(string Name, long Value)> values, long v)
    {
        foreach (var (name, value) in values)
            if (value == v)
                return Enum.TryParse<HarvestResource>(name, ignoreCase: true, out var r) && r != HarvestResource.Other ? r : HarvestResource.Other;
        return HarvestResource.Other;
    }

    /// <summary>The GUID of the game's weapon category whose type is Skill (the item registry's weaponCategories), looked
    /// up once a server world is here and kept: game data, the same for the whole process. Null when not found.</summary>
    internal static Guid? SkillCategory()
    {
        if (_skill is { } known) return known;
        if (_skillSearched || !ReflectedResources.Available) return null;
        try
        {
            foreach (var r in ReflectedResources.All(ItemRegistryType))
            {
                _skillSearched = true;  // searched once the registry is here; until then the next refresh looks again
                var d = r.Bytes;
                var n = ResourceLayout.Count(d, ResourceLayout.Locate(d, r.Type, "weaponCategories"), "weaponCategories");
                for (var i = 0; i < n; i++)
                {
                    var at = $"weaponCategories[{i}].weaponCategory.categoryType";
                    var spot = ResourceLayout.Locate(d, r.Type, at);
                    var v = Convert.ToInt64(ResourceLayout.Read(d, spot, at), System.Globalization.CultureInfo.InvariantCulture);
                    if (!string.Equals(spot.Type.Resolved.EnumValues.FirstOrDefault(e => e.Value == v).Name, SkillName, StringComparison.Ordinal))
                        continue;
                    // the entry's 16-byte id, as the game hashes it (FNV-1a) when a hit names the category
                    var id = ResourceLayout.Locate(d, r.Type, $"weaponCategories[{i}].guid");
                    if (id.Type.Resolved.Size != 16 || id.Offset < 0 || id.Offset > d.Length - 16) continue;
                    var g = new Guid(d.AsSpan(id.Offset, 16));
                    if (g != Guid.Empty) return _skill = g;
                }
            }
        }
        catch (Exception e) when (e is ArgumentException or InvalidDataException or NotSupportedException or OverflowException
                                      or InvalidCastException or FormatException or KeyNotFoundException or InvalidOperationException)
        {
            _skillSearched = true;
            ModLog.Warn($"kiln.abilities: {Harvesting.Capability}: the item registry's weapon categories were not read: {e.Message}");
        }
        return null;
    }

    /// <summary>Kiln's harvest program, from Harvest/programs/harvest_hit.kimp (assembled with tools/impact).</summary>
    internal static byte[] Blob
    {
        get
        {
            if (_blob is { } b) return b;
            using var s = typeof(HarvestCaps).Assembly.GetManifestResourceStream("Kiln.Harvest.harvest_hit.bin")
                          ?? throw new InvalidOperationException("Kiln.Abilities has no harvest_hit.bin");
            using var m = new MemoryStream();
            s.CopyTo(m);
            return _blob = m.ToArray();
        }
    }

    /// <summary>Kiln's harvest program is in this world's ImpactRegistry with the variables Harvest sets: null, else why
    /// not. A refusal (a program kiln.abilities will not take) turns the row off for the process.</summary>
    internal static string? EnsureProgram()
    {
        var id = Abilities.Programs.IdOf(Harvesting.Program);
        try
        {
            Abilities.EnsureProgram(() => Abilities.Programs.Info(id) is not null, static () =>
            {
                Abilities.Programs.RegisterCore(Blob, out var waiting);
                return waiting;
            }, "Harvesting.Hit");
        }
        catch (ArgumentException e)
        {
            _refused = e.Message;
            Refresh();
            return $"Kiln's harvest program was refused: {e.Message}";
        }
        catch (Exception e) when (e is InvalidOperationException or NotSupportedException)
        {
            return e.Message;  // the registry is still loading, or kiln.abilities went away
        }
        var vars = Abilities.Programs.Variables(id);
        return Abilities.FindVar(vars, Harvesting.TargetVariable) is { Size: 4 } && Abilities.FindVar(vars, Harvesting.CategoryVariable) is { Size: 16 }
            ? null
            : "Kiln's harvest program in this world's registry is not the one Kiln ships (its variables differ)";
    }
}
