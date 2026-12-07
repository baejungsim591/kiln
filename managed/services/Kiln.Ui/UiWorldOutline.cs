// SPDX-License-Identifier: MIT
// Ui.World.Outline (0.2.0-dev.30.3, GitHub issue #111): an entity's model outlined in this player's game with the game's
// own highlight. Native: kiln.render v2 (native/core/abi/services/kiln_render.h, "Outlines"): Kiln keeps the game's
// highlight groups Group1 and Group2 and colours them itself. Per-mod handles end with the mod's unload. Usage:
// docs/kiln/render.md "Outlines".
using System.Collections.Concurrent;

namespace Kiln;

/// <summary>How <see cref="Ui.World.Outline"/> outlines an entity. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
public sealed record OutlineOptions
{
    private readonly TimeSpan? _duration;

    /// <summary>The outline's colour. Its alpha must be above 0 (<see cref="Ui.World.Outline"/> throws
    /// <see cref="ArgumentException"/> otherwise). Default: <see cref="Ui.World.DefaultOutlineColor"/> (gold).
    /// Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    public Color Color { get; init; } = Ui.World.DefaultOutlineColor;

    /// <summary>The colour breathes (a 1.2 s period, 40 % to 100 % brightness). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    public bool Pulse { get; init; }

    /// <summary>Also seen through walls (default false; client only, like the outline). The game's highlight is drawn with
    /// the model and hidden by what stands in front, so Kiln adds its own silhouette on its UI layer every frame: the
    /// entity's projected bounds (a box about 1.2 m wide and high at the entity's position) as a hull outline with a soft
    /// fill, in <see cref="Color"/>, breathing with <see cref="Pulse"/> and ending with the outline
    /// (<see cref="Duration"/>, Dispose). It draws over everything, also where the model is in view (the game's highlight
    /// still shows there too), and not while the entity is not in this client's world or the camera is not known. Its own
    /// row: <see cref="Ui.World.ThroughWallsCapability"/>. Asking while it is off throws <see cref="KilnUnavailableException"/>
    /// with that row's reason. Only the native outline winner in <see cref="OutlineState.Shown"/> draws the silhouette:
    /// the player's off setting, competing requests and the game's or another tool's highlight suppress it too.
    /// Since 0.2.0-dev.30.5 (mod API 0.2.14).</summary>
    public bool ThroughWalls { get; init; }

    /// <summary>The through-walls silhouette's shape (only with <see cref="ThroughWalls"/>; no effect without it).
    /// <see cref="SilhouetteShape.Auto"/> (the default) draws the hull of the entity's model as the game holds it
    /// (kiln.render reads the model instance, Kiln.Ui its positions) and the box while that shape is not known: still
    /// being read, a model Kiln cannot read, or the row <see cref="Ui.World.MeshSilhouetteCapability"/> off.
    /// <see cref="SilhouetteShape.Box"/> always draws the box (the look before 0.2.0-dev.32.13); since 0.2.0-dev.32.28 Kiln
    /// then also tells kiln.render (v9 or later) not to read the entity's model for the request, so a Box silhouette costs no
    /// model reads each client step. <see cref="SilhouetteShape.Mesh"/>
    /// draws only the model's shape, nothing while it is not known; asking for it while the row
    /// <see cref="Ui.World.MeshSilhouetteCapability"/> is off throws <see cref="KilnUnavailableException"/> with the row's
    /// reason. <see cref="WorldOutline.SilhouetteShown"/> and <see cref="WorldOutline.SilhouetteReason"/> say what was drawn.
    /// Since 0.2.0-dev.32.13.</summary>
    public SilhouetteShape Silhouette { get; init; }

    private readonly float _glow = 1f;

    /// <summary>How strongly the through-walls silhouette glows: its fill, edge and halo are drawn at this share of
    /// <see cref="Color"/>'s alpha (pulsing with <see cref="Pulse"/>). Above 0 and at most 1; default 1. The game's own
    /// highlight on the model is not changed. Since 0.2.0-dev.32.13.</summary>
    /// <exception cref="ArgumentOutOfRangeException">0 or less, above 1, or not a number.</exception>
    public float GlowIntensity
    {
        get => _glow;
        init
        {
            if (!(value > 0f && value <= 1f))
                throw new ArgumentOutOfRangeException(nameof(GlowIntensity), value, "GlowIntensity is above 0 and at most 1");
            _glow = value;
        }
    }

