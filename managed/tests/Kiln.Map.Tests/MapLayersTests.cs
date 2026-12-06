// SPDX-License-Identifier: MIT
// Map layers (kiln#184): Map.AddLayer / MapLayer over a fake kiln.map v4 (MapLayersNative.TableOverride, its slots plain
// UnmanagedCallersOnly functions here). Covers the mirrors' sizes, options to the native desc (DisplayName required,
// opacity to transparency), the setters, the draw dispatcher and its frame (valid only during the call), DrawTile, Supply's
// arguments and its answers (also the new Stale, ShortBuffer and Busy), Dispose (also inside the handler: the release
// runs after the call), a mod's unload, the native owner retiring first, repeated exceptions, and a client without
// kiln.map v4. The draw pass itself (order, projection, sub-layers, threads, generations) is tested natively
// (native/core/tests/map_layers_test.cpp, ui_map_layers_test.inc).
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace MapTests;

public sealed unsafe class MapLayersTests : MapTestBase, IDisposable
{
    // ---- the fake kiln.map v4 (static: the slots are UnmanagedCallersOnly) ----
    private sealed record Made(ulong Owner, MapLayersNative.Desc Desc, string Name, nint Draw, nint Release, nint User);

    private static readonly List<Made> Created = new();
    private static readonly List<(ulong Handle, MapLayersNative.Desc Desc, string Name)> Updates = new();
    private static readonly List<ulong> Destroyed = new();
    private static readonly Dictionary<ulong, Made> Layers = new();     // live in the fake kiln.map
    private static readonly Dictionary<ulong, Made> Ever = new();       // every layer it made (late calls, deferred finishes)
    private static readonly List<ulong> Deferred = new();
    private static readonly List<(ulong Handle, ulong Generation, ulong Key, uint W, uint H, ulong Bytes, uint Stride, bool Ptr)> Supplies = new();
    private static readonly List<(ulong Handle, ulong Key)> ReleasedTiles = new();
    private static readonly List<ulong> Cleared = new();
    private static readonly List<(nint Frame, ulong Key, MapLayersNative.Bounds Bounds)> Tiles = new();
    private static int _createRc, _supplyRc, _tileRc, _destroyRc;
    private static uint _supplyStatus, _supplyWhy, _tile, _available;
    private static string _reason = "";
    private static bool _inCall;
    private static ulong _next;
    private static MapLayersNative.Info _stats;

