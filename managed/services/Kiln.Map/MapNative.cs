// SPDX-License-Identifier: MIT
// Mirrors of native/core/abi/services/kiln_map.h (kiln.map v1 to v4, the core; v4's structs: MapLayersNative) and kiln_markers_map.h (kiln.markers.map
// v1 and v2, kiln-markers.dll). Sizes are checked by Kiln.Map.Tests (AbiTests, MapControlTests) against the headers' layouts.
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class MapNative
{
    public const string Service = "kiln.map";
    public const string MarkersService = "kiln.markers.map";
    public const uint Version = 1, MarkersVersion = 1;
    public const int Ok = 0, InvalidArgument = 1, Unavailable = 3;

    // KilnMapView.flags
    public const uint FlagOpen = 1, FlagClip = 2, FlagPixels = 4, FlagCursor = 8, FlagHover = 16;

    /// <summary>KILN_MAP_VIEW_V1_SIZE: a kiln-core older than 0.2.0-dev.32.12 writes these bytes of the view.</summary>
    public const int ViewV1Size = 128;

    [StructLayout(LayoutKind.Sequential)]
    public struct View
    {
        public uint Size, Flags;
        public ulong Frame, Session, CaptureMs, AgeMs;
        public float MapX, MapY, MapWidth, MapHeight;
        public float ClipX, ClipY, ClipWidth, ClipHeight;
        public float WorldWidth, WorldDepth, Zoom, CursorX, CursorZ;
        public float ViewportX, ViewportY, ViewportWidth, ViewportHeight, PixelsPerUnit, CanvasWidth, CanvasHeight;
        public uint HudScreen, Reserved;
        // since 0.2.0-dev.32.12 (FlagHover): the game's own map entry under the cursor (feature map.hover)
        public double HoverX, HoverY, HoverZ;
        public uint HoverType, HoverMarker, HoverName, HoverReserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<View*, int> ReadView;
        // v2 (0.2.0-dev.32.11, GitHub issue 178): check Header.Size first (V2Size)
        public delegate* unmanaged[Cdecl]<State*, int> ReadState;
        public delegate* unmanaged[Cdecl]<ulong, Request*, delegate* unmanaged[Cdecl]<Result*, void*, void>, void*, ulong*, int> Ask;
        // v3 (0.2.0-dev.32.13, lane gel-native-map): check Header.Size first (V3Size)
        public delegate* unmanaged[Cdecl]<Fog*, int> ReadFog;
        public delegate* unmanaged[Cdecl]<uint, uint, uint, uint, byte*, uint, int> FogRead;
        public delegate* unmanaged[Cdecl]<ulong, Reveal*, delegate* unmanaged[Cdecl]<Result*, void*, void>, void*, ulong*, int> FogReveal;
        public delegate* unmanaged[Cdecl]<ulong, float, int> FogRange;
        public delegate* unmanaged[Cdecl]<ulong, float*, uint, int> ZoomSteps;
        // Optional v3 tail, native map/markers bridge only; header size must cover it before it is read.
        public delegate* unmanaged[Cdecl]<uint, int> InvalidateMarkers;
        public delegate* unmanaged[Cdecl]<double*, double*, int> Cursor;
        public delegate* unmanaged[Cdecl]<FogExtent*, int> ReadFogExtent;
        // v4 (kiln#184, since 0.2.0-dev.32.25): map layers; check Header.Size first (MapLayersNative.T4)
        public delegate* unmanaged[Cdecl]<ulong, MapLayersNative.Desc*, delegate* unmanaged[Cdecl]<MapLayersNative.Frame*, void*, void>,
            delegate* unmanaged[Cdecl]<void*, void>, void*, ulong*, int> LayerCreate;
        public delegate* unmanaged[Cdecl]<ulong, MapLayersNative.Desc*, int> LayerUpdate;
        public delegate* unmanaged[Cdecl]<ulong, int> LayerDestroy;
        public delegate* unmanaged[Cdecl]<MapLayersNative.Frame*, ulong, MapLayersNative.Bounds*, uint*, int> LayerDrawTile;
        public delegate* unmanaged[Cdecl]<ulong, ulong, ulong, uint, uint, byte*, ulong, uint, uint*, uint*, int> LayerSupply;
        public delegate* unmanaged[Cdecl]<ulong, ulong, int> LayerReleaseTile;
        public delegate* unmanaged[Cdecl]<ulong, int> LayerClear;
        public delegate* unmanaged[Cdecl]<ulong, MapLayersNative.Info*, int> LayerInfo;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct FogExtent
    {
        public uint Size, Reserved;
        public ulong Session;
        public float WorldWidth, WorldDepth;
    }

    internal static System.Numerics.Vector2? ReadFogExtentFrom(Table* table)
    {
        if (table == null || table->Header.Size < 96 || table->ReadFogExtent == null) return null;
        FogExtent extent = default; extent.Size = (uint)sizeof(FogExtent);
        return table->ReadFogExtent(&extent) == Ok ? new System.Numerics.Vector2(extent.WorldWidth, extent.WorldDepth) : null;
    }

    internal static WorldPosition? ReadCursorFrom(Table* table)
    {
        if (table == null || table->Header.Size < 88 || table->Cursor == null) return null;
        double x = 0, z = 0;
        return table->Cursor(&x, &z) == Ok ? new WorldPosition(x, 0, z) : null;
    }

    // ---- v2 ----
    public const int WrongThread = 4, BufferTooSmall = 5, Revoked = 6;
    public const int ReasonBytes = 160;
    public const uint OpClose = 1, OpOpen = 2, OpSwitchTab = 3, OpCenter = 4;
    public const uint ScreenNone = 0, ScreenStandalone = 1, ScreenMenuTab = 2;
    public const uint StateOpen = 1, StateMenu = 2, StateClosing = 4, StateKilnClosing = 8, StateInGame = 16, StateZoom = 32, StateHover = 64;
    public const uint Done = 1, Refused = 2;

    /// <summary>The table's size with its v2 members (the header and three functions).</summary>
    public static readonly int V2Size = sizeof(ServiceHeader) + 3 * sizeof(nint);

    // ---- v3 ----
    public const int NotFound = 2, Internal = 7;
    public const uint OpReveal = 5;
    public const uint WhyNoFog = 10;
    public const uint FogReadOn = 1, FogRevealOn = 2, FogPresent = 4, FogZoomSteps = 8;
    public const double RevealRadiusMax = 512.0;
    public const int ZoomStepsMax = 32;
    public const float FogRangeMin = 0.0625f, FogRangeMax = 64f;

    /// <summary>The original v3 prefix (through ZoomSteps), independent of the optional invalidation tail.</summary>
    public static readonly int V3Size = sizeof(ServiceHeader) + 8 * sizeof(nint);

    [StructLayout(LayoutKind.Sequential)]
    public struct Fog
    {
        public uint Size, Flags;
        public ulong Session;
        public float TexelMetres, WorldDepth;
        public uint Width, Height, TileTexels;
        public float RangeScale;
        public uint RevealsPending, ZoomStepsRoom;
        public fixed byte Reason[ReasonBytes];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Reveal
    {
        public uint Size, Reserved;
        public ulong Session;
        public double X, Z, Radius;
    }

    /// <summary>kiln.map's table when it has v3 (a kiln-core of 0.2.0-dev.32.13 or newer), else null.</summary>
    public static Table* T3
    {
        get
        {
            var t = T;
            return t != null && t->Header.Version >= 3 && t->Header.Size >= V3Size && t->ReadFog != null && t->FogRead != null &&
                   t->FogReveal != null && t->FogRange != null && t->ZoomSteps != null
                ? t : null;
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct State
    {
        public uint Size, Flags;
        public ulong Frame, Session, Generation;
        public uint Screen, Tab, Ops, Pending;
        public fixed byte Reason[ReasonBytes];
        public int ZoomStep;
        public uint ZoomSteps;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Request
    {
        public uint Size, Op;
        public ulong Session, Generation;
        public uint Screen, Tab;
        public double X, Z;
        public int ZoomStep;
        public uint Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Result
    {
        public uint Size, Op;
        public ulong Id;
        public uint Status, Why;
        public ulong Frame;
        public fixed byte Reason[ReasonBytes];
    }

    /// <summary>kiln.map's table when it has v2 (a kiln-core of 0.2.0-dev.32.11 or newer), else null.</summary>
    public static Table* T2
    {
        get
        {
            var t = T;
            return t != null && t->Header.Version >= 2 && t->Header.Size >= V2Size && t->ReadState != null && t->Ask != null
                ? t : null;
        }
    }

    /// <summary>Tests: the state to answer with instead of the native table (null = native; the delegate returning null =
    /// unavailable).</summary>
    internal static Func<MapStateData?>? StateOverride;

    /// <summary>The native screen state of the last completed UI frame; null when kiln.map v2 is not here or answers
    /// unavailable (then <paramref name="reason"/> says why).</summary>
    public static MapStateData? ReadState(out string reason)
    {
        reason = "";
        if (StateOverride is { } o)
        {
            var d = o();
            if (d is null) reason = "kiln.map is not available (test)";
            return d;
        }
        var t = T2;
        if (t == null)
        {
            reason = T == null ? "kiln.map is not here (a dedicated server, or no kiln-core)" : "this kiln-core's kiln.map is older than v2 (0.2.0-dev.32.11)";
            return null;
        }
        State s = default;
        s.Size = (uint)sizeof(State);
        var rc = t->ReadState(&s);
        reason = TextOf(s.Reason, ReasonBytes);
        if (rc != Ok) return null;
        return new MapStateData(s.Flags, s.Frame, s.Session, s.Generation, s.Screen, s.Tab, s.Ops, s.Pending, reason)
        {
            ZoomStep = s.ZoomStep,
            ZoomSteps = s.ZoomSteps,
        };
    }

    internal static string TextOf(byte* p, int max) => Text(p, max);

    [StructLayout(LayoutKind.Sequential)]
    public struct MarkerRow
    {
        public uint Size, Source, IconType, Reserved;
        public double X, Y, Z;
        public fixed byte Owner[65];
        public fixed byte Key[65];
        public fixed byte Pad[6];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct MarkersTable
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<MarkerRow*, uint, uint*, ulong*, int> Rows;
        // v2 (0.2.0-dev.32.13, lane gel-native-map): check Header.Size first (MarkersV2Size)
        public delegate* unmanaged[Cdecl]<ulong, GameRule*, uint, int> SetGameRules;
        public delegate* unmanaged[Cdecl]<GameRow*, uint, uint*, ulong*, int> GameRows;
        public delegate* unmanaged[Cdecl]<GameRowDetail*, uint, uint*, ulong*, int> GameRowsDetail;
    }

    public const int MarkersRulesMax = 256;
    public const uint GameRowRemoved = 1, GameRowRetyped = 2, GameRowShown = 4;

    [StructLayout(LayoutKind.Sequential)]
    public struct GameRule
    {
        public uint Size, Action, Type, Value;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct GameRow
    {
        public uint Size, Type, ShownType, Visibility, Flags, LocaId;
        public double X, Y, Z;
    }

    /// <summary>kiln.markers.map's table size with its v2 members.</summary>
    public static readonly int MarkersV2Size = sizeof(ServiceHeader) + 3 * sizeof(nint);

    [StructLayout(LayoutKind.Sequential)]
    public struct GameRowDetail
    {
        public uint Size, Entity;
        public GameRow Marker;
        public fixed byte DisplayName[256];
    }

    /// <summary>kiln.markers.map's table when it has v2, else null.</summary>
    public static MarkersTable* M2
    {
        get
        {
            var t = Markers;
            return t != null && t->Header.Version >= 2 && t->Header.Size >= MarkersV2Size && t->SetGameRules != null &&
                   t->GameRows != null
                ? t : null;
        }
    }

    private static Table* _table;
    private static MarkersTable* _markers;

    // the v1 tables: the lookups take any table that has v1 (T2, T3 and M2 check header.size before reading a later member)
    [StructLayout(LayoutKind.Sequential)]
    private struct TableV1
    {
        public ServiceHeader Header;
        public nint ReadView;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MarkersTableV1
    {
        public ServiceHeader Header;
        public nint Rows;
    }

    /// <summary>kiln.map's table (header.size covers v1), or null. Looked up again while it is missing.</summary>
    public static Table* T => _table != null ? _table : (_table = (Table*)Services.Get<TableV1>(Service, Version));

    /// <summary>kiln.markers.map's table (header.size covers v1), or null (no kiln-markers.dll, a dedicated server).</summary>
    public static MarkersTable* Markers => _markers != null
        ? _markers
        : (_markers = (MarkersTable*)Services.Get<MarkersTableV1>(MarkersService, MarkersVersion));

    /// <summary>Tests: the view and marker rows to answer with instead of the native tables (null = native).</summary>
    internal static Func<MapViewData?>? ViewOverride;
    internal static Func<IReadOnlyList<MapMarkerRow>>? MarkersOverride;

    /// <summary>The native view of the last completed UI frame; null when kiln.map is not here or answers unavailable.</summary>
    public static MapViewData? ReadView()
    {
        if (ViewOverride is { } o) return o();
        return ReadViewFrom(T);
    }

    // Exercises the real ABI call with old/new native writers in the host tests.
    internal static MapViewData? ReadViewFrom(Table* t)
    {
        if (t == null || t->ReadView == null) return null;
        View v = default;
        v.Size = (uint)sizeof(View);
        if (t->ReadView(&v) != Ok) return null;
        return DataOf(in v);
    }

    /// <summary>kiln.map's view as Kiln.Map's numbers (also a map layer frame's view).</summary>
    internal static MapViewData DataOf(in View v)
    {
        return new MapViewData(v.Flags, v.Frame, v.Session, v.AgeMs,
            new MapRect(v.MapX, v.MapY, v.MapWidth, v.MapHeight), new MapRect(v.ClipX, v.ClipY, v.ClipWidth, v.ClipHeight),
            v.WorldWidth, v.WorldDepth, v.Zoom, v.CursorX, v.CursorZ,
            new MapRect(v.ViewportX, v.ViewportY, v.ViewportWidth, v.ViewportHeight), v.PixelsPerUnit, v.HudScreen)
        {
            // an older kiln-core writes v1 only and never sets FlagHover
            Hover = (v.Flags & FlagHover) != 0 && v.Size >= sizeof(View)
                ? new MapHoverData(v.HoverX, v.HoverY, v.HoverZ, v.HoverType, v.HoverMarker, v.HoverName)
                : null,
        };
    }

    /// <summary>The Kiln markers on the map at the last client step (empty without kiln.markers.map).</summary>
    public static IReadOnlyList<MapMarkerRow> ReadMarkers()
    {
        if (MarkersOverride is { } o) return o();
        var t = Markers;
        if (t == null || t->Rows == null) return [];
        uint count = 0;
        ulong step = 0;
        if (t->Rows(null, 0, &count, &step) != Ok || count == 0) return [];
        var rows = new MarkerRow[Math.Min(count, 1024u)];
        rows[0].Size = (uint)sizeof(MarkerRow);
        fixed (MarkerRow* p = rows)
            if (t->Rows(p, (uint)rows.Length, &count, &step) != Ok) return [];
        var n = (int)Math.Min(count, (uint)rows.Length);
        var list = new List<MapMarkerRow>(n);
        for (var i = 0; i < n; i++)
        {
            ref var r = ref rows[i];
            fixed (byte* owner = r.Owner, key = r.Key)
                list.Add(new MapMarkerRow((MarkerSource)r.Source, r.IconType, new WorldPosition(r.X, r.Y, r.Z),
                    Text(owner, 64), Text(key, 64)));
        }
        return list;
    }

    /// <summary>A NUL-terminated UTF-8 field of at most <paramref name="max"/> bytes.</summary>
    private static string Text(byte* p, int max)
    {
        var n = 0;
        while (n < max && p[n] != 0) n++;
        return n == 0 ? "" : System.Text.Encoding.UTF8.GetString(p, n);
    }

    internal static void Forget()
    {
        _table = null;
        _markers = null;
    }
}

/// <summary>kiln.map's numbers for one UI frame, in the game's UI units (the native view, before the client's
/// pixels).</summary>
internal sealed record MapViewData(uint Flags, ulong Frame, ulong Session, ulong AgeMs, MapRect Map, MapRect Clip,
    float WorldWidth, float WorldDepth, float Zoom, float CursorX, float CursorZ, MapRect Viewport, float PixelsPerUnit,
    uint HudScreen)
{
    public bool Open => (Flags & MapNative.FlagOpen) != 0;
    public bool HasClip => (Flags & MapNative.FlagClip) != 0;
    public bool HasPixels => (Flags & MapNative.FlagPixels) != 0;
    public bool HasCursor => (Flags & MapNative.FlagCursor) != 0;

    /// <summary>The screen this frame showed (kiln.map v2's generation of the same frame; 0 = not known).</summary>
    public ulong Generation { get; init; }

    /// <summary>The game's own map entry under the cursor in that frame (KILN_MAP_VIEW_HOVER), else null.</summary>
    public MapHoverData? Hover { get; init; }
}

/// <summary>kiln.map's copy of the game's map entry its hover card names (feature map.hover): the entry's position
/// (metres), its marker type, its marker id and its name's loca tag (0: none).</summary>
internal readonly record struct MapHoverData(double X, double Y, double Z, uint Type, uint Marker, uint NameTag);

/// <summary>kiln.map v2's screen state of one UI frame (KilnMapState).</summary>
internal sealed record MapStateData(uint Flags, ulong Frame, ulong Session, ulong Generation, uint Screen, uint Tab,
    uint Ops, uint Pending, string Reason)
{
    public bool Open => (Flags & MapNative.StateOpen) != 0;
    public bool Menu => (Flags & MapNative.StateMenu) != 0;
    public bool Closing => (Flags & MapNative.StateClosing) != 0;
    public bool KilnClosing => (Flags & MapNative.StateKilnClosing) != 0;
    public bool Has(uint op) => (Ops & (1u << (int)op)) != 0;

    /// <summary>This build's zoom steps are read and a centre takes a zoom step (KILN_MAP_STATE_ZOOM).</summary>
    public bool Zoom => (Flags & MapNative.StateZoom) != 0;

    /// <summary>This build's map hover is read (KILN_MAP_STATE_HOVER, feature map.hover).</summary>
    public bool Hover => (Flags & MapNative.StateHover) != 0;

    /// <summary>Kiln's zoom step of that frame's map (0 the widest), -1 unknown.</summary>
    public int ZoomStep { get; init; } = -1;

    /// <summary>The map's zoom steps (0 unknown).</summary>
    public uint ZoomSteps { get; init; }
}

/// <summary>One Kiln marker on the map at the last client step (kiln.markers.map).</summary>
internal sealed record MapMarkerRow(MarkerSource Source, uint Icon, WorldPosition Position, string Owner, string Key);