    /// <summary>Among mods' outlines on the same entity the highest priority shows; on a tie the newest. The others wait
    /// (<see cref="OutlineReason.Outshone"/>) and take over when it ends. When more than two colours are in use, the
    /// colours of the highest-priority outlines keep the game's two highlight groups and the others share them
    /// (<see cref="WorldOutline.ColorShared"/>). Default 0. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    public int Priority { get; init; }

    /// <summary>How long the outline lasts; null (the default) = until you dispose it, your mod unloads, the entity
    /// despawns or the client world ends. Otherwise above zero and at most <see cref="uint.MaxValue"/> milliseconds
    /// (about 49 days). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    /// <exception cref="ArgumentOutOfRangeException">Zero, negative, or longer than <see cref="uint.MaxValue"/> ms.</exception>
    public TimeSpan? Duration
    {
        get => _duration;
        init
        {
            if (value is { } d && (d <= TimeSpan.Zero || d.TotalMilliseconds > uint.MaxValue))
                throw new ArgumentOutOfRangeException(nameof(Duration), d,
                    "an outline's Duration is above zero and at most uint.MaxValue milliseconds (null: until disposed)");
            _duration = value;
        }
    }

    /// <summary>KilnRenderOutline.duration_ms: 0 = until removed; a part of a millisecond counts as one.</summary>
    internal uint DurationMs => _duration is { } d ? (uint)Math.Min(uint.MaxValue, Math.Ceiling(d.TotalMilliseconds)) : 0;
}

/// <summary>The shape of a through-walls silhouette (<see cref="OutlineOptions.Silhouette"/>,
/// <see cref="WorldOutline.SilhouetteShown"/>). Since 0.2.0-dev.32.13.</summary>
public enum SilhouetteShape
{
    /// <summary>The model's shape when Kiln knows it, else the box. Since 0.2.0-dev.32.13.</summary>
    Auto = 0,

    /// <summary>A box about 1.2 m wide and high at the entity's position. Since 0.2.0-dev.32.13.</summary>
    Box = 1,

    /// <summary>The hull of the entity's model, placed and turned as the game draws it. Since 0.2.0-dev.32.13.</summary>
    Mesh = 2,
}

/// <summary>Why a through-walls silhouette was not drawn as asked in the latest overlay frame
/// (<see cref="WorldOutline.SilhouetteReason"/>). Since 0.2.0-dev.32.13.</summary>
public enum SilhouetteReason
{
    /// <summary>Drawn as asked (<see cref="SilhouetteShape.Auto"/>: in the model's shape). Since 0.2.0-dev.32.13.</summary>
    None = 0,

    /// <summary>The outline was not asked with <see cref="OutlineOptions.ThroughWalls"/>: no silhouette. Since 0.2.0-dev.32.13.</summary>
    NotThroughWalls = 1,

    /// <summary>The outline does not show now (it waits, the game's highlight shows, or it ended): no silhouette.
    /// Since 0.2.0-dev.32.13.</summary>
    OutlineNotShown = 2,

    /// <summary>The model's shape is still being read (a step or a few frames): <see cref="SilhouetteShape.Auto"/> draws
    /// the box meanwhile, <see cref="SilhouetteShape.Mesh"/> nothing. Since 0.2.0-dev.32.13.</summary>
    ShapePending = 3,

    /// <summary>Kiln cannot read this model's shape (its positions are not 21-bit quantized, its render data is not
    /// resident, or the instance could not be read): <see cref="SilhouetteShape.Auto"/> draws the box,
    /// <see cref="SilhouetteShape.Mesh"/> nothing. Since 0.2.0-dev.32.13.</summary>
    NoMeshShape = 4,

    /// <summary>The row <see cref="Ui.World.MeshSilhouetteCapability"/> is off: <see cref="SilhouetteShape.Auto"/> draws
    /// the box, <see cref="SilhouetteShape.Mesh"/> nothing. Since 0.2.0-dev.32.13.</summary>
    MeshUnavailable = 5,

    /// <summary>Nothing was drawn this frame: the camera or the position is not known, the shape is behind the camera or
    /// off the screen, or the row <see cref="Ui.World.ThroughWallsCapability"/> is off. Since 0.2.0-dev.32.13.</summary>
    NotInView = 6,
}

