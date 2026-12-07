// SPDX-License-Identifier: MIT
// The parts of Crops: how an entity is told to be a planted crop's stage or root (CropReads, pure over ICropWorld), the
// per-step index of every crop (the fallback that holds when a game update drops the stage's back-links), and the running
// game's answers to it (KilnCropWorld). The game's names are the only knowledge here: the components DynamicUpgrade (on a
// growth root: the stage it spawned and that stage's level), DespawnLink and OwnerRelationship (on the stage: the root it
// links back to) and the template component Growth (what makes a root a crop, and not the flame altar that the game's
// upgrade program also serves). Offsets come from kiln.types by field name.
using System.Collections.ObjectModel;

namespace Kiln;

/// <summary>What a growth root's DynamicUpgrade says: the stage it spawned now (None: it has none) and that stage's level.</summary>
internal readonly record struct CropRoot(EntityId Stage, int Level);

/// <summary>An entity as Crops names it: its template and the name players see (never null or empty).</summary>
internal readonly record struct CropFacts(Guid? Template, string? TemplateName, string DisplayName, DisplayNameSource Source);

/// <summary>Why <c>queries.crops</c> is off, as the capability row says it.</summary>
internal readonly record struct CropsOff(CapabilityReason Reason, string Text);

/// <summary>What Crops asks of the running game (a seam: tests answer it themselves).</summary>
internal interface ICropWorld
{
    /// <summary>Why <c>queries.crops</c> is off now (decided again at each call), or null when it is on.</summary>
    CropsOff? Unavailable();

    /// <summary>A stamp that changes whenever the world may have changed: the service step and the server world's step.
    /// The per-step index is kept for one stamp.</summary>
    (ulong Step, ulong WorldStep) Stamp { get; }

    /// <summary>The entity exists in the server world.</summary>
    bool Exists(EntityId entity);

    /// <summary>The entity's DynamicUpgrade, or null when it has none; <paramref name="unreadable"/>: it has one that cannot
    /// be read as the type table says (then the result is null too).</summary>
    CropRoot? ReadRoot(EntityId entity, out bool unreadable);

    /// <summary>The entity's template has the game's Growth: it is a crop's root, not the flame altar's level model.</summary>
    bool HasGrowth(EntityId entity);

    /// <summary>The entities the entity links back to as a stage (its DespawnLink and OwnerRelationship targets and its
    /// record's parent), distinct and not none.</summary>
    IReadOnlyList<EntityId> BackLinks(EntityId entity);

    /// <summary>Every entity that has a DynamicUpgrade (one pass over the entity map).</summary>
    IReadOnlyList<EntityId> Roots();

    /// <summary>The levels of the crop's stages, ascending, from its root's template; null when they cannot be read here.</summary>
    IReadOnlyList<int>? Levels(EntityId root);

    /// <summary>The entity's template and name; never throws, never an empty name.</summary>
    CropFacts Describe(EntityId entity);

    /// <summary>Where the entity is, or null.</summary>
    WorldPosition? Position(EntityId entity);
}

/// <summary>Every crop root of the world as of one stamp, and which entity each names as its stage.</summary>
internal sealed class CropIndex(ICropWorld world, (ulong Step, ulong WorldStep) stamp, int generation)
{
    internal readonly ICropWorld World = world;
    internal readonly (ulong Step, ulong WorldStep) Stamp = stamp;
    internal readonly int Generation = generation;
    internal readonly List<(EntityId Root, CropRoot Data)> Crops = [];
    internal readonly Dictionary<EntityId, EntityId> RootOfStage = [];
    /// <summary>Roots whose DynamicUpgrade could not be read: a "not planted" answer is not safe while there are any.</summary>
    internal int Unreadable;
}

internal static class CropReads
{
    private static ICropWorld? _world;
    private static CropIndex? _index;
    private static bool _noted;

    /// <summary>The running game's answers (tests set their own).</summary>
    internal static ICropWorld World
    {
        get => _world ??= new KilnCropWorld();
        set
        {
            _world = value;
            _index = null;
        }
    }

    /// <summary>Tests: back to the running game's answers, no index, the note about missing back-links again.</summary>
    internal static void Reset()
    {
        _world = null;
        _index = null;
        _noted = false;
        KilnCropWorld.Forget();
    }

    /// <summary>Tick thread, <c>queries.crops</c> on: the seam to ask.</summary>
    internal static ICropWorld Ready(string api)
    {
        Services.RequireTickThread(api);
        QueriesCaps.Require(QueriesCaps.Crops);
        return World;
    }

    /// <summary>The index of this step: built on the first ask (one pass over the entities that have a DynamicUpgrade) and kept
    /// until the step or the server world's step changes.</summary>
    internal static CropIndex Index(ICropWorld w)
    {
        var stamp = w.Stamp;
        if (_index is { } known && ReferenceEquals(known.World, w) && known.Stamp == stamp && known.Generation == ServiceTick.Generation) return known;
        var index = new CropIndex(w, stamp, ServiceTick.Generation);
        foreach (var root in w.Roots())
        {
            if (!w.HasGrowth(root)) continue;
            if (w.ReadRoot(root, out var unreadable) is not { } data)
            {
                if (unreadable) index.Unreadable++;
                continue;
            }
            index.Crops.Add((root, data));
            if (!data.Stage.IsNone) index.RootOfStage[data.Stage] = root;
        }
        return _index = index;
    }

