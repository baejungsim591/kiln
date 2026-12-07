// SPDX-License-Identifier: MIT
// Crops: which entities belong to a crop a player planted, and which growth stage a planted crop shows now
// (docs/kiln/services/queries.md#crops). Read only, server world, tick thread. Everything is read through kiln.world by
// component name and through kiln.types by field name, per build: no offset, size or enum number of the game is written
// here, and nothing is hooked or stored (the game spawns a stage again at every load and Kiln reads the links it gives it).
namespace Kiln;

/// <summary>What an entity is to a planted crop (<see cref="Crops.Of"/>).</summary>
public enum CropPart
{
    /// <summary>Kiln could not tell (<see cref="CropResult.Reason"/> says why). Never to be taken as "wild".</summary>
    Unknown = 0,
    /// <summary>Not part of a planted crop: a wild or world-placed plant, a scatter-spawned one, anything else.</summary>
    None = 1,
    /// <summary>The crop's current growth stage: what players see, loot and harvest, grown from a planted crop.</summary>
    Stage = 2,
    /// <summary>The planted crop itself: the growth root a seed placed. It stays while the crop lives; its stage comes and goes.</summary>
    Crop = 3,
}

/// <summary>An entity and the planted crop it belongs to (<see cref="Crops.Of"/>, <see cref="Crops.All"/>).
/// <see cref="Ok"/>: Kiln could tell, <see cref="Part"/> is <see cref="CropPart.Stage"/>, <see cref="CropPart.Crop"/> or
/// <see cref="CropPart.None"/>. Not <see cref="Ok"/>: <see cref="Part"/> is <see cref="CropPart.Unknown"/> and
/// <see cref="Reason"/> says why: <c>EntityGone</c> (no such entity now), or <c>Unreadable</c> (the game's growth data is
/// there but cannot be read as the type table says). An unknown entity is never a wild one.</summary>
/// <remarks>The crop (<see cref="Crop"/>) keeps its id while the game runs; its stage is a new entity at every growth step.
/// Keep a mod's per-crop data on the crop, not on the stage. Across a restart, by the game's code as read (not yet seen in
/// a lab): the crop is saved with the world, its stage is not, and the game spawns the stage again after the load, so data
/// that must outlive a restart goes in <c>EntityData</c> on the crop, as for any saved entity.</remarks>
/// <param name="Entity">The entity asked about.</param>
/// <param name="Part">What it is to a planted crop.</param>
/// <param name="Reason">Why <see cref="Part"/> is unknown; null when <see cref="Ok"/>.</param>
public sealed record CropResult(EntityId Entity, CropPart Part, string? Reason) : IKilnResult
{
    internal const string Unnamed = "Plant";

    /// <summary>True when Kiln could tell: <see cref="Part"/> is not <see cref="CropPart.Unknown"/>.</summary>
    public bool Ok => Part != CropPart.Unknown;

    /// <summary>True when the entity is a planted crop or its growth stage. False for <see cref="CropPart.None"/> and also for
    /// <see cref="CropPart.Unknown"/>: use <see cref="Crops.IsPlanted"/> to keep those two apart.</summary>
    public bool IsPlanted => Part is CropPart.Stage or CropPart.Crop;

    /// <summary>The planted crop (its growth root); <see cref="EntityId.None"/> unless <see cref="IsPlanted"/>. Key a mod's
    /// per-crop data on this.</summary>
    public EntityId Crop { get; init; }

    /// <summary>The crop's current growth stage; <see cref="EntityId.None"/> while it has none (just loaded, between two
    /// stages) and unless <see cref="IsPlanted"/>. Its id changes at every growth step and every load.</summary>
    public EntityId Stage { get; init; }

    /// <summary>The game's level of <see cref="Stage"/> (a cattail's six stages are levels 1 to 6); 0 with no stage.</summary>
    public int StageLevel { get; init; }

    /// <summary>The stage's place among the crop's stages, 0 for the first; -1 when Kiln cannot tell (no stage, or the game's
    /// resources cannot be read on this build).</summary>
    public int StageIndex { get; init; } = -1;

    /// <summary>How many stages the crop has; 0 when Kiln cannot tell.</summary>
    public int StageCount { get; init; }

    /// <summary>True when <see cref="Stage"/> is the crop's last stage (the ripe one for most crops); false also when not known.</summary>
    public bool IsLastStage => StageCount > 0 && StageIndex == StageCount - 1;

    /// <summary>The crop's template (when <see cref="IsPlanted"/>).</summary>
    public Guid? CropTemplate { get; init; }

    /// <summary>The crop's template name, the game's debug name (when <see cref="IsPlanted"/>).</summary>
    public string? CropTemplateName { get; init; }

    /// <summary>The template of <see cref="Stage"/> (when it has one).</summary>
    public Guid? StageTemplate { get; init; }

    /// <summary>The template name of <see cref="Stage"/>, the game's debug name (when it has one).</summary>
    public string? StageTemplateName { get; init; }