/// <summary>Where an outline stands (<see cref="WorldOutline.State"/>; <see cref="WorldOutline.Reason"/> says why).
/// Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
public enum OutlineState
{
    /// <summary>Accepted, not shown now: <see cref="OutlineReason.Pending"/>, <see cref="OutlineReason.Outshone"/>,
    /// <see cref="OutlineReason.NoModel"/> or <see cref="OutlineReason.SwitchedOff"/>. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Waiting = 0,

    /// <summary>The entity's model shows this outline's colour. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Shown = 1,

    /// <summary>The game's own highlight (the building cursor's) or another tool's shows on the entity instead, for now.
    /// Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    GameHighlight = 2,

    /// <summary>Over for good; <see cref="WorldOutline.Reason"/> says why. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Ended = 3,
}

/// <summary>Why an outline waits or ended (<see cref="WorldOutline.Reason"/>). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
public enum OutlineReason
{
    /// <summary>Nothing to say: shown, or the game's highlight shows. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    None = 0,

    /// <summary>Waiting: not applied yet (it is at the next client step), or there is no client world now. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Pending = 1,

    /// <summary>Waiting: another outline on the entity wins (higher priority, or the same priority and newer). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Outshone = 2,

    /// <summary>Waiting: the entity has no model instance now (hidden, not streamed in, a voxel model or the terrain).
    /// Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    NoModel = 3,

    /// <summary>Waiting: the player turned mod outlines off (kiln.json <c>"ui": {"outlines": "off"}</c>). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    SwitchedOff = 4,

    /// <summary>Ended: disposed, or <see cref="Ui.World.ClearOutlines"/>. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Removed = 16,

    /// <summary>Ended: the entity is gone from the client world. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Despawned = 17,

    /// <summary>Ended: the client world ended (the player left the game or joined another). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    WorldEnded = 18,

    /// <summary>Ended: <see cref="OutlineOptions.Duration"/> ran out. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Expired = 19,

    /// <summary>Ended: the mod that asked for it unloaded. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    ModUnloaded = 20,

    /// <summary>Ended: Kiln's outline mechanism stopped (a hook or its stage failed; kiln.log says why). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    Failed = 21,
}

/// <summary>An outline on an entity's model in this player's game (<see cref="Ui.World.Outline"/>). Dispose it to take
/// the outline away. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
/// <remarks>Every member works on any thread. <see cref="State"/>, <see cref="Reason"/>, <see cref="Active"/> and
/// <see cref="ColorShared"/> ask kiln.render at each read.</remarks>
[ClientOnly]
public sealed class WorldOutline : IDisposable
{
    private readonly object _gate = new();
    private ulong _handle;
    private bool _ended;
    private OutlineReason _endReason;

    internal WorldOutline(ulong handle, EntityId entity, OutlineOptions options, ModContext? mod)
    {
        _handle = handle;
        Entity = entity;
        Options = options;
        Mod = mod;
        _shown = -1;
        _why = (int)(options.ThroughWalls ? SilhouetteReason.OutlineNotShown : SilhouetteReason.NotThroughWalls);
    }

    private int _shown, _why;  // the latest overlay frame's silhouette (ThroughWalls.Draw): -1 none, else a SilhouetteShape

    /// <summary>The render thread's verdict for this frame.</summary>
    internal void Drawn(SilhouetteShape? shape, SilhouetteReason why)
    {
        Volatile.Write(ref _shown, shape is { } s ? (int)s : -1);
        Volatile.Write(ref _why, (int)why);
    }

    /// <summary>The mod that asked (null: Kiln itself, a test).</summary>
    internal ModContext? Mod { get; }

    /// <summary>kiln.render's handle (0 once it ended here): the test kit's fake finds its record by it.</summary>
    internal ulong Handle
    {
        get { lock (_gate) return _handle; }
    }

    /// <summary>The outlined entity (in the client's world: the server's id of a replicated entity). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public EntityId Entity { get; }

    /// <summary>The options it was asked with. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public OutlineOptions Options { get; }

    /// <summary>Where it stands now (asked of kiln.render at each read); <see cref="OutlineState.Ended"/> after
    /// <see cref="Dispose"/>. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public OutlineState State => Read().State;

