// SPDX-License-Identifier: MIT
// Map layers (kiln#184): a mod's own drawing inside the game's world map, over the terrain and under the marker icons,
// under the explored-map fog (the default) or over it. Kiln calls the layer's draw handler each map frame with the view;
// the handler says which tiles go where (DrawTile, world metres); the pixels come from Supply on any thread. Wraps
// kiln.map v4 (native/core/abi/services/kiln_map.h; MapLayersNative). The public contract is docs/kiln/services/map.md
// "Map layers".
using System.Runtime.CompilerServices;

namespace Kiln;

public static partial class Map
{
    /// <summary>Map layers draw on this client and game version (capability <c>map.layers</c>). False on a dedicated
    /// server, with a kiln-core older than kiln.map v4, while map layers are still starting (before the first map frame
    /// of a world) and where this game build's map is not measured. <see cref="LayersUnavailableReason"/> says why. Since
    /// 0.2.0-dev.32.25.</summary>
    [AnyThread]
    public static bool LayersAvailable => MapLayersRuntime.Available(out _);

    /// <summary>Why <see cref="LayersAvailable"/> is false, in plain words; "" when it is true. Since
    /// 0.2.0-dev.32.25.</summary>
    [AnyThread]
    public static string LayersUnavailableReason => MapLayersRuntime.Available(out var why) ? "" : why;

    /// <summary>Adds a layer owned by the calling mod: Kiln calls <paramref name="draw"/> each frame the map shows it. The
    /// layer exists while the map is closed, before a world is loaded and while map layers are still starting; it starts
    /// drawing on its own once they work, so add it at load. Where map layers can never draw here (a dedicated server, an
    /// older kiln-core) it is still made and never draws (<see cref="LayersAvailable"/>). Removed when the mod unloads or
    /// with <see cref="MapLayer.Dispose"/>. Since 0.2.0-dev.32.25.</summary>
    /// <param name="options">Its display name (required), fog placement, sort order, visibility and opacity.</param>
    /// <param name="draw">Its draw handler (the game's main thread, in its UI frame, while the map shows the layer).</param>
    /// <exception cref="ArgumentNullException"><paramref name="options"/> or <paramref name="draw"/> is null.</exception>
    /// <exception cref="ArgumentException">An empty <see cref="MapLayerOptions.DisplayName"/>, an opacity that is not a
    /// number, or an unknown <see cref="MapLayerOptions.Fog"/>.</exception>
    [AnyThread]
    public static MapLayer AddLayer(MapLayerOptions options, MapLayerDrawHandler draw) => MapLayersRuntime.Add(options, draw);
}

/// <summary>Where a map layer draws against the explored-map fog. Since 0.2.0-dev.32.25.</summary>
public enum MapFogPlacement
{
    /// <summary>Over the terrain and under the fog (the default): a road that crosses into unexplored land fades under the
    /// fog there.</summary>
    BelowFog = 0,

    /// <summary>Over the fog too (still under the marker icons): for example a planned route through unexplored
    /// land.</summary>
    AboveFog = 1,
}

/// <summary>How a new map layer looks (<see cref="Map.AddLayer"/>). Every value can be changed later on the
/// <see cref="MapLayer"/>. Since 0.2.0-dev.32.25.</summary>
/// <param name="DisplayName">The layer's name for players, e.g. "Roads": shown wherever a mod or Kiln lists layers.
/// Never null or empty.</param>
public sealed record MapLayerOptions(string DisplayName)
{
    /// <summary>Under the explored-map fog (the default) or over it.</summary>
    public MapFogPlacement Fog { get; init; } = MapFogPlacement.BelowFog;

    /// <summary>Within one fog placement, a lower number draws first (under higher numbers); equal numbers draw the older
    /// layer first.</summary>
    public int SortOrder { get; init; }

    /// <summary>On (the default) or off: an off layer is not drawn and its handler is not called; its tiles stay.</summary>
    public bool Visible { get; init; } = true;