    /// <summary>The name players see for <see cref="Entity"/>, the entity asked about, never null or empty: its template's
    /// name (the game's text when Kiln has it), else a name made from the template, else "Plant".</summary>
    public string DisplayName { get; init; } = Unnamed;

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource { get; init; }

    /// <summary>"crop 12 (Cattails) stage 3 of 6", or the part and the reason.</summary>
    public override string ToString() => Part switch
    {
        CropPart.Crop => $"crop {Crop} ({DisplayName}){(Stage.IsNone ? ", no stage now" : $", stage {Stage} level {StageLevel}")}",
        CropPart.Stage => $"stage {Stage} of crop {Crop} ({DisplayName}), level {StageLevel}{(StageCount > 0 && StageIndex >= 0 ? $", {StageIndex + 1} of {StageCount}" : "")}",
        CropPart.None => $"{Entity} ({DisplayName}) is not part of a planted crop",
        _ => $"{Entity}: unknown ({Reason})",
    };
}

/// <summary>
/// Planted crops in the server world (read only, tick thread). A crop a player planted is a growth <b>root</b>, the thing a
/// seed placed, and its current growth <b>stage</b>, the entity players see, gather and harvest. The game keeps both and
/// links them; a wild plant of the same template has no root. <see cref="Of"/> tells a planted crop's parts from anything else
/// by those links, so a mod can keep the game's own template ids and still treat planted crops differently. It works on the
/// server world (a dedicated server, or the hosting player's game); a game joined to a server has its row off.
/// </summary>
/// <remarks>
/// <para>What "planted" means: grown by the game's growth from a growth root (any of the game's crop roots), proven both ways:
/// the entity names a root whose template has growth, and that root names the entity as its current stage. Kiln does not
/// try to prove a player placed the root: the game keeps no such mark.</para>
/// <para>The stage is a new entity at every growth step: per-crop data belongs on the root (<see cref="CropResult.Crop"/>),
/// never on the stage. Across a restart, by the game's code as read (not yet seen in a lab): the stage is never saved, the
/// root is, and after a load the game spawns the root's current stage again with a new entity id, so for a short time
/// after a load a root has no stage. <see cref="CropStageEvent"/> says when a stage appears.</para>
/// </remarks>
[ServerOnly]
public static class Crops
{
    /// <summary>The capability of <see cref="Of"/>, <see cref="IsPlanted"/>, <see cref="All"/> and <see cref="CropStageEvent"/>:
    /// kiln.world's entity reads and template reads, and the game's growth data found by name in kiln.types. Off on a game
    /// joined to a server.</summary>
    public const string Capability = "queries.crops";

    /// <summary>What <paramref name="entity"/> is to a planted crop, read now: its growth stage, the crop itself, neither
    /// (<see cref="CropPart.None"/>), or not known (<see cref="CropPart.Unknown"/>: <c>EntityGone</c>, <c>Unreadable</c>).</summary>
    /// <exception cref="KilnUnavailableException"><c>queries.crops</c> is off (a game joined to a server, no kiln.world or
    /// template reads, or the game's growth data is not in kiln.types on this build).</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability("queries.crops")]
    public static CropResult Of(EntityId entity) => CropReads.Of(CropReads.Ready("Crops.Of"), entity);

    /// <summary>Whether <paramref name="entity"/> is a planted crop or its growth stage: true; not part of one: false; Kiln
    /// cannot tell (the entity is gone, or its growth data cannot be read): null, which is never to be taken as false.</summary>
    /// <exception cref="KilnUnavailableException"><c>queries.crops</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability("queries.crops")]
    public static bool? IsPlanted(EntityId entity) => Of(entity).Part switch
    {
        CropPart.Stage or CropPart.Crop => true,
        CropPart.None => false,
        _ => null,
    };

    /// <summary>Every planted crop in the server world, each as <see cref="CropPart.Crop"/> with its current stage, nearest to
    /// <paramref name="near"/> first (then by entity id). Without <paramref name="near"/> the whole world, by entity id. A crop
    /// whose growth data cannot be read is left out. Built from one pass over the world's entities, shared by every call
    /// of the same step.</summary>
    /// <param name="near">Where to measure from; null for no point.</param>
    /// <param name="radius">With <paramref name="near"/>: only crops within this many metres of it; 0 for no limit.</param>
    /// <exception cref="ArgumentException"><paramref name="radius"/> is negative or not a number, or <paramref name="near"/> is not finite.</exception>
    /// <exception cref="KilnUnavailableException"><c>queries.crops</c> is off.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    [ServerOnly, TickThreadOnly, RequiresCapability("queries.crops")]
    public static IReadOnlyList<CropResult> All(WorldPosition? near = null, double radius = 0)
    {
        if (!(radius >= 0) || double.IsInfinity(radius)) throw new ArgumentException($"Crops.All: radius {radius} is not a finite number of metres, 0 or more", nameof(radius));
        if (near is { } n && !(double.IsFinite(n.X) && double.IsFinite(n.Y) && double.IsFinite(n.Z)))
            throw new ArgumentException("Crops.All: near is not a finite position", nameof(near));
        return CropReads.All(CropReads.Ready("Crops.All"), near, radius);
    }
}