    /// <summary>Why it waits or ended (<see cref="OutlineReason.None"/> while shown). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public OutlineReason Reason => Read().Reason;

    /// <summary><see cref="State"/> is not <see cref="OutlineState.Ended"/>: it shows or may show later. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public bool Active => Read().State != OutlineState.Ended;

    /// <summary>More than two colours are in use at once, and this one shows with the nearest other colour (the game
    /// has two highlight groups for mods). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public bool ColorShared => Read().Merged;

    /// <summary>The through-walls silhouette drawn in the latest overlay frame: <see cref="SilhouetteShape.Mesh"/> or
    /// <see cref="SilhouetteShape.Box"/>, null when none was drawn (<see cref="SilhouetteReason"/> says why). Since 0.2.0-dev.32.13.</summary>
    [AnyThread]
    public SilhouetteShape? SilhouetteShown => Volatile.Read(ref _shown) is var v and >= 0 && !EndedHere ? (SilhouetteShape)v : null;

    /// <summary>Why the silhouette was not drawn as <see cref="OutlineOptions.Silhouette"/> asks in the latest overlay frame
    /// (<see cref="Kiln.SilhouetteReason.None"/>: it was). Since 0.2.0-dev.32.13.</summary>
    [AnyThread]
    public SilhouetteReason SilhouetteReason => EndedHere
        ? (Options.ThroughWalls ? SilhouetteReason.OutlineNotShown : SilhouetteReason.NotThroughWalls)
        : (SilhouetteReason)Volatile.Read(ref _why);

    private bool EndedHere
    {
        get { lock (_gate) return _ended; }
    }

    /// <summary>Takes the outline away (kiln.render gives the entity's highlight back at the next client step).
    /// Idempotent; never throws; a no-op after the outline ended or your mod unloaded. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    [AnyThread]
    public void Dispose() => WorldOutlines.Remove(this, OutlineReason.Removed);

    internal (OutlineState State, OutlineReason Reason, bool Merged) Read()
    {
        ulong h;
        lock (_gate)
        {
            if (_ended) return (OutlineState.Ended, _endReason, false);
            h = _handle;
        }
        var info = WorldOutlines.Info(h);
        if (info is not { } i)
        {
            // kiln.render does not know the handle (any more): forgotten after its owner's clear, or the table is gone
            WorldOutlines.Forget(this, Mod is { Alive: false } ? OutlineReason.ModUnloaded : OutlineReason.Removed);
            return (OutlineState.Ended, EndReason, false);
        }
        var state = (OutlineState)i.State;
        var reason = (OutlineReason)i.Reason;
        if (state == OutlineState.Ended) WorldOutlines.Forget(this, reason);  // ended there: nothing to remove later
        return (state, reason, i.Merged != 0);
    }

    private OutlineReason EndReason
    {
        get { lock (_gate) return _endReason; }
    }

    /// <summary>Ends it here: the handle is forgotten. Returns the handle when this call ended it, else 0.</summary>
    internal ulong End(OutlineReason reason)
    {
        lock (_gate)
        {
            if (_ended) return 0;
            _ended = true;
            _endReason = reason;
            var h = _handle;
            _handle = 0;
            return h;
        }
    }
}

public static partial class Ui
{
    /// <summary>The game's world as this player's client draws it: outlines on entities with the game's own highlight
    /// (<see cref="Outline"/>). Client only. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
    /// <remarks>Not <c>Kiln.World</c> (the server's and the client's entity worlds): inside <see cref="Ui"/>'s own code
    /// the simple name <c>World</c> means this class.</remarks>
    public static partial class World
    {
        /// <summary>The capability row of <see cref="Outline"/>: a sigdb feature of the game client (kiln.render's palette
        /// hooks); kiln.render lowers it when its hooks or its stage fail, Kiln.Ui when kiln.render has no outlines (an
        /// older kiln-core). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
        public const string OutlineCapability = "ui.world_outline";

        /// <summary>The capability row of <see cref="OutlineOptions.ThroughWalls"/>: <see cref="OutlineCapability"/> on,
        /// kiln.render v3 (the entity's position for the silhouette), the camera (<c>render.camera</c>) and Kiln's overlay
        /// drawing. Since 0.2.0-dev.30.5 (mod API 0.2.14).</summary>
        public const string ThroughWallsCapability = "ui.world_outline.through_walls";

