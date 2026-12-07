// SPDX-License-Identifier: MIT
// CropStageEvent: a planted crop's growth stage appeared (docs/kiln/services/queries.md#crops). Kiln watches the growth roots'
// DynamicUpgrade (the stage each one names) once a step, only while some handler subscribes: with none, no step reads
// anything and nothing is kept. The roots are found by one pass over the world's entity map every few steps (a pass is the
// costly part, as it is for the doors); between passes each root already followed is read once a step, so a crop that grows
// or is made again is seen at once and a crop just planted within a third of a second. Nothing is hooked and no program of
// the game's is wrapped: the game's own growth program spawns the stage, and the root names it at the end of that step,
// which is what is seen in the next one.
namespace Kiln;

/// <summary>Why a crop's stage appeared (<see cref="CropStageEvent.Cause"/>).</summary>
public enum CropStageCause
{
    /// <summary>The first stage Kiln saw of this crop in this world: it was just planted, or the crop was already growing when
    /// the first handler subscribed or the world was loaded (every live crop is reported once then).</summary>
    Appeared = 1,
    /// <summary>The crop grew: this stage's level is higher than the one before it.</summary>
    Grew = 2,
    /// <summary>The game made the stage again at the same level, or at a lower one (a mod or a command set the crop back, for
    /// example). The stage's entity id is a new one.</summary>
    Respawned = 3,
}

/// <summary>
/// A planted crop's growth stage appeared: a crop was planted, grew to its next stage, got its stage again (set back), or was
/// there when the world was loaded. Posted in the step after the game spawned the stage, on the tick thread. Not
/// cancelable. Built only while someone subscribes. Only for planted crops (<see cref="Crops"/>); a wild plant never raises it. Server world: a
/// game joined to a server has <c>queries.crops</c> off and subscribing throws <see cref="KilnUnavailableException"/>.
/// </summary>
/// <remarks>
/// <para>The stage is a new entity each time. Key per-crop data on <see cref="Crop"/>, the root, which keeps its id while the
/// game runs. By the game's code as read (not yet seen in a lab), the stage is not saved and the game spawns it again after a
/// load, so this event is also how a mod learns of a crop's stage in a new session; data that must outlive a restart goes in
/// <c>EntityData</c> on the root, as for any saved entity.</para>
/// <para>While a handler subscribes, Kiln walks the world's entities for new growth roots once every
/// few steps and reads each crop it follows once a step: a crop that grows is seen in the next step, a crop just planted
/// within about a third of a second.</para>
/// <para>Subscribing late reports every live crop once (<see cref="CropStageCause.Appeared"/>). Several stages of one crop in
/// one step (a mod setting its level twice) raise one event, for the stage that is there when Kiln looks.</para>
/// </remarks>
[ServerOnly, TickThreadOnly]
public sealed class CropStageEvent : KilnEvent, IEntityEvent
{
    static CropStageEvent()
    {
        EventProducers.Register(typeof(CropStageEvent), Crops.Capability, CropWatch.WhyOff, allowPending: true);
        CropWatch.Start();
    }

    /// <summary>Makes the event (Kiln posts it; a mod or a test may make one to test its handler).</summary>
    /// <param name="stage">The crop's new stage as <see cref="Crops.Of"/> answers for it (<see cref="CropPart.Stage"/>).</param>
    /// <param name="cause">Why it appeared.</param>
    /// <exception cref="ArgumentNullException"><paramref name="stage"/> is null.</exception>
    /// <exception cref="ArgumentException"><paramref name="stage"/> is not a <see cref="CropPart.Stage"/>.</exception>
    public CropStageEvent(CropResult stage, CropStageCause cause)
    {
        ArgumentNullException.ThrowIfNull(stage);
        if (stage.Part != CropPart.Stage) throw new ArgumentException($"a crop stage event is about a {nameof(CropPart.Stage)}, not a {stage.Part}", nameof(stage));
        Info = stage;
        Cause = cause;
    }

    /// <summary>The new stage as <see cref="Crops.Of"/> answers for it: its crop, level, place among the crop's stages, templates
    /// and name.</summary>
    public CropResult Info { get; }

    /// <summary>The planted crop (its growth root, which keeps its id): key a mod's per-crop data on it.</summary>
    public EntityId Crop => Info.Crop;

    /// <summary>The crop's new growth stage entity: the one players see, loot and harvest.</summary>
    public EntityId Stage => Info.Stage;

    /// <summary>The game's level of <see cref="Stage"/> (a cattail's six stages are levels 1 to 6), as
    /// <see cref="CropResult.StageLevel"/>.</summary>
    public int StageLevel => Info.StageLevel;

    /// <summary>Why the stage appeared.</summary>
    public CropStageCause Cause { get; }

    /// <summary>The stage's place among the crop's stages, 0 for the first; -1 when Kiln cannot tell.</summary>
    public int StageIndex => Info.StageIndex;

    /// <summary>How many stages the crop has; 0 when Kiln cannot tell.</summary>
    public int StageCount => Info.StageCount;

    /// <summary>True when the stage is the crop's last (the ripe one for most crops); false also when not known.</summary>
    public bool IsLastStage => Info.IsLastStage;

    /// <summary>The name players see for the stage, never null or empty.</summary>
    public string DisplayName => Info.DisplayName;

    /// <summary>Where <see cref="DisplayName"/> comes from.</summary>
    public DisplayNameSource DisplayNameSource => Info.DisplayNameSource;