    /// <summary>0 (invisible) to 1 (the default: the pixels' own alpha): multiplies every pixel's alpha. Clamped to
    /// 0..1.</summary>
    public float Opacity { get; init; } = 1f;
}

/// <summary>A map layer's draw handler: on the game's main thread, in its UI frame, each time the map draws while it shows
/// the layer (the map can draw more than once a frame). Keep it short: no waiting, no file or network work. The frame
/// object is valid only during the call. An exception is logged under the mod and skips the layer for that call; after
/// three in a row the layer stops drawing until the next world. Since 0.2.0-dev.32.25.</summary>
/// <param name="frame">This frame: the view, the visible part of the world, the tile generation and
/// <see cref="MapLayerFrame.DrawTile"/>.</param>
[ClientMainThread]
public delegate void MapLayerDrawHandler(MapLayerFrame frame);

/// <summary>What a layer's draw handler gets: the map's view in this frame and <see cref="DrawTile"/>. Valid only during
/// the handler's call: <see cref="DrawTile"/> throws after it, and Kiln reuses the object for the layer's next call.
/// Since 0.2.0-dev.32.25.</summary>
public sealed class MapLayerFrame
{
    private MapView? _view;

    internal MapLayerFrame(MapLayer layer) => Layer = layer;

    /// <summary>The layer being drawn.</summary>
    public MapLayer Layer { get; }

    /// <summary>The map's view in this frame (the same type as <see cref="Map.View"/>).</summary>
    public MapView View => _view ??= MapLayersRuntime.ViewOf(this);

    /// <summary>The part of the world the visible map shows now, in metres.</summary>
    public MapWorldBounds VisibleWorld { get; internal set; }

    /// <summary>Screen pixels per world metre now (0 when not known): for choosing a level of detail.</summary>
    public double PixelsPerMetre { get; internal set; }

    /// <summary>The in-game menu's map tab, not the M map.</summary>
    public bool InMenuTab { get; internal set; }

    /// <summary>The layer's tile generation now (from 1): pass it to <see cref="MapLayer.Supply"/> with the pixels painted
    /// for this frame. <see cref="MapLayer.ClearLayer"/>, a world change and a renderer change start the next generation
    /// (the last two drop every layer's tiles): a Supply for an older one is refused (<see cref="MapSupplyReason.Stale"/>),
    /// so pixels painted for the last world never show in this one.</summary>
    public ulong Generation { get; internal set; }

    /// <summary>Draws the tile <paramref name="key"/> over <paramref name="bounds"/> this frame: Kiln projects it onto the
    /// map, cuts it at the edge of the visible map and crops the picture to match. <see cref="MapTileResult.Drawn"/>: the
    /// tile is ready and was drawn (nothing shows where it lies outside the visible map).
    /// <see cref="MapTileResult.Pending"/>: supplied, still uploading; it shows by itself once ready.
    /// <see cref="MapTileResult.Missing"/>: Kiln holds nothing for the key (never supplied, released, evicted, an upload
    /// that failed, dropped at a world change): supply it (usually from a worker thread) and keep drawing it.</summary>
    /// <param name="key">The tile's key (not 0): the mod's number for one version of some pixels.</param>
    /// <param name="bounds">Where it goes, in world metres (finite, not empty).</param>
    /// <exception cref="InvalidOperationException">Outside the draw handler's call, or another thread.</exception>
    /// <exception cref="ArgumentException">Key 0, or bounds that are empty or not finite.</exception>
    [ClientMainThread]
    public MapTileResult DrawTile(ulong key, MapWorldBounds bounds) => MapLayersRuntime.DrawTile(this, key, bounds);

    internal ulong FrameNumber { get; set; }
    internal MapNative.View NativeView;  // a copy of the frame's view (the native one lives only during the call)

    internal void Reset() => _view = null;

    /// <summary>The layer's name and the frame.</summary>
    public override string ToString() => $"{Layer.DisplayName} (frame {FrameNumber}, generation {Generation})";
}