    // ---- Of ----

    internal static CropResult Of(ICropWorld w, EntityId entity)
    {
        if (entity.IsNone || !w.Exists(entity)) return Unknown(w, entity, "EntityGone");
        // a growth root asked about itself
        var own = w.ReadRoot(entity, out var ownUnreadable);
        if ((own is not null || ownUnreadable) && w.HasGrowth(entity))
            return own is { } root ? AsCrop(w, entity, root) : Unknown(w, entity, "Unreadable");
        // a stage: it links back to a root whose template has growth, and that root names it
        var unreadable = false;
        foreach (var candidate in w.BackLinks(entity))
        {
            if (candidate.IsNone || candidate == entity || !w.HasGrowth(candidate)) continue;
            var data = w.ReadRoot(candidate, out var bad);
            if (bad) unreadable = true;
            else if (data is { } linked && linked.Stage == entity) return AsStage(w, entity, candidate, linked);
        }
        // no back-link proves it (a game update may have dropped them): the roots name their stages, once per step
        var index = Index(w);
        if (index.RootOfStage.TryGetValue(entity, out var named) && w.ReadRoot(named, out _) is { } again && again.Stage == entity)
        {
            NoteIndexed(entity, named);
            return AsStage(w, entity, named, again);
        }
        return unreadable || index.Unreadable > 0 ? Unknown(w, entity, "Unreadable") : None(w, entity);
    }

    private static void NoteIndexed(EntityId stage, EntityId root)
    {
        if (_noted) return;
        _noted = true;
        Backend.Current.Log(0, LogLevel.Info,
            $"kiln.queries: crop stage {stage} was found through its root {root}'s DynamicUpgrade: its DespawnLink, OwnerRelationship and record parent do not name the root on this build");
    }

    // ---- All ----

    internal static IReadOnlyList<CropResult> All(ICropWorld w, WorldPosition? near, double radius)
    {
        var found = new List<(CropResult Crop, double Distance)>();
        foreach (var (root, data) in Index(w).Crops)
        {
            var distance = 0.0;
            if (near is { } from)
            {
                if (w.Position(root) is not { } at) continue;
                distance = at.DistanceTo(from);
                if (radius > 0 && distance > radius) continue;
            }
            found.Add((AsCrop(w, root, data), distance));
        }
        found.Sort(static (a, b) => a.Distance != b.Distance ? a.Distance.CompareTo(b.Distance) : a.Crop.Entity.Value.CompareTo(b.Crop.Entity.Value));
        return new ReadOnlyCollection<CropResult>([.. found.Select(f => f.Crop)]);
    }

    // ---- results ----

    private static CropResult Unknown(ICropWorld w, EntityId entity, string why)
    {
        var (_, _, name, source) = w.Describe(entity);
        return new CropResult(entity, CropPart.Unknown, why) { DisplayName = name, DisplayNameSource = source };
    }

    private static CropResult None(ICropWorld w, EntityId entity)
    {
        var (_, _, name, source) = w.Describe(entity);
        return new CropResult(entity, CropPart.None, null) { DisplayName = name, DisplayNameSource = source };
    }

    /// <summary>The answer for a stage already known to be <paramref name="root"/>'s current one.</summary>
    internal static CropResult StageOf(ICropWorld w, EntityId stage, EntityId root, CropRoot data) => AsStage(w, stage, root, data);

    private static CropResult AsStage(ICropWorld w, EntityId stage, EntityId root, CropRoot data)
    {
        var self = w.Describe(stage);
        var crop = w.Describe(root);
        var (index, count) = Order(w, root, data.Level);
        return new CropResult(stage, CropPart.Stage, null)
        {
            Crop = root, Stage = stage, StageLevel = data.Level, StageIndex = index, StageCount = count,
            CropTemplate = crop.Template, CropTemplateName = crop.TemplateName,
            StageTemplate = self.Template, StageTemplateName = self.TemplateName,
            DisplayName = self.DisplayName, DisplayNameSource = self.Source,
        };
    }

    private static CropResult AsCrop(ICropWorld w, EntityId root, CropRoot data)
    {
        var crop = w.Describe(root);
        var live = !data.Stage.IsNone && w.Exists(data.Stage);
        var result = new CropResult(root, CropPart.Crop, null)
        {
            Crop = root, CropTemplate = crop.Template, CropTemplateName = crop.TemplateName,
            DisplayName = crop.DisplayName, DisplayNameSource = crop.Source,
        };
        if (!live) return result;
        var stage = w.Describe(data.Stage);
        var (index, count) = Order(w, root, data.Level);
        return result with
        {
            Stage = data.Stage, StageLevel = data.Level, StageIndex = index, StageCount = count,
            StageTemplate = stage.Template, StageTemplateName = stage.TemplateName,
        };
    }

    /// <summary>The stage's place among its crop's stages (from the root's template), -1 and 0 when not known.</summary>
    private static (int Index, int Count) Order(ICropWorld w, EntityId root, int level)
    {
        if (w.Levels(root) is not { Count: > 0 } levels) return (-1, 0);
        for (var i = 0; i < levels.Count; i++)
            if (levels[i] == level) return (i, levels.Count);
        return (-1, levels.Count);
    }
}