        /// <summary>The capability row of <see cref="SilhouetteShape.Mesh"/> silhouettes (and of <see cref="SilhouetteShape.Auto"/>'s
        /// model shape): a sigdb feature of the game client (where a render instance keeps its model and pose); Kiln.Ui
        /// lowers it when <see cref="ThroughWallsCapability"/> is off, kiln.render has no shapes (older than
        /// 0.2.0-dev.32.13) or kiln.types lacks the model's layout. Since 0.2.0-dev.32.13.</summary>
        public const string MeshSilhouetteCapability = "ui.world_outline.mesh";

        /// <summary>Kiln draws through-walls silhouettes in the model's shape in this process: the row
        /// <see cref="MeshSilhouetteCapability"/> is on. Asking for <see cref="SilhouetteShape.Mesh"/> while it is off throws
        /// <see cref="KilnUnavailableException"/> with the row's reason; <see cref="SilhouetteShape.Auto"/> draws the box then.
        /// Since 0.2.0-dev.32.13.</summary>
        [AnyThread]
        public static bool MeshSilhouettesAvailable => Capabilities.Is(MeshSilhouetteCapability);

        /// <summary>Kiln draws through-walls silhouettes in this process: the row <see cref="ThroughWallsCapability"/> is on.
        /// Asking for <see cref="OutlineOptions.ThroughWalls"/> while it is off throws <see cref="KilnUnavailableException"/>
        /// with the row's reason. Existing requests draw no silhouette while it is off.
        /// Since 0.2.0-dev.30.5 (mod API 0.2.14).</summary>
        [AnyThread]
        public static bool ThroughWallsAvailable => Capabilities.Is(ThroughWallsCapability);

        /// <summary>The colour of an outline whose options name none: gold, (255, 196, 64). Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
        public static Color DefaultOutlineColor { get; } = new(255, 196, 64);

        /// <summary>Outlines work in this process: the row <see cref="OutlineCapability"/> is on and kiln.render has its
        /// outline functions (v2). False on a dedicated server and offline. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
        [AnyThread]
        public static bool OutlinesAvailable => Capabilities.Is(OutlineCapability) && RenderNative.HasOutlines;

        /// <summary>Outlines <paramref name="entity"/>'s model with the game's own highlight, in this player's game, until
        /// you dispose the handle, your mod unloads, <see cref="OutlineOptions.Duration"/> runs out, the entity despawns
        /// or the client world ends. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
        /// <remarks>
        /// <para>The entity is one of the client world's (a replicated entity has the server's id): props, chests,
        /// stations, NPCs, creatures, dropped items, anything drawn with a model. Voxel models and the terrain cannot be
        /// outlined (they wait with <see cref="OutlineReason.NoModel"/>). The highlight is drawn with the model, so what
        /// stands in front of it hides it. <see cref="OutlineOptions.ThroughWalls"/> adds Kiln's own screen-space silhouette.</para>
        /// <para>Two colours (colour and pulse) show at once; a third shares the nearest one's (<see cref="WorldOutline.ColorShared"/>).
        /// On one entity the highest <see cref="OutlineOptions.Priority"/> wins, then the newest. The game's own highlight
        /// (the building cursor's) wins over mods unless the player's kiln.json says <c>"ui": {"outlines": "mods-first"}</c>;
        /// <c>"off"</c> keeps every mod outline waiting. Another tool's highlight (Greeneye's Quick Deposit and Find) always
        /// shows instead. It shows from the next client step.</para>
        /// </remarks>
        /// <param name="entity">The entity to outline (not <see cref="EntityId.None"/>).</param>
        /// <param name="options">Colour, pulse, priority and duration; null = gold, steady, priority 0, until disposed.</param>
        /// <returns>The outline's handle: its <see cref="WorldOutline.State"/>, and <see cref="WorldOutline.Dispose"/>.</returns>
        /// <exception cref="ArgumentException">Entity 0, a colour with alpha 0, or a <see cref="OutlineOptions.Silhouette"/>
        /// that is not a <see cref="SilhouetteShape"/>.</exception>
        /// <exception cref="KilnUnavailableException">The row <see cref="OutlineCapability"/> is off (a dedicated server,
        /// a game build where the highlight was not found, an older kiln-core, offline), or <see cref="OutlineOptions.ThroughWalls"/>
        /// was asked for while <see cref="ThroughWallsCapability"/> is off, or <see cref="SilhouetteShape.Mesh"/> while
        /// <see cref="MeshSilhouetteCapability"/> is off (the exception names that row and its reason).</exception>
        /// <exception cref="InvalidOperationException">Your mod holds 1024 outlines already, or it is unloading.</exception>
        [ClientOnly, AnyThread, RequiresCapability(OutlineCapability)]
        public static WorldOutline Outline(EntityId entity, OutlineOptions? options = null) => WorldOutlines.Add(entity, options);