/// <summary>What <see cref="MapLayerFrame.DrawTile"/> did with a tile. Since 0.2.0-dev.32.25.</summary>
public enum MapTileResult
{
    /// <summary>Ready and drawn this frame.</summary>
    Drawn = 1,

    /// <summary>Supplied and still uploading: nothing drawn this frame; it shows by itself once ready.</summary>
    Pending = 2,

    /// <summary>Kiln holds nothing for the key: supply it.</summary>
    Missing = 3,
}

/// <summary>An axis-aligned rectangle of the world in metres: x grows east, z grows north (the numbers of
/// <see cref="WorldPosition"/> and <see cref="MapView"/>). Since 0.2.0-dev.32.25.</summary>
/// <param name="MinX">The west edge.</param>
/// <param name="MinZ">The south edge.</param>
/// <param name="MaxX">The east edge.</param>
/// <param name="MaxZ">The north edge.</param>
public readonly record struct MapWorldBounds(double MinX, double MinZ, double MaxX, double MaxZ)
{
    /// <summary>East to west, metres.</summary>
    public double Width => MaxX - MinX;

    /// <summary>North to south, metres.</summary>
    public double Depth => MaxZ - MinZ;

    /// <summary>All four edges are finite and the rectangle has an area.</summary>
    public bool IsValid => double.IsFinite(MinX) && double.IsFinite(MinZ) && double.IsFinite(MaxX) && double.IsFinite(MaxZ) &&
                           MaxX > MinX && MaxZ > MinZ;

    /// <summary>The two rectangles overlap (edges that only touch do not).</summary>
    public bool Intersects(MapWorldBounds other) =>
        MinX < other.MaxX && other.MinX < MaxX && MinZ < other.MaxZ && other.MinZ < MaxZ;
}

/// <summary>A mod's layer on the game's world map (<see cref="Map.AddLayer"/>). Every member works on any thread. Since
/// 0.2.0-dev.32.25.</summary>
/// <remarks>
/// <para>Keys are immutable: a key names one version of some pixels. Supplying a key the layer already holds (pending or
/// ready) is accepted and copies nothing; new pixels take a new key (or <see cref="ReleaseTile"/> the old one
/// first).</para>
/// <para>Tiles go when the player leaves the world (the next generation starts), when the mod releases or clears them, and
/// when the game runs out of GPU room (evicted: <see cref="MapTileResult.Missing"/> again).</para>
/// </remarks>
public sealed class MapLayer : IDisposable
{
    internal readonly object Gate = new();
    private string _name;
    private MapFogPlacement _fog;
    private int _sort;
    private bool _visible;
    private float _opacity;
    private volatile bool _disposed;

    internal MapLayer(ModContext? mod, string name, MapFogPlacement fog, int sortOrder, bool visible, float opacity,
        MapLayerDrawHandler draw)
    {
        Mod = mod;
        _name = name;
        _fog = fog;
        _sort = sortOrder;
        _visible = visible;
        _opacity = opacity;
        Draw = draw;
        Frame = new MapLayerFrame(this);
        CallDraw = () => Draw(Frame);
    }

    internal ModContext? Mod { get; }
    internal MapLayerDrawHandler Draw { get; }
    internal MapLayerFrame Frame { get; }
    internal Action CallDraw { get; }     // the handler with the frame (no allocation per call)
    internal long Id { get; set; }        // the native user value (MapLayersRuntime's table), 0 when never made natively
    internal ulong Handle { get; set; }   // kiln.map's handle, 0 when there is none (any more)
    internal int Faults { get; set; }     // exceptions in a row (main thread only)
    internal bool Off { get; set; }          // stopped drawing after repeated exceptions (main thread only) ...
    internal ulong OffSession { get; set; }  // ... until the client session is another than this one

    /// <summary>The layer's name for players. Never null or empty.</summary>
    /// <exception cref="ArgumentException">Set to null, empty or white space.</exception>
    public string DisplayName
    {
        get => _name;
        set => Change(() => _name = MapLayersRuntime.CheckName(value, nameof(value)));
    }

