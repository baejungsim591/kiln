// SPDX-License-Identifier: MIT
// kiln.render (native/core/abi/services/kiln_render.h): drawing on the overlay's background list and the game's camera.
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class RenderNative
{
    [StructLayout(LayoutKind.Sequential)]
    public struct Camera
    {
        public uint Size;
        public byte Valid, Available, R0, R1;
        public double X, Y, Z;
        public float Qx, Qy, Qz, Qw;
        public float FovY, Aspect, Near, Far, Distance, R2;
        public ulong Frame;
        public uint AgeMs, R3;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size;
        public byte Camera, CameraValid, R0, R1;
        public uint FrameHolders;
        public ulong CameraFrames, Draws;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<Status*, int> GetStatus;
        public delegate* unmanaged[Cdecl]<ulong, ulong*, int> AcquireFrames;
        public delegate* unmanaged[Cdecl]<ulong, int> Release;
        public delegate* unmanaged[Cdecl]<Camera*, int> GetCamera;
        public delegate* unmanaged[Cdecl]<double*, float, float, float*, byte> WorldToScreen;
        public delegate* unmanaged[Cdecl]<float, float, float, float, uint, float, void> Line;
        public delegate* unmanaged[Cdecl]<float, float, float, float, uint, float, float, int, void> Rect;
        public delegate* unmanaged[Cdecl]<float, float, float, uint, int, float, int, void> Circle;
        public delegate* unmanaged[Cdecl]<float, float, float, float, float, float, uint, float, int, void> Triangle;
        public delegate* unmanaged[Cdecl]<float*, uint, uint, float, int, int, void> Polyline;
        public delegate* unmanaged[Cdecl]<float, float, uint, float, uint, NativeStr, void> Text;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float*, float*, void> TextSize;
        public delegate* unmanaged[Cdecl]<ulong, float, float, float, float, float, float, float, float, uint, void> Image;
    }

    // ---- outlines (v2, 0.2.0-dev.30.3) ----
    public const uint OutlinePulse = 1;
    public const uint OutlineThroughWalls = 2;  // 0.2.0-dev.30.5 (kiln.render v3)
    public const uint OutlineNoShapes = 4;      // 0.2.0-dev.32.28 (kiln.render v9): no model shape is read for the request
    public const uint OutlineWaiting = 0, OutlineShown = 1, OutlineGame = 2, OutlineEnded = 3;

    /// <summary>KilnRenderOutline (24 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Outline
    {
        public uint Size, Rgba;
        public int Priority;
        public uint Flags, DurationMs, Reserved;
    }

    /// <summary>KilnRenderOutlineInfo (24 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct OutlineInfo
    {
        public uint Size, State, Reason, Entity, Group, Merged;
        public uint PositionOk, PositionStep;  // 0.2.0-dev.30.5 (56 bytes): a through-walls request's entity position
        public double X, Y, Z;
    }

    /// <summary>KilnRenderOutlineStatus (208 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct OutlineStatus
    {
        public uint Size;
        public byte Available, Installed, Staged, Setting;
        public uint Requests, Entities, Shown, Game, NoModel;
        public ulong Sets, Steps;
        public fixed byte Detail[160];
    }

    /// <summary>v2: v1's table and the five outline functions (an older kiln-core has v1's 112 bytes: <see cref="T2"/> is
    /// null then).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV2
    {
        public Table Base;
        public delegate* unmanaged[Cdecl]<ulong, uint, Outline*, ulong*, int> AddOutline;
        public delegate* unmanaged[Cdecl]<ulong, OutlineInfo*, int> GetOutlineInfo;
        public delegate* unmanaged[Cdecl]<ulong, int> RemoveOutline;
        public delegate* unmanaged[Cdecl]<ulong, int> ClearOutlines;
        public delegate* unmanaged[Cdecl]<OutlineStatus*, int> GetOutlineStatus;
    }

    /// <summary>v4 (0.2.0-dev.32.2): styled text appended at offset 152, after the v2/v3 table.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV4
    {
        public TableV2 Base;
        public delegate* unmanaged[Cdecl]<uint, float, float, byte*, float, uint, int> TextStyled;
    }

    // ---- mesh shapes of through-walls requests (v5, 0.2.0-dev.32.13) ----
    // kiln-game-value: not a game value: Kiln's own C ABI numbers (KILN_RENDER_SHAPE_* states)
    public const uint ShapeOk = 0, ShapeNone = 1, ShapeOff = 2, ShapeUnreadable = 3;

    /// <summary>KilnRenderOutlineShape (80 bytes): the pose of a through-walls request's model instance and its model's
    /// head (a keen::RenderModel as the game holds it).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct OutlineShape
    {
        public uint Size, State, Step, HeadBytes;
        public ulong ModelKey;
        public double X, Y, Z;
        public float Qx, Qy, Qz, Qw;
        public float Sx, Sy, Sz;
        public uint Reserved;
    }

    /// <summary>KilnRenderShapeStatus (184 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct ShapeStatus
    {
        public uint Size;
        public byte Available, R0, R1, R2;
        public uint Shapes, R3;
        public ulong Reads;
        public fixed byte Detail[160];
    }

    /// <summary>v5 (0.2.0-dev.32.13): outline_shape and outline_shape_status appended at 160.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV5
    {
        public TableV4 Base;
        public delegate* unmanaged[Cdecl]<ulong, OutlineShape*, void*, uint, int> GetOutlineShape;
        public delegate* unmanaged[Cdecl]<ShapeStatus*, int> GetShapeStatus;
    }

    /// <summary>The v5 table (mesh shapes), or null without its complete, non-null tail.</summary>
    public static TableV5* T5
    {
        get
        {
            var t = T;
            return t != null && t->Header.Version >= 5 && t->Header.Size >= (uint)sizeof(TableV5) &&
                ((TableV5*)t)->GetOutlineShape != null && ((TableV5*)t)->GetShapeStatus != null ? (TableV5*)t : null;
        }
    }

    /// <summary>kiln.render has the mesh-shape tail (since 0.2.0-dev.32.13).</summary>
    public static bool HasShapes => T5 != null;

    /// <summary>outline_shape_status: (true, "") when mesh shapes work here, else false and why.</summary>
    public static (bool Ok, string Why) ReadShapeStatus()
    {
        var t = T5;
        if (t == null) return (false, "kiln.render has no mesh shapes (older than 0.2.0-dev.32.13)");
        ShapeStatus s = default;
        s.Size = (uint)sizeof(ShapeStatus);
        if (t->GetShapeStatus(&s) != 0) return (false, "kiln.render did not answer its shape status");
        var n = 0;
        while (n < 160 && s.Detail[n] != 0) n++;
        var why = System.Text.Encoding.UTF8.GetString(s.Detail, n);
        return (s.Available != 0, s.Available != 0 ? "" : why.Length > 0 ? why : "mesh shapes are off (see kiln.log)");
    }

    // ---- render textures (v6, 0.2.0-dev.32.14) ----
    public const uint CaptureRepeat = 1, CaptureReadBack = 2, CaptureStop = 4;
    public const uint TexturePending = 1, TextureRepeating = 2, TextureCovered = 4, TexturePixels = 8;

    /// <summary>KilnRenderCapture (32 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Capture
    {
        public uint Size, Flags;
        public float X0, Y0, X1, Y1;
        public uint IntervalMs, Reserved;
    }

    /// <summary>KilnRenderTextureInfo (176 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TextureInfo
    {
        public uint Size, State, Reason, Width, Height, Format, Flags, Refusal;
        public ulong Captures, Frame;
        public fixed byte Detail[128];
    }

    /// <summary>KilnRenderTextureStatus (168 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TextureStatus
    {
        public uint Size, Available, Live, Pending;
        public ulong Bytes, Captures, Deferred;
        public fixed byte Detail[128];
    }

    /// <summary>v6 (0.2.0-dev.32.14): image_quad and the render-texture functions appended at offset 176, after v5's
    /// mesh shapes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV6
    {
        public TableV5 Base;
        public delegate* unmanaged[Cdecl]<ulong, float*, float*, uint, void> ImageQuad;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, ulong*, int> TextureCreate;
        public delegate* unmanaged[Cdecl]<ulong, Capture*, int> TextureCapture;
        public delegate* unmanaged[Cdecl]<ulong, TextureInfo*, int> TextureInfoOf;
        public delegate* unmanaged[Cdecl]<ulong, ulong*, int> TextureImage;
        public delegate* unmanaged[Cdecl]<ulong, byte*, nuint, nuint*, int> TextureRead;
        public delegate* unmanaged[Cdecl]<ulong, int> TextureRelease;
        public delegate* unmanaged[Cdecl]<ulong, int> TextureClear;
        public delegate* unmanaged[Cdecl]<TextureStatus*, int> GetTextureStatus;
    }

    // ---- world faces (v7, 0.2.0-dev.32.16) ----
    public const uint FacesHidden = 1, FacesCullBack = 2;

    /// <summary>KilnRenderFaceBatch (64 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct FaceBatch
    {
        public uint Size, Flags;
        public double X, Y, Z;
        public uint DepthMode;
        public float OccludedAlpha, DepthBias, DepthBiasRel;
        public int Priority;
        public uint R0, R1, R2;
    }

    /// <summary>KilnRenderFaceInfo (176 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct FaceInfo
    {
        public uint Size, State, Reason, Refusal, Faces, Drawn, WhyNot, Tested, Version, Reserved;
        public ulong Frame;
        public fixed byte Detail[128];
    }

    /// <summary>KilnRenderFacesStatus (312 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct FacesStatus
    {
        public uint Size, Available, Depth, DepthLive, Batches, Faces, Drawn, Budget, DepthWidth, DepthHeight;
        public ulong DepthFrames, Frames;
        public fixed byte Detail[128];
        public fixed byte DepthDetail[128];
    }

    /// <summary>v7 (0.2.0-dev.32.16): the world-face functions appended at offset 248, after v6's render textures.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV7
    {
        public TableV6 Base;
        public delegate* unmanaged[Cdecl]<ulong, FaceBatch*, WorldFace*, uint, ulong*, int> FacesCreate;
        public delegate* unmanaged[Cdecl]<ulong, WorldFace*, uint, int> FacesSet;
        public delegate* unmanaged[Cdecl]<ulong, FaceBatch*, int> FacesOptions;
        public delegate* unmanaged[Cdecl]<ulong, FaceInfo*, int> FacesInfo;
        public delegate* unmanaged[Cdecl]<ulong, int> FacesRelease;
        public delegate* unmanaged[Cdecl]<ulong, int> FacesClear;
        public delegate* unmanaged[Cdecl]<FacesStatus*, int> GetFacesStatus;
    }

    /// <summary>KilnRenderGpuFrames (168 bytes): the game's GPU frame clock.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct GpuFrames
    {
        public uint Size, Available;
        public ulong Next, Submitted, Completed;
        public uint FramesInFlight, Reserved;
        public fixed byte Detail[128];
    }

    /// <summary>v8 (0.2.0-dev.32.17): the GPU frame clock appended at offset 304, after v7's world faces.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableV8
    {
        public TableV7 Base;
        public delegate* unmanaged[Cdecl]<GpuFrames*, int> GetGpuFrames;
    }

    // Publish the completed lookup once; another thread must never observe "tried" before the pointer. A new Lazy (tests
    // only) looks again.
    private static Lazy<nint> _tableAddress = new(Lookup);
    private static nint Lookup() => (nint)Services.Get<Table>(Service, 1);
    public const string Service = "kiln.render";
    public static Table* T => (Table*)Volatile.Read(ref _tableAddress).Value;

    public static bool Available => T != null;

    /// <summary>The v2 table (outlines), or null without kiln.render or on a kiln-core with v1 only.</summary>
    public static TableV2* T2
    {
        get
        {
            var t = T;
            return t != null && t->Header.Size >= (uint)sizeof(TableV2) && ((TableV2*)t)->GetOutlineStatus != null ? (TableV2*)t : null;
        }
    }

    /// <summary>The v2 table is here (<see cref="T2"/> is not null).</summary>
    public static bool HasOutlines => T2 != null;
    /// <summary>kiln.render v3 (0.2.0-dev.30.5): through-walls requests and outline_info's position.</summary>
    public static bool HasThroughWalls => T2 != null && T->Header.Version >= 3;
    /// <summary>kiln.render v9 (0.2.0-dev.32.28): <see cref="OutlineNoShapes"/>, a through-walls request that skips the model
    /// shape's reads. A kiln-core before v9 refuses an unknown flag (INVALID_ARGUMENT): send it only when this is true.</summary>
    public static bool HasOutlineNoShapes => T2 != null && T->Header.Version >= 9;

    /// <summary>The v4 table (game text styles), or null without its complete, non-null tail.</summary>
    public static TableV4* T4
    {
        get
        {
            var t = T;
            return t != null && t->Header.Size >= (uint)sizeof(TableV4) && ((TableV4*)t)->TextStyled != null ? (TableV4*)t : null;
        }
    }

    /// <summary>kiln.render has the styled-text tail (since 0.2.0-dev.32.2).</summary>
    public static bool HasTextStyles => T4 != null;

    /// <summary>The v6 table (image_quad, render textures), or null without its complete, non-null tail. Probed apart
    /// from <see cref="T5"/>: each tail degrades on its own.</summary>
    public static TableV6* T6
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Version < 6 || t->Header.Size < (uint)sizeof(TableV6)) return null;
            var t6 = (TableV6*)t;
            return t6->ImageQuad != null && t6->TextureCreate != null && t6->TextureCapture != null &&
                t6->TextureInfoOf != null && t6->TextureImage != null && t6->TextureRead != null &&
                t6->TextureRelease != null && t6->TextureClear != null && t6->GetTextureStatus != null ? t6 : null;
        }
    }

    /// <summary>kiln.render has the v6 tail: image_quad and render textures (since 0.2.0-dev.32.14).</summary>
    public static bool HasImageQuad => T6 != null;

    /// <summary>The v7 table (world faces), or null without its complete, non-null tail. Probed apart from
    /// <see cref="T6"/>: each tail degrades on its own.</summary>
    public static TableV7* T7
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Version < 7 || t->Header.Size < (uint)sizeof(TableV7)) return null;
            var t7 = (TableV7*)t;
            return t7->FacesCreate != null && t7->FacesSet != null && t7->FacesOptions != null && t7->FacesInfo != null &&
                t7->FacesRelease != null && t7->FacesClear != null && t7->GetFacesStatus != null ? t7 : null;
        }
    }

    /// <summary>kiln.render has the v7 tail: world faces (since 0.2.0-dev.32.16).</summary>
    public static bool HasFaces => T7 != null;

    /// <summary>The v8 table (the GPU frame clock), or null without its non-null tail. Probed apart from <see cref="T7"/>:
    /// each tail degrades on its own.</summary>
    public static TableV8* T8
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Version < 8 || t->Header.Size < (uint)sizeof(TableV8)) return null;
            var t8 = (TableV8*)t;
            return t8->GetGpuFrames != null ? t8 : null;
        }
    }

    /// <summary>kiln.render has the v8 tail: the GPU frame clock (since 0.2.0-dev.32.17).</summary>
    public static bool HasGpuFrames => T8 != null;

    /// <summary>gpu_frames, or null without the v8 table or when it fails.</summary>
    public static GpuFrames? ReadGpuFrames()
    {
        var t = T8;
        if (t == null) return null;
        GpuFrames g = default;
        g.Size = (uint)sizeof(GpuFrames);
        return t->GetGpuFrames(&g) == 0 ? g : null;
    }

    /// <summary>faces_status, or null without the v7 table or when it fails.</summary>
    public static FacesStatus? ReadFacesStatus()
    {
        var t = T7;
        if (t == null) return null;
        FacesStatus s = default;
        s.Size = (uint)sizeof(FacesStatus);
        return t->GetFacesStatus(&s) == 0 ? s : null;
    }

    /// <summary>texture_status, or null without the v6 table or when it fails.</summary>
    public static TextureStatus? ReadTextureStatus()
    {
        var t = T6;
        if (t == null) return null;
        TextureStatus s = default;
        s.Size = (uint)sizeof(TextureStatus);
        return t->GetTextureStatus(&s) == 0 ? s : null;
    }

    /// <summary>A NUL-terminated UTF-8 detail of <paramref name="max"/> bytes at most.</summary>
    public static string Text(byte* p, int max)
    {
        var n = 0;
        while (n < max && p[n] != 0) n++;
        return System.Text.Encoding.UTF8.GetString(p, n);
    }

    /// <summary>outline_status, or null without the v2 table or when it fails.</summary>
    public static OutlineStatus? ReadOutlineStatus()
    {
        var t = T2;
        if (t == null) return null;
        OutlineStatus s = default;
        s.Size = (uint)sizeof(OutlineStatus);
        return t->GetOutlineStatus(&s) == 0 ? s : null;
    }

    /// <summary>The status' detail text ("" when all works).</summary>
    public static string DetailOf(in OutlineStatus s)
    {
        fixed (byte* p = s.Detail)
        {
            var n = 0;
            while (n < 160 && p[n] != 0) n++;
            return System.Text.Encoding.UTF8.GetString(p, n);
        }
    }

    internal static void ResetForTests() => Volatile.Write(ref _tableAddress, new Lazy<nint>(Lookup));

    public static Camera ReadCamera()
    {
        Camera c = default;
        c.Size = (uint)sizeof(Camera);
        if (T != null) T->GetCamera(&c);
        return c;
    }

    public static Status? ReadStatus()
    {
        if (T == null) return null;
        Status s = default;
        s.Size = (uint)sizeof(Status);
        return T->GetStatus(&s) == 0 ? s : null;
    }
}
