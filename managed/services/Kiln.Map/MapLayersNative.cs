// SPDX-License-Identifier: MIT
// Map layers' interop (kiln#184): the mirrors of kiln.map v4's structs (native/core/abi/services/kiln_map.h; the slots are
// MapNative.Table's tail, offsets 96..152), and the runtime behind Map.AddLayer / MapLayer. Every managed layer is made
// with the same two UnmanagedCallersOnly functions (OnDraw, OnRelease) and its id as `user`: one dispatcher, a table of
// live layers, the reusable frame object per layer. kiln.map's teardown rules (layer_destroy never blocks; release(user)
// runs once after the last draw callback) free the id; a mod's unload disposes its layers (the core also drops them
// with the mod's owner). Testable: MapLayersNative.TableOverride (a fake kiln.map v4), MapRuntime.IsClientOverride,
// MapControl.MainThreadOverride.
using System.Collections.Concurrent;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class MapLayersNative
{
    public const uint BelowFog = 0, AboveFog = 1;
    public const uint Hidden = 1;
    public const uint ScreenMenuTab = 2;
    public const int NameBytes = 128;

    /// <summary>KILN_MAP_V4_SIZE: the table with the layer slots.</summary>
    public static readonly int V4Size = sizeof(ServiceHeader) + 19 * sizeof(nint);

    [StructLayout(LayoutKind.Sequential)]
    public struct Desc
    {
        public uint Size, Fog;
        public NativeStr DisplayName;
        public int SortOrder;
        public float Transparency;
        public uint Flags, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Bounds
    {
        public double MinX, MinZ, MaxX, MaxZ;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Frame
    {
        public uint Size, Screen;
        public ulong Layer;
        public MapNative.View* View;
        public ulong FrameNumber;
        public Bounds Visible;
        public double PixelsPerMetre;
        public ulong Generation;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Info
    {
        public uint Size, Available, Fog, Flags;
        public int SortOrder;
        public float Transparency;
        public uint Tiles, Pending;
        public ulong GpuBytes, Uploaded, Evicted;
        public fixed byte DisplayName[NameBytes];
        public fixed byte Reason[MapNative.ReasonBytes];
    }

    /// <summary>Tests: a fake kiln.map v4 table instead of the core's.</summary>
    internal static MapNative.Table* TableOverride;

    /// <summary>kiln.map's table when it has v4 (the layer slots), else null.</summary>
    public static MapNative.Table* T4
    {
        get
        {
            var t = TableOverride != null ? TableOverride : MapNative.T;
            return t != null && t->Header.Version >= 4 && t->Header.Size >= V4Size && t->LayerCreate != null &&
                   t->LayerUpdate != null && t->LayerDestroy != null && t->LayerDrawTile != null && t->LayerSupply != null &&
                   t->LayerReleaseTile != null && t->LayerClear != null && t->LayerInfo != null
                ? t : null;
        }
    }
}

internal static unsafe class MapLayersRuntime
{
    /// <summary>Exceptions in a row after which a layer stops drawing until the next client session.</summary>
    internal const int FaultLimit = 3;

    private static readonly ConcurrentDictionary<long, MapLayer> Live = new();
    private static readonly Dictionary<ModContext, List<MapLayer>> ByMod = new();
    private static readonly object Lock = new();
    private static long _nextId;
    private static ulong _own;

    // ---- availability ----

    internal static bool Available(out string why)
    {
        if (!IsClient())
        {
            why = "map layers are a game client's (this is a dedicated server)";
            return false;
        }
        var t = MapLayersNative.T4;
        if (t == null)
        {
            why = MapNative.T == null && MapLayersNative.TableOverride == null
                ? "kiln.map is not here (no kiln-core)"
                : "this kiln-core's kiln.map is older than v4 (map layers need Kiln 0.2.0-dev.32.25 or later)";
            return false;
        }
        MapLayersNative.Info i = default;
        i.Size = (uint)sizeof(MapLayersNative.Info);
        var rc = t->LayerInfo(0, &i);
        if (rc != MapNative.Ok)
        {
            why = $"kiln.map's map layers answered {rc}";
            return false;
        }
        why = i.Available != 0 ? "" : MapNative.TextOf(i.Reason, MapNative.ReasonBytes) is { Length: > 0 } r ? r : "map layers are off";
        return i.Available != 0;
    }

    // ---- checks (AddLayer and the setters) ----

    internal static string CheckName(string? name, string param)
    {
        if (string.IsNullOrWhiteSpace(name)) throw new ArgumentException("a map layer needs a display name (not empty)", param);
        return name;
    }

    internal static MapFogPlacement CheckFog(MapFogPlacement fog, string param) =>
        fog is MapFogPlacement.BelowFog or MapFogPlacement.AboveFog
            ? fog
            : throw new ArgumentException($"{(int)fog} is not a MapFogPlacement", param);

    internal static float CheckOpacity(float opacity, string param) =>
        float.IsNaN(opacity) ? throw new ArgumentException("the opacity is not a number", param) : Math.Clamp(opacity, 0f, 1f);

    // ---- making and ending ----

    internal static MapLayer Add(MapLayerOptions options, MapLayerDrawHandler draw)
    {
        ArgumentNullException.ThrowIfNull(options);
        ArgumentNullException.ThrowIfNull(draw);
        var name = CheckName(options.DisplayName, nameof(options));
        var fog = CheckFog(options.Fog, nameof(options));
        var opacity = CheckOpacity(options.Opacity, nameof(options));
        var mod = ModContext.CurrentMod;
        var layer = new MapLayer(mod, name, fog, options.SortOrder, options.Visible, opacity, draw);
        if (mod is { Alive: false })
        {
            layer.MarkGone();
            return layer;
        }
        var t = MapLayersNative.T4;
        if (t == null || !IsClient())
        {
            Watch(mod, layer);  // even a dormant layer belongs to the mod's lifetime
            return layer;  // never draws here; Supply answers NotReady
        }
        var owner = OwnerOf(mod);
        if (owner == 0)
        {
            MapCalls.Log(LogLevel.Warn, $"layer '{name}' has no native owner (the host made none); it never draws");
            Watch(mod, layer);
            return layer;
        }
        var id = Interlocked.Increment(ref _nextId);
        layer.Id = id;
        Live[id] = layer;
        int rc;
        ulong handle = 0;
        lock (layer.Gate)
        {
            var d = DescOf(layer, out var bytes);
            fixed (byte* p = bytes)
            {
                d.DisplayName = new NativeStr { Ptr = p, Len = (nuint)bytes.Length };
                rc = t->LayerCreate(owner, &d, &OnDraw, &OnRelease, (void*)id, &handle);
            }
            if (rc == MapNative.Ok) layer.Handle = handle;
        }
        if (rc == MapNative.Ok)
        {
            Watch(mod, layer);
            return layer;
        }
        Live.TryRemove(id, out _);
        switch (rc)
        {
            case MapNative.Revoked:
                layer.MarkGone();
                return layer;
            case MapNative.InvalidArgument:
                throw new ArgumentException("kiln.map refused the layer's options", nameof(options));
            default:
                MapCalls.Log(LogLevel.Warn, $"layer '{name}' could not be made (kiln.map answered {rc}); it never draws");
                Watch(mod, layer);
                return layer;
        }
    }

    internal static void Dispose(MapLayer layer)
    {
        if (!layer.MarkGone()) return;
        Forget(layer);
        var h = layer.Handle;
        var t = MapLayersNative.T4;
        if (h == 0 || t == null)
        {
            if (layer.Id != 0) Live.TryRemove(layer.Id, out _);
            return;
        }
        // never blocks: a draw call running now finishes, then kiln.map runs OnRelease (here, or after that call)
        var rc = t->LayerDestroy(h);
        if (rc != MapNative.Ok && rc != MapNative.NotFound)
            MapCalls.Log(LogLevel.Warn, $"ending layer '{layer.DisplayName}' answered {rc}");
        if (rc == MapNative.NotFound) Live.TryRemove(layer.Id, out _);  // already ended natively (its owner retired)
    }

    // under layer.Gate, not disposed
    internal static void Update(MapLayer layer, string what)
    {
        var t = MapLayersNative.T4;
        if (layer.Handle == 0 || t == null) return;
        var d = DescOf(layer, out var bytes);
        int rc;
        fixed (byte* p = bytes)
        {
            d.DisplayName = new NativeStr { Ptr = p, Len = (nuint)bytes.Length };
            rc = t->LayerUpdate(layer.Handle, &d);
        }
        if (rc != MapNative.Ok && rc != MapNative.NotFound && rc != MapNative.Revoked)
            MapCalls.Log(LogLevel.Warn, $"layer '{layer.DisplayName}': setting {what} answered {rc}");
    }

    private static MapLayersNative.Desc DescOf(MapLayer layer, out byte[] name)
    {
        name = System.Text.Encoding.UTF8.GetBytes(layer.DisplayName);
        return new MapLayersNative.Desc
        {
            Size = (uint)sizeof(MapLayersNative.Desc),
            Fog = layer.Fog == MapFogPlacement.AboveFog ? MapLayersNative.AboveFog : MapLayersNative.BelowFog,
            SortOrder = layer.SortOrder,
            Transparency = 1f - layer.Opacity,
            Flags = layer.Visible ? 0u : MapLayersNative.Hidden,
        };
    }

    // the mod's own native owner (retired at its unload: kiln.map drops its layers too), else Kiln.Map's
    private static ulong OwnerOf(ModContext? mod)
    {
        if (mod is { Owner: not 0 }) return mod.Owner;
        if (_own == 0) _own = Backend.Current.OwnerCreate("kiln.map.layers");
        return _own;
    }

    private static void Watch(ModContext? mod, MapLayer layer)
    {
        if (mod is null) return;
        bool first;
        lock (Lock)
        {
            first = !ByMod.TryGetValue(mod, out var list);
            if (first) ByMod[mod] = list = new List<MapLayer>();
            list!.Add(layer);
        }
        if (first) mod.Retiring += () => Retire(mod);
        if (!mod.Alive) Retire(mod);
    }

    private static void Forget(MapLayer layer)
    {
        if (layer.Mod is not { } mod) return;
        lock (Lock)
            if (ByMod.TryGetValue(mod, out var list))
                list.Remove(layer);
    }

    // a mod's unload: its layers are disposed (no handler call starts after this; kiln.map's owner retirement agrees)
    private static void Retire(ModContext mod)
    {
        MapLayer[] gone;
        lock (Lock)
        {
            if (!ByMod.Remove(mod, out var list)) return;
            gone = list.ToArray();
        }
        foreach (var l in gone)
            try { Dispose(l); }
            catch (Exception e) { MapCalls.Log(LogLevel.Warn, $"ending layer '{l.DisplayName}' at its mod's unload failed: {e.Message}"); }
    }

    // ---- the draw dispatcher (the game's main thread) ----

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnDraw(MapLayersNative.Frame* f, void* user)
    {
        try
        {
            if (f != null && Live.TryGetValue((long)user, out var layer)) Draw(layer, f);
        }
        catch (Exception e)
        {
            MapCalls.Log(LogLevel.Error, $"a map layer's draw failed: {e.Message}");
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnRelease(void* user)
    {
        try
        {
            if (Live.TryRemove((long)user, out var layer))
            {
                layer.Released();
                Forget(layer);
            }
        }
        catch (Exception e)
        {
            MapCalls.Log(LogLevel.Error, $"a map layer's release failed: {e.Message}");
        }
    }

    [ThreadStatic] private static MapLayersNative.Frame* _current;
    [ThreadStatic] private static MapLayerFrame? _currentFrame;

    private static void Draw(MapLayer layer, MapLayersNative.Frame* f)
    {
        if (layer.IsDisposed || f->Size < (uint)sizeof(MapLayersNative.Frame) || f->View == null) return;
        if (layer.Mod is { Alive: false }) return;
        var session = f->View->Session;
        if (layer.Off)
        {
            if (layer.OffSession == session) return;
            layer.Off = false;  // a new client session (another world): draw again
            layer.Faults = 0;
        }
        var frame = layer.Frame;
        frame.Reset();
        frame.VisibleWorld = new MapWorldBounds(f->Visible.MinX, f->Visible.MinZ, f->Visible.MaxX, f->Visible.MaxZ);
        frame.PixelsPerMetre = f->PixelsPerMetre;
        frame.InMenuTab = f->Screen == MapLayersNative.ScreenMenuTab;
        frame.Generation = f->Generation;
        frame.FrameNumber = f->FrameNumber;
        frame.NativeView = *f->View;
        var outerNative = _current;
        var outerFrame = _currentFrame;
        _current = f;
        _currentFrame = frame;
        bool ok;
        try
        {
            ok = MapCalls.Invoke(layer.Mod, layer.CallDraw, $"map layer '{layer.DisplayName}' draw");
        }
        finally
        {
            _current = outerNative;
            _currentFrame = outerFrame;
        }
        if (ok)
        {
            layer.Faults = 0;
            return;
        }
        if (layer.Mod is { Alive: false }) return;
        if (++layer.Faults < FaultLimit) return;
        layer.Off = true;
        layer.OffSession = session;
        var text = $"map layer '{layer.DisplayName}' threw {FaultLimit} times in a row; it stops drawing until the next world";
        MapCalls.Log(LogLevel.Error, text);
        if (layer.Mod is { } m) m.Log.Error(text);
    }

    internal static MapView ViewOf(MapLayerFrame frame) => new(MapNative.DataOf(in frame.NativeView), ClientArea.Size() ?? default);

    internal static MapTileResult DrawTile(MapLayerFrame frame, ulong key, MapWorldBounds bounds)
    {
        if (!ReferenceEquals(_currentFrame, frame) || _current == null)
            throw new InvalidOperationException("DrawTile works only inside the layer's draw handler, on the game's main thread");
        if (key == 0) throw new ArgumentException("key 0 is not a tile key", nameof(key));
        if (!bounds.IsValid) throw new ArgumentException("the bounds are empty or not finite", nameof(bounds));
        var t = MapLayersNative.T4;
        if (t == null) return MapTileResult.Missing;
        var b = new MapLayersNative.Bounds { MinX = bounds.MinX, MinZ = bounds.MinZ, MaxX = bounds.MaxX, MaxZ = bounds.MaxZ };
        uint tile = 0;
        var rc = t->LayerDrawTile(_current, key, &b, &tile);
        return rc switch
        {
            MapNative.Ok when tile is >= 1 and <= 3 => (MapTileResult)tile,
            MapNative.Ok or MapNative.Unavailable => MapTileResult.Missing,  // map layers went off during this frame
            MapNative.WrongThread => throw new InvalidOperationException("DrawTile works only on the game's main thread"),
            _ => throw new InvalidOperationException($"kiln.map refused the tile ({rc}): only inside the layer's draw handler"),
        };
    }

    // ---- tiles ----

    internal static MapSupplyResult Supply(MapLayer layer, ulong generation, ulong key, int width, int height,
        ReadOnlySpan<byte> rgba8, int stride)
    {
        if (layer.IsDisposed) return new(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved);
        var h = layer.Handle;
        var t = MapLayersNative.T4;
        if (h == 0 || t == null)
        {
            // no kiln.map layer (a server, an older kiln-core): the call's own checks, then not now
            if (key == 0) return new(MapSupplyStatus.Refused, MapSupplyReason.BadKey);
            if (width <= 0 || height <= 0) return new(MapSupplyStatus.Refused, MapSupplyReason.BadSize);
            if (stride < 0 || (stride != 0 && stride < (long)width * 4)) return new(MapSupplyStatus.Refused, MapSupplyReason.BadStride);
            if ((long)rgba8.Length < (long)(height - 1) * (stride == 0 ? (long)width * 4 : stride) + (long)width * 4)
                return new(MapSupplyStatus.Refused, MapSupplyReason.ShortBuffer);
            return layer.IsDisposed
                ? new(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved)
                : new(MapSupplyStatus.Deferred, MapSupplyReason.NotReady);
        }
        // what an int says that kiln.map's uint cannot goes over as a value kiln.map refuses for the same reason, in its
        // own order (generation, key, size, stride, bytes) and before it reads a byte: a size of 0, a stride of 1
        var w = width <= 0 ? 0u : (uint)width;
        var hgt = height <= 0 ? 0u : (uint)height;
        var st = stride < 0 ? 1u : (uint)stride;
        uint status = 0, why = 0;
        int rc;
        byte empty = 0;
        fixed (byte* p = rgba8)
            rc = t->LayerSupply(h, generation, key, w, hgt, p == null ? &empty : p, (ulong)rgba8.Length, st, &status, &why);
        return rc switch
        {
            MapNative.Ok when status is >= 1 and <= 3 => new((MapSupplyStatus)status, (MapSupplyReason)why),
            MapNative.NotFound or MapNative.Revoked => new(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved),
            _ => new(MapSupplyStatus.Deferred, MapSupplyReason.NotReady),
        };
    }

    internal static void ReleaseTile(MapLayer layer, ulong key)
    {
        var h = layer.Handle;
        var t = MapLayersNative.T4;
        if (layer.IsDisposed || h == 0 || t == null) return;
        t->LayerReleaseTile(h, key);
    }

    internal static void Clear(MapLayer layer)
    {
        var h = layer.Handle;
        var t = MapLayersNative.T4;
        if (layer.IsDisposed || h == 0 || t == null) return;
        t->LayerClear(h);
    }

    internal static MapLayerStats StatsOf(MapLayer layer)
    {
        var h = layer.Handle;
        var t = MapLayersNative.T4;
        if (layer.IsDisposed || h == 0 || t == null) return new(0, 0, 0, 0, 0);
        MapLayersNative.Info i = default;
        i.Size = (uint)sizeof(MapLayersNative.Info);
        if (t->LayerInfo(h, &i) != MapNative.Ok) return new(0, 0, 0, 0, 0);
        return new((int)Math.Min(i.Tiles, int.MaxValue), (int)Math.Min(i.Pending, int.MaxValue),
            (long)Math.Min(i.GpuBytes, long.MaxValue), (long)Math.Min(i.Uploaded, long.MaxValue), (long)Math.Min(i.Evicted, long.MaxValue));
    }

    private static bool IsClient() => MapRuntime.IsClientOverride?.Invoke() ?? (Client.Available && Client.IsClient);

    internal static int LiveCount => Live.Count;

    internal static void ResetForTests()
    {
        Live.Clear();
        lock (Lock) ByMod.Clear();
        MapLayersNative.TableOverride = null;
    }
}