    /// <summary>Under the explored-map fog or over it.</summary>
    /// <exception cref="ArgumentException">Set to a value that is not a <see cref="MapFogPlacement"/>.</exception>
    public MapFogPlacement Fog
    {
        get => _fog;
        set => Change(() => _fog = MapLayersRuntime.CheckFog(value, nameof(value)));
    }

    /// <summary>Lower draws under higher, within one fog placement.</summary>
    public int SortOrder
    {
        get => _sort;
        set => Change(() => _sort = value);
    }

    /// <summary>On or off: an off layer is not drawn and its handler is not called; its tiles stay.</summary>
    public bool Visible
    {
        get => _visible;
        set => Change(() => _visible = value);
    }

    /// <summary>0 (invisible) to 1 (the pixels' own alpha); clamped to 0..1.</summary>
    /// <exception cref="ArgumentException">Set to a value that is not a number.</exception>
    public float Opacity
    {
        get => _opacity;
        set => Change(() => _opacity = MapLayersRuntime.CheckOpacity(value, nameof(value)));
    }

    /// <summary>The layer is gone: disposed, or its mod unloaded. Its handler is never called again and every call on it
    /// does nothing (Supply: <see cref="MapSupplyReason.LayerRemoved"/>).</summary>
    public bool IsDisposed => _disposed;

    /// <summary>Copies the pixels of <paramref name="key"/> (the span may be reused at once) and queues them for upload.
    /// 8-bit RGBA with straight alpha; row 0 is the tile's north edge, column 0 its west edge. The span must hold
    /// <c>(height - 1) * stride + width * 4</c> bytes (stride 0: <c>width * 4</c>). Nothing is read when the answer is
    /// a refusal of the call itself (stale generation, key, size, stride, a short span).</summary>
    /// <param name="generation">The <see cref="MapLayerFrame.Generation"/> of the frame the pixels were painted for.</param>
    /// <param name="key">The tile's key (not 0).</param>
    /// <param name="width">Pixels across (at least 1; up to what the game's GPU takes: 4096 at least).</param>
    /// <param name="height">Pixels down (at least 1).</param>
    /// <param name="rgba8">The pixels.</param>
    /// <param name="stride">Bytes from one row to the next; 0 = packed rows (<c>width * 4</c>).</param>
    /// <returns>Accepted, Deferred (supply again later) or Refused, with the reason: see <see cref="MapSupplyReason"/>.</returns>
    [AnyThread]
    public MapSupplyResult Supply(ulong generation, ulong key, int width, int height, ReadOnlySpan<byte> rgba8, int stride = 0) =>
        MapLayersRuntime.Supply(this, generation, key, width, height, rgba8, stride);

    /// <summary>Forgets one key: <see cref="MapLayerFrame.DrawTile"/> says Missing from now on; Kiln recycles the GPU image
    /// once the GPU is done with it. Unknown keys are fine.</summary>
    [AnyThread]
    public void ReleaseTile(ulong key) => MapLayersRuntime.ReleaseTile(this, key);

    /// <summary>Forgets every key of the layer and starts its next tile generation: Supply calls made with an older
    /// generation are refused (<see cref="MapSupplyReason.Stale"/>).</summary>
    [AnyThread]
    public void ClearLayer() => MapLayersRuntime.Clear(this);

    /// <summary>The layer's tiles now (all zero once disposed, or where map layers do not draw).</summary>
    [AnyThread]
    public MapLayerStats Stats => MapLayersRuntime.StatsOf(this);

    /// <summary>Removes the layer. Never waits: once it returns no new call of the draw handler starts (a call running on
    /// the game's main thread then, also the handler disposing its own layer, finishes first). Its GPU images are freed
    /// once the GPU is done with them. Calling it again does nothing.</summary>
    [AnyThread]
    public void Dispose() => MapLayersRuntime.Dispose(this);

    /// <summary>The display name.</summary>
    public override string ToString() => _name;

    internal bool MarkGone()
    {
        lock (Gate)
        {
            if (_disposed) return false;
            _disposed = true;
            return true;
        }
    }