    private static string Name(MapLayersNative.Desc* d) =>
        d->DisplayName.Ptr == null ? "" : System.Text.Encoding.UTF8.GetString(d->DisplayName.Ptr, (int)d->DisplayName.Len);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Create(ulong owner, MapLayersNative.Desc* d, delegate* unmanaged[Cdecl]<MapLayersNative.Frame*, void*, void> draw,
        delegate* unmanaged[Cdecl]<void*, void> release, void* user, ulong* outHandle)
    {
        if (_createRc != MapNative.Ok) return _createRc;
        var m = new Made(owner, *d, Name(d), (nint)draw, (nint)release, (nint)user);
        Created.Add(m);
        *outHandle = ++_next;
        Layers[_next] = m;
        Ever[_next] = m;
        return MapNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Update(ulong h, MapLayersNative.Desc* d)
    {
        if (!Layers.ContainsKey(h)) return MapNative.NotFound;
        Updates.Add((h, *d, Name(d)));
        return MapNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Destroy(ulong h)
    {
        if (_destroyRc != MapNative.Ok) return _destroyRc;
        if (!Layers.Remove(h, out var m)) return MapNative.NotFound;
        Destroyed.Add(h);
        if (_inCall) Deferred.Add(h);  // kiln.map finishes it after the running callback
        else ((delegate* unmanaged[Cdecl]<void*, void>)m.Release)((void*)m.User);
        return MapNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int DrawTile(MapLayersNative.Frame* f, ulong key, MapLayersNative.Bounds* b, uint* tile)
    {
        Tiles.Add(((nint)f, key, *b));
        *tile = _tile;
        return _tileRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Supply(ulong h, ulong generation, ulong key, uint w, uint hgt, byte* p, ulong bytes, uint stride, uint* status,
        uint* why)
    {
        Supplies.Add((h, generation, key, w, hgt, bytes, stride, p != null));
        *status = _supplyStatus;
        *why = _supplyWhy;
        return _supplyRc;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ReleaseTile(ulong h, ulong key)
    {
        ReleasedTiles.Add((h, key));
        return MapNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Clear(ulong h)
    {
        Cleared.Add(h);
        return MapNative.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Info(ulong h, MapLayersNative.Info* i)
    {
        if (h == 0)
        {
            i->Available = _available;
            var b = System.Text.Encoding.UTF8.GetBytes(_reason);
            for (var k = 0; k < b.Length && k < MapNative.ReasonBytes - 1; k++) i->Reason[k] = b[k];
            return MapNative.Ok;
        }
        if (!Layers.ContainsKey(h)) return MapNative.NotFound;
        var size = i->Size;
        *i = _stats;
        i->Size = size;
        return MapNative.Ok;
    }

    private readonly MapNative.Table* _table;
    private readonly MapNative.View* _view;
    private readonly ModContext _mod;
    private ModContext? _previous;

    public MapLayersTests()
    {
        Created.Clear(); Updates.Clear(); Destroyed.Clear(); Layers.Clear(); Ever.Clear(); Deferred.Clear(); Supplies.Clear();
        ReleasedTiles.Clear(); Cleared.Clear(); Tiles.Clear();
        _createRc = _supplyRc = _tileRc = _destroyRc = MapNative.Ok;
        _supplyStatus = 1; _supplyWhy = 0; _tile = 1; _available = 1; _reason = ""; _inCall = false; _next = 0;
        _stats = default;
        MapLayersRuntime.ResetForTests();
        MapRuntime.IsClientOverride = () => true;
        _table = (MapNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(MapNative.Table));
        _table->Header.Size = (uint)sizeof(MapNative.Table);
        _table->Header.Version = 4;
        _table->LayerCreate = &Create;
        _table->LayerUpdate = &Update;
        _table->LayerDestroy = &Destroy;
        _table->LayerDrawTile = &DrawTile;
        _table->LayerSupply = &Supply;
        _table->LayerReleaseTile = &ReleaseTile;
        _table->LayerClear = &Clear;
        _table->LayerInfo = &Info;
        MapLayersNative.TableOverride = _table;
        _view = (MapNative.View*)NativeMemory.AllocZeroed((nuint)sizeof(MapNative.View));
        // MapTestBase's numbers: the world (10 240 m) at 0.25 units per metre, panned to (-400, -1200); the clip
        // (100, 60, 1720, 960); 2560 x 1440 at 1.3333 px per unit
        *_view = new MapNative.View
        {
            Size = (uint)sizeof(MapNative.View), Flags = MapNative.FlagOpen | MapNative.FlagClip | MapNative.FlagPixels, Frame = 41,
            Session = 3, MapX = -400, MapY = -1200, MapWidth = 2560, MapHeight = 2560, ClipX = 100, ClipY = 60, ClipWidth = 1720,
            ClipHeight = 960, WorldWidth = 10240, WorldDepth = 10240, Zoom = 0.25f, ViewportWidth = 2560, ViewportHeight = 1440,
            PixelsPerUnit = 2560f / 1920f, HudScreen = 5,
        };
        _mod = HostAccess.CreateContext(new ModInfo("roads", "Roads", "1.0.0", Path.GetTempPath()), 77, Path.GetTempPath());
        _previous = ModContext.CurrentMod;
        ModContext.CurrentMod = _mod;
    }

    public new void Dispose()
    {
        ModContext.CurrentMod = _previous;
        MapLayersRuntime.ResetForTests();
        NativeMemory.Free(_table);
        NativeMemory.Free(_view);
        base.Dispose();
    }

    // kiln.map's draw pass for one layer: the frame, the callback, then a finish that was deferred during it
    private void DrawNative(ulong handle, ulong generation = 1, uint screen = 1, ulong session = 3, MapLayersNative.Frame* keep = null)
    {
        var m = Ever[handle];
        _view->Session = session;
        var f = new MapLayersNative.Frame
        {
            Size = (uint)sizeof(MapLayersNative.Frame), Screen = screen, Layer = handle, View = _view, FrameNumber = 42,
            Visible = new MapLayersNative.Bounds { MinX = 1000, MinZ = 1360, MaxX = 6160, MaxZ = 4240 }, PixelsPerMetre = 0.333,
            Generation = generation,
        };
        _inCall = true;
        try { ((delegate* unmanaged[Cdecl]<MapLayersNative.Frame*, void*, void>)m.Draw)(keep != null ? keep : &f, (void*)m.User); }
        finally { _inCall = false; }
        foreach (var h in Deferred.ToArray())
        {
            Deferred.Remove(h);
            var d = Ever[h];
            ((delegate* unmanaged[Cdecl]<void*, void>)d.Release)((void*)d.User);
        }
    }

    private static MapLayer Add(string name = "Roads", MapLayerDrawHandler? draw = null, MapLayerOptions? options = null) =>
        Map.AddLayer(options ?? new MapLayerOptions(name), draw ?? (_ => { }));

    [Fact]
    public void TheMirrorsMatchKilnMapV4()
    {
        Assert.Equal(160, sizeof(MapNative.Table));
        Assert.Equal(160, MapLayersNative.V4Size);
        Assert.Equal(88, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.ReadFogExtent)));
        Assert.Equal(96, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.LayerCreate)));
        Assert.Equal(128, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.LayerSupply)));
        Assert.Equal(152, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.LayerInfo)));
        Assert.Equal(40, sizeof(MapLayersNative.Desc));
        Assert.Equal(8, (int)Marshal.OffsetOf<MapLayersNative.Desc>(nameof(MapLayersNative.Desc.DisplayName)));
        Assert.Equal(24, (int)Marshal.OffsetOf<MapLayersNative.Desc>(nameof(MapLayersNative.Desc.SortOrder)));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapLayersNative.Desc>(nameof(MapLayersNative.Desc.Flags)));
        Assert.Equal(32, sizeof(MapLayersNative.Bounds));
        Assert.Equal(80, sizeof(MapLayersNative.Frame));
        Assert.Equal(16, (int)Marshal.OffsetOf<MapLayersNative.Frame>(nameof(MapLayersNative.Frame.View)));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapLayersNative.Frame>(nameof(MapLayersNative.Frame.Visible)));
        Assert.Equal(64, (int)Marshal.OffsetOf<MapLayersNative.Frame>(nameof(MapLayersNative.Frame.PixelsPerMetre)));
        Assert.Equal(72, (int)Marshal.OffsetOf<MapLayersNative.Frame>(nameof(MapLayersNative.Frame.Generation)));
        Assert.Equal(344, sizeof(MapLayersNative.Info));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapLayersNative.Info>(nameof(MapLayersNative.Info.GpuBytes)));
        Assert.Equal(56, (int)Marshal.OffsetOf<MapLayersNative.Info>("DisplayName"));
        Assert.Equal(184, (int)Marshal.OffsetOf<MapLayersNative.Info>("Reason"));
    }

    [Fact]
    public void AnOlderTableHasNoLayers()
    {
        _table->Header.Size = 96;  // kiln.map v3 with its tail
        Assert.False(Map.LayersAvailable);
        Assert.Contains("older than v4", Map.LayersUnavailableReason);
        _table->Header.Size = 160;
        _table->Header.Version = 3;
        Assert.False(Map.LayersAvailable);
        var layer = Add();  // made, never drawn
        Assert.Empty(Created);
        Assert.False(layer.IsDisposed);
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Deferred, MapSupplyReason.NotReady), layer.Supply(1, 9, 1, 1, new byte[4]));
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.BadKey), layer.Supply(1, 0, 1, 1, new byte[4]));
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.ShortBuffer), layer.Supply(1, 9, 2, 2, new byte[12]));
        layer.Dispose();
        Assert.True(layer.IsDisposed);
    }

    [Fact]
    public void AvailabilityIsKilnMapsLayerZero()
    {
        Assert.True(Map.LayersAvailable);
        Assert.Equal("", Map.LayersUnavailableReason);
        _available = 0;
        _reason = "map layers have not started yet";
        Assert.False(Map.LayersAvailable);
        Assert.Equal("map layers have not started yet", Map.LayersUnavailableReason);
        MapRuntime.IsClientOverride = () => false;
        Assert.False(Map.LayersAvailable);
        Assert.Contains("dedicated server", Map.LayersUnavailableReason);
        var layer = Add();  // a server: made, never drawn
        Assert.Empty(Created);
        Assert.Equal("Roads", layer.DisplayName);
    }

    [Fact]
    public void OptionsBecomeTheNativeDesc()
    {
        var layer = Add(options: new MapLayerOptions("Routes über Land") { Fog = MapFogPlacement.AboveFog, SortOrder = -4, Visible = false, Opacity = 0.25f });
        var m = Assert.Single(Created);
        Assert.Equal(77ul, m.Owner);  // the mod's own owner: its unload ends the layer in kiln.map too
        Assert.Equal("Routes über Land", m.Name);
        Assert.Equal(40u, m.Desc.Size);
        Assert.Equal(MapLayersNative.AboveFog, m.Desc.Fog);
        Assert.Equal(-4, m.Desc.SortOrder);
        Assert.Equal(0.75f, m.Desc.Transparency);
        Assert.Equal(MapLayersNative.Hidden, m.Desc.Flags);
        Assert.Equal("Routes über Land", layer.DisplayName);
        Assert.Equal("Routes über Land", layer.ToString());
        // defaults: below the fog, visible, opaque; opacity clamped to 0..1
        Add("A");
        Assert.Equal((MapLayersNative.BelowFog, 0f, 0u), (Created[1].Desc.Fog, Created[1].Desc.Transparency, Created[1].Desc.Flags));
        Assert.Equal(1f, Add(options: new MapLayerOptions("B") { Opacity = 7 }).Opacity);
        Assert.Equal(0f, Created[2].Desc.Transparency);
        Assert.Equal(0f, Add(options: new MapLayerOptions("C") { Opacity = -1 }).Opacity);
        Assert.Equal(1f, Created[3].Desc.Transparency);
    }

    [Fact]
    public void ADisplayNameIsRequiredAndTheOptionsChecked()
    {
        Assert.Throws<ArgumentNullException>(() => Map.AddLayer(null!, _ => { }));
        Assert.Throws<ArgumentNullException>(() => Map.AddLayer(new MapLayerOptions("A"), null!));
        Assert.Throws<ArgumentException>(() => Add(""));
        Assert.Throws<ArgumentException>(() => Add("   "));
        Assert.Throws<ArgumentException>(() => Map.AddLayer(new MapLayerOptions(null!), _ => { }));
        Assert.Throws<ArgumentException>(() => Add(options: new MapLayerOptions("A") { Opacity = float.NaN }));
        Assert.Throws<ArgumentException>(() => Add(options: new MapLayerOptions("A") { Fog = (MapFogPlacement)7 }));
        Assert.Empty(Created);
        var layer = Add();
        Assert.Throws<ArgumentException>(() => layer.DisplayName = "");
        Assert.Throws<ArgumentException>(() => layer.Opacity = float.NaN);
        Assert.Throws<ArgumentException>(() => layer.Fog = (MapFogPlacement)2);
        Assert.Equal("Roads", layer.DisplayName);
        Assert.Empty(Updates);
    }

    [Fact]
    public void SettersChangeTheLayerFromTheNextFrame()
    {
        var layer = Add();
        layer.DisplayName = "Roads 2";
        layer.Fog = MapFogPlacement.AboveFog;
        layer.SortOrder = 3;
        layer.Opacity = 0.5f;
        layer.Visible = false;
        Assert.Equal(5, Updates.Count);
        var (h, d, name) = Updates[^1];
        Assert.Equal(1ul, h);
        Assert.Equal("Roads 2", name);
        Assert.Equal((MapLayersNative.AboveFog, 3, 0.5f, MapLayersNative.Hidden), (d.Fog, d.SortOrder, d.Transparency, d.Flags));
        layer.Dispose();
        layer.SortOrder = 9;  // gone: kept, not sent
        Assert.Equal(5, Updates.Count);
        Assert.Equal(9, layer.SortOrder);
    }

    [Fact]
    public void TheHandlerGetsTheFrameAndDrawsTiles()
    {
        var seen = new List<(MapWorldBounds Visible, double Ppm, bool Menu, ulong Gen, MapTileResult Tile, MapRect Clip)>();
        MapLayerFrame? kept = null;
        var layer = Add(draw: f =>
        {
            kept = f;
            var tile = f.DrawTile(9, new MapWorldBounds(3000, 2600, 3256, 2856));
            seen.Add((f.VisibleWorld, f.PixelsPerMetre, f.InMenuTab, f.Generation, tile, f.View.Data.Clip));
            Assert.Same(f.Layer, f.Layer.Frame.Layer);
        });
        DrawNative(1, generation: 4);
        var s = Assert.Single(seen);
        Assert.Equal(new MapWorldBounds(1000, 1360, 6160, 4240), s.Visible);
        Assert.Equal(0.333, s.Ppm);
        Assert.False(s.Menu);
        Assert.Equal(4ul, s.Gen);
        Assert.Equal(MapTileResult.Drawn, s.Tile);
        Assert.Equal(new MapRect(100, 60, 1720, 960), s.Clip);
        var (_, key, b) = Assert.Single(Tiles);
        Assert.Equal((9ul, 3000.0, 2600.0, 3256.0, 2856.0), (key, b.MinX, b.MinZ, b.MaxX, b.MaxZ));
        Assert.Same(layer, kept!.Layer);
        // the menu tab, Pending and Missing, and kiln.map going off in the frame (Missing)
        _tile = 2;
        DrawNative(1, screen: MapLayersNative.ScreenMenuTab);
        Assert.True(seen[1].Menu);
        Assert.Equal(MapTileResult.Pending, seen[1].Tile);
        _tile = 3;
        DrawNative(1);
        Assert.Equal(MapTileResult.Missing, seen[2].Tile);
        _tileRc = MapNative.Unavailable;
        DrawNative(1);
        Assert.Equal(MapTileResult.Missing, seen[3].Tile);
        Assert.Same(kept, layer.Frame);  // one frame object per layer, reused
    }

    [Fact]
    public void TheFrameIsValidOnlyDuringTheCall()
    {
        MapLayerFrame? kept = null;
        Exception? zero = null, empty = null, nan = null;
        Add(draw: f =>
        {
            kept = f;
            zero = Record.Exception(() => f.DrawTile(0, new MapWorldBounds(0, 0, 1, 1)));
            empty = Record.Exception(() => f.DrawTile(1, new MapWorldBounds(5, 0, 5, 1)));
            nan = Record.Exception(() => f.DrawTile(1, new MapWorldBounds(double.NaN, 0, 1, 1)));
        });
        DrawNative(1);
        Assert.IsType<ArgumentException>(zero);
        Assert.IsType<ArgumentException>(empty);
        Assert.IsType<ArgumentException>(nan);
        Assert.Empty(Tiles);
        Assert.Throws<InvalidOperationException>(() => kept!.DrawTile(9, new MapWorldBounds(0, 0, 1, 1)));
        Exception? other = null;
        var t = new Thread(() => other = Record.Exception(() => kept!.DrawTile(9, new MapWorldBounds(0, 0, 1, 1))));
        t.Start();
        t.Join();
        Assert.IsType<InvalidOperationException>(other);
        Assert.Empty(Tiles);
        Assert.Equal(1ul, kept!.Generation);  // the last call's values stay readable
    }

    [Fact]
    public void SupplyPassesTheCallAndMapsTheAnswer()
    {
        var layer = Add();
        var px = new byte[64];
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Accepted, MapSupplyReason.None), layer.Supply(7, 9, 4, 4, px));
        Assert.True(layer.Supply(7, 9, 4, 4, px).Accepted);
        Assert.Equal((1ul, 7ul, 9ul, 4u, 4u, 64ul, 0u, true), Supplies[0]);
        layer.Supply(7, 10, 2, 3, px.AsSpan(0, 40), stride: 16);
        Assert.Equal((1ul, 7ul, 10ul, 2u, 3u, 40ul, 16u, true), Supplies[2]);
        // kiln.map's answers as they are, the new ones too
        foreach (var (st, why) in new (uint, uint)[] { (3, 8), (3, 9), (2, 10), (2, 4), (2, 5), (3, 1), (3, 2), (3, 3), (3, 7) })
        {
            _supplyStatus = st;
            _supplyWhy = why;
            Assert.Equal(new MapSupplyResult((MapSupplyStatus)st, (MapSupplyReason)why), layer.Supply(1, 9, 4, 4, px));
        }
        Assert.Equal(MapSupplyReason.Stale, (MapSupplyReason)8);
        Assert.Equal(MapSupplyReason.ShortBuffer, (MapSupplyReason)9);
        Assert.Equal(MapSupplyReason.Busy, (MapSupplyReason)10);
        // ints kiln.map's uints cannot say: a size of 0, a stride of 1 (refused there, in its order, before any read)
        _supplyStatus = 3;
        _supplyWhy = 1;
        layer.Supply(1, 9, -2, 4, px);
        Assert.Equal((0u, 4u), (Supplies[^1].W, Supplies[^1].H));
        layer.Supply(1, 9, 4, -1, px);
        Assert.Equal((4u, 0u), (Supplies[^1].W, Supplies[^1].H));
        layer.Supply(1, 9, 4, 4, px, stride: -8);
        Assert.Equal(1u, Supplies[^1].Stride);
        // an empty span: a real pointer and 0 bytes (kiln.map answers SHORT_BUFFER, not a null pointer's error)
        layer.Supply(1, 9, 4, 4, ReadOnlySpan<byte>.Empty);
        Assert.Equal((0ul, true), (Supplies[^1].Bytes, Supplies[^1].Ptr));
        // the layer unknown or its owner retiring: removed; anything else: not now
        _supplyRc = MapNative.NotFound;
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved), layer.Supply(1, 9, 4, 4, px));
        _supplyRc = MapNative.Revoked;
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved), layer.Supply(1, 9, 4, 4, px));
        _supplyRc = MapNative.Unavailable;
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Deferred, MapSupplyReason.NotReady), layer.Supply(1, 9, 4, 4, px));
        var n = Supplies.Count;
        layer.Dispose();
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved), layer.Supply(1, 9, 4, 4, px));
        Assert.Equal(n, Supplies.Count);
    }

    [Fact]
    public void ReleaseClearAndStats()
    {
        var layer = Add();
        layer.ReleaseTile(9);
        layer.ClearLayer();
        Assert.Equal((1ul, 9ul), Assert.Single(ReleasedTiles));
        Assert.Equal(1ul, Assert.Single(Cleared));
        _stats = new MapLayersNative.Info { Tiles = 5, Pending = 2, GpuBytes = 1310720, Uploaded = 9, Evicted = 1 };
        Assert.Equal(new MapLayerStats(5, 2, 1310720, 9, 1), layer.Stats);
        layer.Dispose();
        Assert.Equal(new MapLayerStats(0, 0, 0, 0, 0), layer.Stats);
        layer.ReleaseTile(9);
        layer.ClearLayer();
        Assert.Single(ReleasedTiles);
        Assert.Single(Cleared);
    }

    [Fact]
    public void DisposeEndsTheLayerOnceAndTheReleaseFreesIt()
    {
        var calls = 0;
        var layer = Add(draw: _ => calls++);
        Assert.Equal(1, MapLayersRuntime.LiveCount);
        layer.Dispose();
        Assert.True(layer.IsDisposed);
        Assert.Equal(1ul, Assert.Single(Destroyed));
        Assert.Equal(0, MapLayersRuntime.LiveCount);  // the release ran (no draw call was running)
        layer.Dispose();
        Assert.Single(Destroyed);
        DrawNative(1);  // a late native call with the old user value finds nothing
        Assert.Equal(0, calls);
    }

    [Fact]
    public void DisposeInsideTheHandlerFinishesTheCallFirst()
    {
        var calls = 0;
        MapTileResult? after = null;
        MapLayer? layer = null;
        layer = Add(draw: f =>
        {
            calls++;
            layer!.Dispose();
            Assert.True(layer.IsDisposed);
            after = f.DrawTile(9, new MapWorldBounds(0, 0, 1, 1));  // the running call finishes
        });
        DrawNative(1);
        Assert.Equal(1, calls);
        Assert.Equal(MapTileResult.Drawn, after);
        Assert.Equal(1ul, Assert.Single(Destroyed));
        Assert.Equal(0, MapLayersRuntime.LiveCount);  // released once the call returned
    }

    [Fact]
    public void AModsUnloadEndsItsLayers()
    {
        var a = Add("A");
        var b = Add("B");
        ModContext.CurrentMod = null;
        var own = Add("Kiln's");  // no mod: Kiln.Map's own owner (the test host makes none: it never draws)
        ModContext.CurrentMod = _mod;
        _mod.Retire();
        Assert.True(a.IsDisposed);
        Assert.True(b.IsDisposed);
        Assert.False(own.IsDisposed);
        Assert.Equal(new ulong[] { 1, 2 }, Destroyed.OrderBy(x => x));
        Assert.Equal(0, MapLayersRuntime.LiveCount);
        // a mod that is unloading gets a layer that is gone already
        var late = Add("Late");
        Assert.True(late.IsDisposed);
        Assert.Equal(2, Created.Count(c => c.Owner == 77));
    }

    [Theory]
    [InlineData("old-core")]
    [InlineData("server")]
    [InlineData("unavailable")]
    public void UnloadAlsoDisposesLayersThatCannotDraw(string unavailable)
    {
        if (unavailable == "old-core") _table->Header.Size = 96;
        if (unavailable == "server") MapRuntime.IsClientOverride = () => false;
        if (unavailable == "unavailable") _createRc = MapNative.Unavailable;
        var layer = Add();
        Assert.False(layer.IsDisposed);
        _mod.Retire();
        Assert.True(layer.IsDisposed);
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved),
            layer.Supply(1, 9, 1, 1, new byte[4]));
    }

    [Fact]
    public void TheNativeOwnerRetiringFirstEndsTheLayerToo()
    {
        var layer = Add();
        // kiln.map ended it with its owner (the release ran) before the managed unload
        var m = Layers[1];
        Layers.Remove(1);
        ((delegate* unmanaged[Cdecl]<void*, void>)m.Release)((void*)m.User);
        Assert.True(layer.IsDisposed);
        Assert.Equal(0, MapLayersRuntime.LiveCount);
        layer.Dispose();
        Assert.Empty(Destroyed);
        Assert.Equal(new MapSupplyResult(MapSupplyStatus.Refused, MapSupplyReason.LayerRemoved), layer.Supply(1, 9, 1, 1, new byte[4]));
    }

    [Fact]
    public void RepeatedExceptionsStopTheLayerUntilTheNextSession()
    {
        var calls = 0;
        var fail = true;
        var layer = Add(draw: _ =>
        {
            calls++;
            if (fail) throw new InvalidOperationException("boom");
        });
        DrawNative(1);
        DrawNative(1);
        Assert.Equal(2, calls);
        fail = false;
        DrawNative(1);  // a good call resets the count
        fail = true;
        for (var i = 0; i < MapLayersRuntime.FaultLimit; i++) DrawNative(1);
        Assert.Equal(3 + MapLayersRuntime.FaultLimit, calls);
        DrawNative(1);
        Assert.Equal(3 + MapLayersRuntime.FaultLimit, calls);  // off for this session
        Assert.True(layer.Visible);  // as the mod set it
        Assert.False(layer.IsDisposed);
        fail = false;
        DrawNative(1, session: 4);  // the next world
        Assert.Equal(4 + MapLayersRuntime.FaultLimit, calls);
        Assert.Contains(Logs, l => l.Contains("stops drawing"));
    }

    [Fact]
    public void AFrameKilnMapDidNotFillIsSkipped()
    {
        var calls = 0;
        Add(draw: _ => calls++);
        var f = new MapLayersNative.Frame { Size = 72, View = _view, Generation = 1 };  // an older, shorter frame
        DrawNative(1, keep: &f);
        f.Size = 80;
        f.View = null;
        DrawNative(1, keep: &f);
        Assert.Equal(0, calls);
    }
}