    /// <inheritdoc/>
    public bool Involves(EntityId entity) => !entity.IsNone && (entity == Crop || entity == Stage);

    /// <summary>A one-line description: the stage, its crop, level and cause.</summary>
    public override string ToString() => $"crop {Crop}: {DisplayName} {Stage} level {StageLevel} ({Cause})";
}

/// <summary>The watch behind <see cref="CropStageEvent"/>: while a handler subscribes, once a step, every growth root's stage.</summary>
internal static class CropWatch
{
    private sealed class State
    {
        public bool IsCrop;  // the root's template has Growth (a flame altar's has not: the game's upgrade program serves it too)
        public bool Has;
        public EntityId Stage;
        public int Level;
        public ulong Mark;
    }

    /// <summary>Steps between two passes over the world's entity map for new growth roots (24.5 steps are a second).</summary>
    internal const int PassEvery = 8;

    private static readonly object Lock = new();
    private static IDisposable? _tick;
    private static int _tickGeneration = -1;
    private static readonly Dictionary<EntityId, State> Seen = [];
    private static List<EntityId> _known = [];   // the roots the last pass found, read again at every step in between
    private static ulong _passedAt, _session;
    private static bool _passed, _failed;

    /// <summary>Adds the step handler (once per service tick generation: tests that reset the tick add it again).</summary>
    internal static void Start()
    {
        lock (Lock)
        {
            var generation = ServiceTick.Generation;
            if (_tick is not null && _tickGeneration == generation) return;
            _tick?.Dispose();
            _tick = ServiceTick.Add("kiln.queries crop stages", Poll);
            _tickGeneration = generation;
        }
    }

    /// <summary>Why <see cref="CropStageEvent"/> cannot be produced now although its row reads available, or null (asked at
    /// every subscription).</summary>
    internal static string? WhyOff()
    {
        QueriesCaps.Rows.Ensure();
        return QueriesCaps.CropsUnavailable()?.Text;
    }

    /// <summary>Forgets what was seen (tests, and a world that ended).</summary>
    internal static void Reset()
    {
        Seen.Clear();
        _known = [];
        _passed = false;
        _failed = false;
        _session = 0;
    }

    /// <summary>How many roots are followed (tests).</summary>
    internal static int Followed => Seen.Count;

    // no handler, or no server world: nothing kept, and nothing made either (this runs at every step while idle)
    private static void Idle()
    {
        if (Seen.Count > 0) Seen.Clear();
        if (_known.Count > 0) _known = [];
        _passed = false;
    }

    private static void Poll(in TickInfo tick)
    {
        if (!Events.HasSubscribers<CropStageEvent>())
        {
            Idle();
            return;
        }
        // the ids of one server world mean nothing in the next: a game that hosts may load another world, or the same one
        // again, without a restart, and a root or stage there can have an id seen here before. What was seen goes with the
        // world it was seen in; the new world's crops are reported anew (Appeared)
        var session = TaskBackend.Current?.WorldSession(WorldKind.Server, out _) ?? 0;
        if (session != _session)
        {
            Idle();
            _session = session;
        }
        var world = CropReads.World;
        var step = tick.Step;
        // a pass over the entity map at the first step with a handler and every PassEvery steps after it; in between, the roots it found
        var pass = !_passed || step - _passedAt >= PassEvery;
        IReadOnlyList<EntityId> roots;
        try
        {
            if (world.Unavailable() is not null)
            {
                Idle();
                return;
            }
            if (pass)
            {
                roots = world.Roots();
                _known = [.. roots];
                (_passed, _passedAt) = (true, step);
            }
            else roots = _known;
        }
        catch (Exception e) when (e is InvalidOperationException or KilnUnavailableException or NotSupportedException)
        {
            // no server world now (the main menu, a world that is ending): nothing to follow
            Idle();
            if (!_failed) Backend.Current.Log(0, LogLevel.Info, $"kiln.queries: crop stages are not watched now: {e.Message}");
            _failed = true;
            return;
        }
        _failed = false;
        List<(EntityId Root, CropRoot Data, State State)>? found = null;  // made only in a step that has something to post
        foreach (var root in roots)
        {
            if (!Seen.TryGetValue(root, out var state))
            {
                if (!pass) continue;  // a root is followed from the pass that found it
                Seen[root] = state = new State { IsCrop = world.HasGrowth(root) };
            }
            if (pass) state.Mark = step;
            if (!state.IsCrop || world.ReadRoot(root, out _) is not { } data || data.Stage.IsNone) continue;
            if (state.Has && state.Stage == data.Stage) continue;
            if (!world.Exists(data.Stage)) continue;  // named, not there yet: looked at again in the next step
            (found ??= []).Add((root, data, state));
        }
        // roots that are gone (not in this pass) are forgotten: an id can be used again
        if (pass && Seen.Count > roots.Count)
            foreach (var gone in Seen.Where(kv => kv.Value.Mark != step).Select(kv => kv.Key).ToList()) Seen.Remove(gone);
        if (found is null) return;
        foreach (var (root, data, state) in found)
        {
            var cause = !state.Has ? CropStageCause.Appeared : data.Level > state.Level ? CropStageCause.Grew : CropStageCause.Respawned;
            state.Has = true;
            state.Stage = data.Stage;
            state.Level = data.Level;
            Events.Post(new CropStageEvent(CropReads.StageOf(world, data.Stage, root, data), cause));
        }
    }
}