    // the release callback ran (the layer's last draw call returned): no lock, it may run while another thread holds Gate
    internal void Released()
    {
        _disposed = true;
        Handle = 0;
    }

    private void Change(Action set, [CallerMemberName] string what = "")
    {
        lock (Gate)
        {
            set();
            if (!_disposed) MapLayersRuntime.Update(this, what);
        }
    }
}

/// <summary>What <see cref="MapLayer.Supply"/> did. Since 0.2.0-dev.32.25.</summary>
public enum MapSupplyStatus
{
    /// <summary>Copied and queued (or the layer holds the key already: nothing copied). DrawTile says Pending until it is on
    /// the GPU, then Drawn. An upload that fails later reads as Missing again.</summary>
    Accepted = 1,

    /// <summary>Not now: supply again later (DrawTile keeps saying Missing, so the usual "Missing, paint, Supply" loop
    /// retries by itself).</summary>
    Deferred = 2,

    /// <summary>The call can never work as given (or the layer is gone).</summary>
    Refused = 3,
}

/// <summary>Why <see cref="MapLayer.Supply"/> deferred or refused. Since 0.2.0-dev.32.25.</summary>
public enum MapSupplyReason
{
    /// <summary>Accepted.</summary>
    None = 0,

    /// <summary>Refused: width or height below 1, or a row longer than 4 GiB.</summary>
    BadSize = 1,

    /// <summary>Refused: a stride below <c>width * 4</c> (or negative).</summary>
    BadStride = 2,

    /// <summary>Refused: bigger than the game's GPU or upload memory takes.</summary>
    TooLarge = 3,

    /// <summary>Deferred: no client world, the game's renderer is not ready, or map layers are still starting.</summary>
    NotReady = 4,

    /// <summary>Deferred: the game is out of GPU or image room and nothing could be evicted, Kiln could not hold the
    /// copy, or the pixels waiting for upload are over Kiln's budget where Kiln does not tell that apart
    /// (<see cref="Busy"/>); supply again later.</summary>
    OutOfMemory = 5,

    /// <summary>Refused: the layer was disposed or its mod is unloading.</summary>
    LayerRemoved = 6,

    /// <summary>Refused: key 0.</summary>
    BadKey = 7,

    /// <summary>Refused: the generation is not the layer's now (<see cref="MapLayer.ClearLayer"/>, a world change or a
    /// renderer change came since the frame it was painted for). Paint it again when DrawTile asks.</summary>
    Stale = 8,

    /// <summary>Refused: the span holds fewer bytes than the size and stride need.</summary>
    ShortBuffer = 9,

    /// <summary>Deferred: the pixels waiting for upload (every layer's) are over Kiln's budget; supply again later. Kiln's
    /// native images of 0.2.0-dev.32.25 answer this as <see cref="OutOfMemory"/>.</summary>
    Busy = 10,
}

/// <summary><see cref="MapLayer.Supply"/>'s answer. Since 0.2.0-dev.32.25.</summary>
/// <param name="Status">Accepted, Deferred or Refused.</param>
/// <param name="Reason">Why it was deferred or refused (<see cref="MapSupplyReason.None"/> when accepted).</param>
public readonly record struct MapSupplyResult(MapSupplyStatus Status, MapSupplyReason Reason)
{
    /// <summary><see cref="Status"/> is <see cref="MapSupplyStatus.Accepted"/>.</summary>
    public bool Accepted => Status == MapSupplyStatus.Accepted;
}

/// <summary>A layer's tiles (<see cref="MapLayer.Stats"/>). Since 0.2.0-dev.32.25.</summary>
/// <param name="Tiles">Tiles held (ready or pending).</param>
/// <param name="Pending">Tiles waiting for upload.</param>
/// <param name="GpuBytes">GPU bytes the tiles hold.</param>
/// <param name="Uploaded">Tiles uploaded so far.</param>
/// <param name="Evicted">Tiles evicted so far.</param>
public sealed record MapLayerStats(int Tiles, int Pending, long GpuBytes, long Uploaded, long Evicted);