        /// <summary>Takes every outline of your mod away (their handles end with <see cref="OutlineReason.Removed"/>).
        /// Never throws. Since 0.2.0-dev.30.3 (mod API 0.2.13).</summary>
        [ClientOnly, AnyThread]
        public static void ClearOutlines() => WorldOutlines.ClearOf(UiModCalls.Caller, OutlineReason.Removed);
    }
}

/// <summary>Ui.World's outlines on kiln.render v2: the live handles per mod, and their end with the mod.</summary>
internal static unsafe class WorldOutlines
{
    private static readonly ConcurrentDictionary<WorldOutline, byte> Live = new(ReferenceEqualityComparer.Instance);
    private static readonly HashSet<ModContext> Watched = new(ReferenceEqualityComparer.Instance);

    internal static WorldOutline Add(EntityId entity, OutlineOptions? options)
    {
        options ??= new OutlineOptions();
        if (entity.Value == 0) throw new ArgumentException("an entity is needed (not 0)", nameof(entity));
        if (options.Color.A == 0) throw new ArgumentException("the outline's colour has alpha 0 (it would never show)", nameof(options));
        UiValueBridge.RequireCapability(Ui.World.OutlineCapability);
        if (options.ThroughWalls) UiValueBridge.RequireCapability(Ui.World.ThroughWallsCapability);
        if (options.ThroughWalls && options.Silhouette == SilhouetteShape.Mesh)
            UiValueBridge.RequireCapability(Ui.World.MeshSilhouetteCapability);
        if (!Enum.IsDefined(options.Silhouette))
            throw new ArgumentException($"the silhouette shape {(int)options.Silhouette} is not a SilhouetteShape", nameof(options));
        var t = RenderNative.T2;
        if (t == null)
            throw new KilnUnavailableException(Ui.World.OutlineCapability, RenderNative.Available
                ? "kiln.render has no outlines (v1: an older kiln-core)"
                : Capabilities.Why(RenderNative.Service));
        var mod = UiModCalls.Caller;
        UiModCalls.RequireAlive(mod);
        RenderNative.Outline o = new()
        {
            Size = (uint)sizeof(RenderNative.Outline), Rgba = options.Color.Rgba, Priority = options.Priority,
            Flags = (options.Pulse ? RenderNative.OutlinePulse : 0) |
                    (options.ThroughWalls ? RenderNative.OutlineThroughWalls : 0) |
                    // a Box silhouette uses no model shape: kiln.render (v9, 0.2.0-dev.32.28) then does not read the model for it.
                    // An older kiln-core refuses the flag, so it is sent only where the table says it is known.
                    (options.ThroughWalls && options.Silhouette == SilhouetteShape.Box && RenderNative.HasOutlineNoShapes
                        ? RenderNative.OutlineNoShapes : 0),
            DurationMs = options.DurationMs,
        };
        ulong h = 0;
        var rc = t->AddOutline(UiValueBridge.OwnerOf(mod), entity.Value, &o, &h);
        if (rc != UiValuesNative.Ok || h == 0)
            throw rc switch
            {
                UiValuesNative.Unavailable => new KilnUnavailableException(Ui.World.OutlineCapability, Detail() is { Length: > 0 } d
                    ? $"kiln.render cannot outline now: {d}"
                    : "kiln.render cannot outline now (see kiln.log)"),
                UiValuesNative.InvalidArgument => new ArgumentException($"kiln.render refused the outline of entity {entity.Value}"),
                UiValuesNative.BufferTooSmall => new InvalidOperationException(
                    "this mod holds 1024 outlines already: dispose the ones it no longer needs (or Ui.World.ClearOutlines)"),
                UiValuesNative.Revoked => new InvalidOperationException("the mod is unloading"),
                _ => new InvalidOperationException($"kiln.render refused the outline ({rc})"),
            };
        var outline = new WorldOutline(h, entity, options, mod);
        Live[outline] = 0;
        if (options.ThroughWalls) ThroughWalls.Started();
        Watch(mod);
        if (mod is { Alive: false }) Remove(outline, OutlineReason.ModUnloaded);  // it unloaded in between
        return outline;
    }

    private static string Detail() => RenderNative.ReadOutlineStatus() is { } s ? RenderNative.DetailOf(s) : "";

    internal static RenderNative.OutlineInfo? Info(ulong handle)
    {
        var t = RenderNative.T2;
        if (t == null || handle == 0) return null;
        RenderNative.OutlineInfo i = default;
        i.Size = (uint)sizeof(RenderNative.OutlineInfo);
        return t->GetOutlineInfo(handle, &i) == UiValuesNative.Ok ? i : null;
    }

    /// <summary>Ends <paramref name="outline"/> here and asks kiln.render to remove it. Never throws.</summary>
    internal static void Remove(WorldOutline outline, OutlineReason reason)
    {
        try
        {
            var h = outline.Handle;
            // it may have ended there already (despawned, expired): keep that reason
            if (h != 0 && Info(h) is { State: RenderNative.OutlineEnded } i) reason = (OutlineReason)i.Reason;
            h = outline.End(reason);
            Live.TryRemove(outline, out _);
            var t = RenderNative.T2;
            if (h != 0 && t != null) t->RemoveOutline(h);
            ThroughWalls.StopIfIdle();
        }
        catch (Exception e)
        {
            try { UiEngine.Log(LogLevel.Warn, $"ui.world: outline remove: {e.Message}"); }
            catch { /* nothing left to say */ }
        }
    }

    /// <summary>An outline that ended in kiln.render (or that it forgot): ended here, nothing to remove.</summary>
    /// <summary>The live outlines with <see cref="OutlineOptions.ThroughWalls"/> (0.2.0-dev.30.5), for Kiln's silhouettes.</summary>
    internal static List<WorldOutline> LiveThroughWalls()
    {
        var list = new List<WorldOutline>();
        foreach (var o in Live.Keys)
            if (o.Options.ThroughWalls) list.Add(o);
        return list;
    }

    internal static void Forget(WorldOutline outline, OutlineReason reason)
    {
        if (reason == OutlineReason.WorldEnded) MeshShapes.Clear();
        outline.End(reason);
        Live.TryRemove(outline, out _);
        ThroughWalls.StopIfIdle();
    }

    /// <summary>Ends every outline of <paramref name="mod"/> here and clears its owner in kiln.render. Never throws.</summary>
    internal static void ClearOf(ModContext? mod, OutlineReason reason)
    {
        try
        {
            var t = RenderNative.T2;
            foreach (var o in Live.Keys)
            {
                if (!ReferenceEquals(o.Mod, mod)) continue;
                var h = o.End(reason);
                Live.TryRemove(o, out _);
                if (h != 0 && t != null) t->RemoveOutline(h);  // also where the owner is shared (a mod without its own)
            }
            // the owner's clear also ends what this process does not hold (and forgets its ended requests)
            if (t != null && (mod is null || mod.Owner != 0)) t->ClearOutlines(UiValueBridge.OwnerOf(mod));
            ThroughWalls.StopIfIdle();
        }
        catch (Exception e)
        {
            try { UiEngine.Log(LogLevel.Warn, $"ui.world: clear outlines: {e.Message}"); }
            catch { /* nothing left to say */ }
        }
    }

    private static void Watch(ModContext? mod)
    {
        if (mod is null) return;
        lock (Watched)
            if (!Watched.Add(mod)) return;
        mod.Retiring += () =>
        {
            ClearOf(mod, OutlineReason.ModUnloaded);
            lock (Watched) Watched.Remove(mod);
        };
    }

    /// <summary>Outlines held now (tests).</summary>
    internal static int LiveCount => Live.Count;

    internal static void ResetForTests()
    {
        Live.Clear();
        ThroughWalls.StopIfIdle();
        lock (Watched) Watched.Clear();
    }
}
