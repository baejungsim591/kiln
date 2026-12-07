// SPDX-License-Identifier: MIT
// Ui.World.Outline (0.2.0-dev.30.3, GitHub issue #111) against a fake kiln.render v2 table: the options' checks, the request
// as kiln.render gets it (colour, pulse, priority, duration), State and Reason read from outline_info, Dispose and
// ClearOutlines, the mod's unload, the error rule, and a v1 table (no outlines) as unavailable. The native rules (groups,
// priority, the game's highlight) are kiln.render's own host test.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Kiln;
using Kiln.FakeUi;
using Xunit;

namespace WorldOutlineTestSuite;

internal static unsafe class FakeRender
{
    public static RenderNative.TableV2* Table;
    public static readonly List<(ulong Owner, uint Entity, RenderNative.Outline Opts, ulong Handle)> Added = [];
    public static readonly Dictionary<ulong, (ulong Owner, RenderNative.OutlineInfo Info)> Infos = [];
    public static readonly List<ulong> Removed = [];
    public static readonly List<ulong> Cleared = [];
    public static int AddRc;
    public static string Detail = "";
    public static ulong NextHandle = 700;

    public static void Install(bool v2 = true)
    {
        Free();
        Table = (RenderNative.TableV2*)NativeMemory.AllocZeroed((nuint)sizeof(RenderNative.TableV5));
        Table->Base.Header = new ServiceHeader
        {
            Size = v2 ? (uint)sizeof(RenderNative.TableV2) : (uint)sizeof(RenderNative.Table), Version = v2 ? 2u : 1u,
        };
        Table->Base.GetStatus = &Status;
        if (v2)
        {
            Table->AddOutline = &Add;
            Table->GetOutlineInfo = &Info;
            Table->RemoveOutline = &Remove;
            Table->ClearOutlines = &Clear;
            Table->GetOutlineStatus = &OutlineStatus;
        }
        Added.Clear();
        Infos.Clear();
        Removed.Clear();
        Cleared.Clear();
        AddRc = 0;
        Detail = "";
        NextHandle = 700;
    }

    public static void Free()
    {
        if (Table != null) NativeMemory.Free(Table);
        Table = null;
    }

    public static void Set(ulong handle, uint state, uint reason, uint merged = 0)
    {
        var (owner, info) = Infos[handle];
        info.State = state;
        info.Reason = reason;
        info.Merged = merged;
        info.Group = state == RenderNative.OutlineShown ? 4u : 0u;
        Infos[handle] = (owner, info);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Status(RenderNative.Status* s) => 3;  // the camera is not this test's

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Add(ulong owner, uint entity, RenderNative.Outline* o, ulong* h)
    {
        if (AddRc != 0) return AddRc;
        if (owner == 0 || entity == 0 || o == null || o->Size < 24 || (o->Rgba & 0xFF) == 0 || o->Reserved != 0 ||
            (o->Flags & ~(Table->Base.Header.Version >= 9 ? 7u : Table->Base.Header.Version >= 3 ? 3u : 1u)) != 0)
            return 1;  // v3 (0.2.0-dev.30.5) takes THROUGH_WALLS, v9 (0.2.0-dev.32.28) NO_SHAPES; an older core refuses an unknown flag
        var handle = NextHandle++;
        Added.Add((owner, entity, *o, handle));
        Infos[handle] = (owner, new RenderNative.OutlineInfo { Size = 24, State = 0, Reason = 1, Entity = entity });
        *h = handle;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Info(ulong h, RenderNative.OutlineInfo* o)
    {
        if (!Infos.TryGetValue(h, out var e)) return 2;
        *o = e.Info;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Remove(ulong h)
    {
        if (!Infos.TryGetValue(h, out var e)) return 2;
        Removed.Add(h);
        e.Info.State = 3;
        e.Info.Reason = 16;
        Infos[h] = e;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Clear(ulong owner)
    {
        Cleared.Add(owner);
        foreach (var h in Infos.Where(kv => kv.Value.Owner == owner).Select(kv => kv.Key).ToArray()) Infos.Remove(h);
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OutlineStatus(RenderNative.OutlineStatus* s)
    {
        var bytes = Encoding.UTF8.GetBytes(Detail);
        for (var i = 0; i < bytes.Length && i < 159; i++) s->Detail[i] = bytes[i];
        return 0;
    }

    public sealed class Backend(HashSet<string> features, bool withTable = true, bool withUi = false) : IKilnBackend
    {
        public string Version => "test";
        public bool IsTickThread => true;
        public bool HasFeature(string name) => features.Contains(name);
        public void Log(ulong owner, LogLevel level, string text) { }
        public nint Service(string name, uint minVersion) => name == "kiln.render" && withTable ? (nint)Table :
            name == "kiln.ui" && withUi ? (nint)FakeUiTable.Table : 0;
        public ulong OwnerCreate(string id) => 99;
    }
}

[Collection(UiSerial.Name)]
public sealed unsafe class WorldOutlineTests : IDisposable
{
    private readonly IKilnBackend _previous;
    private static readonly HashSet<string> Rows = [Ui.World.OutlineCapability];
    private static readonly EntityId Chest = new(4100);

    public WorldOutlineTests()
    {
        _previous = Backend.Current;
        FakeRender.Install();
        Use(new FakeRender.Backend(Rows));
    }

    private static void Use(IKilnBackend b)
    {
        Backend.Current = b;
        RenderNative.ResetForTests();
        UiNative.ResetForTests();
        WorldOutlines.ResetForTests();
    }

    public void Dispose()
    {
        WorldOutlines.ResetForTests();
        Backend.Current = _previous;
        RenderNative.ResetForTests();
        UiNative.ResetForTests();
        FakeRender.Free();
        FakeUiTable.Free();
    }

    private static ModContext NewMod(ulong owner) => HostAccess.CreateContext(
        new ModInfo("outline-" + Guid.NewGuid().ToString("N"), "Outline test", "1.0.0", Path.GetTempPath()), owner, Path.GetTempPath());

    private static T As<T>(ModContext mod, Func<T> call)
    {
        var previous = HostAccess.Current;
        HostAccess.Current = mod;
        try { return call(); }
        finally { HostAccess.Current = previous; }
    }

    [Fact]
    public void Options_check_their_duration_and_default_to_gold()
    {
        var o = new OutlineOptions();
        Assert.Equal(new Color(255, 196, 64, 255), o.Color);
        Assert.Equal(Ui.World.DefaultOutlineColor, o.Color);
        Assert.Equal((false, 0, (TimeSpan?)null, 0u), (o.Pulse, o.Priority, o.Duration, o.DurationMs));
        Assert.Throws<ArgumentOutOfRangeException>(() => new OutlineOptions { Duration = TimeSpan.Zero });
        Assert.Throws<ArgumentOutOfRangeException>(() => new OutlineOptions { Duration = TimeSpan.FromSeconds(-1) });
        Assert.Throws<ArgumentOutOfRangeException>(() => new OutlineOptions { Duration = TimeSpan.FromMilliseconds(uint.MaxValue + 1.0) });
        Assert.Throws<ArgumentOutOfRangeException>(() => o with { Duration = TimeSpan.MaxValue });
        Assert.Equal(1u, new OutlineOptions { Duration = TimeSpan.FromTicks(1) }.DurationMs);  // a part of a millisecond is one, never "until removed"
        Assert.Equal(uint.MaxValue, new OutlineOptions { Duration = TimeSpan.FromMilliseconds(uint.MaxValue) }.DurationMs);
        Assert.Equal(8000u, (o with { Duration = TimeSpan.FromSeconds(8) }).DurationMs);
    }

    [Fact]
    public void Entity_zero_and_an_invisible_colour_are_ArgumentExceptions()
    {
        Assert.Throws<ArgumentException>(() => Ui.World.Outline(EntityId.None));
        Assert.Throws<ArgumentException>(() => Ui.World.Outline(Chest, new OutlineOptions { Color = Color.Green.WithAlpha(0) }));
        Assert.Empty(FakeRender.Added);
    }

    [Fact]
    public void Outline_sends_the_request_and_Dispose_removes_it_once()
    {
        Assert.True(Ui.World.OutlinesAvailable);
        var outline = Ui.World.Outline(Chest, new OutlineOptions
        {
            Color = Color.Green, Pulse = true, Priority = 3, Duration = TimeSpan.FromSeconds(8),
        });
        var (owner, entity, opts, handle) = Assert.Single(FakeRender.Added);
        Assert.NotEqual(0ul, owner);  // Kiln.Ui's own owner: no mod called
        Assert.Equal(Chest.Value, entity);
        Assert.Equal((24u, Color.Green.Rgba, 3, RenderNative.OutlinePulse, 8000u, 0u),
            (opts.Size, opts.Rgba, opts.Priority, opts.Flags, opts.DurationMs, opts.Reserved));
        Assert.Equal((Chest, Color.Green), (outline.Entity, outline.Options.Color));
        Assert.Equal((OutlineState.Waiting, OutlineReason.Pending, true), (outline.State, outline.Reason, outline.Active));
        Assert.Equal(1, WorldOutlines.LiveCount);

        outline.Dispose();
        outline.Dispose();
        Assert.Equal([handle], FakeRender.Removed);
        Assert.Equal((OutlineState.Ended, OutlineReason.Removed, false), (outline.State, outline.Reason, outline.Active));
        Assert.Equal(0, WorldOutlines.LiveCount);
    }

    [Fact]
    public void ThroughWalls_asks_kiln_render_v3_for_the_position_and_refuses_an_older_one()
    {
        // 0.2.0-dev.30.5 (GitHub issue 111 follow-up): KILN_RENDER_OUTLINE_THROUGH_WALLS, outline_info's position (56 bytes)
        Assert.Equal(56, sizeof(RenderNative.OutlineInfo));
        Assert.Equal(32, (int)Marshal.OffsetOf<RenderNative.OutlineInfo>(nameof(RenderNative.OutlineInfo.X)));
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        using (var o = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true }))
        {
            Assert.Equal(RenderNative.OutlineThroughWalls, FakeRender.Added[^1].Opts.Flags);
            Assert.True(o.Options.ThroughWalls);
            Assert.Single(WorldOutlines.LiveThroughWalls());
        }
        Assert.Empty(WorldOutlines.LiveThroughWalls());
        FakeRender.Table->Base.Header.Version = 2;
        UiCaps.Rows.Refresh();
        var e = Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Pulse = true }));
        Assert.Equal(Ui.World.ThroughWallsCapability, e.Capability);
        Assert.Equal(CapabilityReason.ServiceOlder, Capabilities.Get(e.Capability).Reason);
        Assert.Single(FakeRender.Added); // no silent fallback request
        using (Ui.World.Outline(Chest, new OutlineOptions { Pulse = true }))
            Assert.Equal(RenderNative.OutlinePulse, FakeRender.Added[^1].Opts.Flags);
        Assert.False(new OutlineOptions().ThroughWalls);
    }

    [Theory]
    [InlineData(9u, SilhouetteShape.Box, true, true)]    // a core that has the flag: a Box silhouette needs no model shape
    [InlineData(9u, SilhouetteShape.Auto, true, false)]  // Auto may use the model's shape
    [InlineData(9u, SilhouetteShape.Mesh, true, false)]  // Mesh needs it
    [InlineData(9u, SilhouetteShape.Box, false, false)]  // no through-walls request: no shape was ever read for it
    [InlineData(10u, SilhouetteShape.Box, true, true)]   // later cores keep it
    [InlineData(8u, SilhouetteShape.Box, true, false)]   // an older core refuses an unknown flag: it is not sent
    [InlineData(5u, SilhouetteShape.Box, true, false)]
    [InlineData(3u, SilhouetteShape.Box, true, false)]
    public void A_Box_silhouette_skips_the_model_read_only_where_kiln_render_v9_takes_the_flag(
        uint version, SilhouetteShape shape, bool throughWalls, bool expectFlag)
    {
        // 0.2.0-dev.32.28 (outline-box-skip): KILN_RENDER_OUTLINE_NO_SHAPES, kiln.render v9. The fake refuses an unknown flag
        // as an older kiln-core does (INVALID_ARGUMENT, an ArgumentException here), so a request that was accepted was not sent it.
        Assert.Equal(4u, RenderNative.OutlineNoShapes);
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability, Ui.World.MeshSilhouetteCapability]);
        InstallMeshTable();
        FakeRender.Table->Base.Header.Version = version;
        UiCaps.Rows.Refresh();
        Assert.Equal(version >= 9, RenderNative.HasOutlineNoShapes);
        using var o = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = throughWalls, Silhouette = shape, Pulse = true });
        var flags = RenderNative.OutlinePulse | (throughWalls ? RenderNative.OutlineThroughWalls : 0) |
                    (expectFlag ? RenderNative.OutlineNoShapes : 0);
        Assert.Equal(flags, FakeRender.Added[^1].Opts.Flags);
        if (!throughWalls || shape != SilhouetteShape.Box) return;
        // the box is drawn as before, with or without the flag: it needs the entity's position only
        Position(o.Handle, RenderNative.OutlineShown, 0);
        DrawSilhouettes();
        Assert.Equal(3, _silhouettePolylines);
        Assert.Equal((SilhouetteShape.Box, SilhouetteReason.None), (o.SilhouetteShown, o.SilhouetteReason));
    }

    [Fact]
    public void Which_requests_carry_the_flag_is_per_request_not_per_entity()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        FakeRender.Table->Base.Header.Version = 9;
        using var box = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Silhouette = SilhouetteShape.Box });
        using var auto = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Priority = 2 });
        using var plain = Ui.World.Outline(Chest, new OutlineOptions { Silhouette = SilhouetteShape.Box });
        Assert.Equal(
            [RenderNative.OutlineThroughWalls | RenderNative.OutlineNoShapes, RenderNative.OutlineThroughWalls, 0u],
            FakeRender.Added.Select(a => a.Opts.Flags));
    }

    [Fact]
    public void A_default_outline_is_gold_steady_and_until_removed()
    {
        using var outline = Ui.World.Outline(Chest);
        var opts = Assert.Single(FakeRender.Added).Opts;
        Assert.Equal((new Color(255, 196, 64).Rgba, 0, 0u, 0u), (opts.Rgba, opts.Priority, opts.Flags, opts.DurationMs));
    }

    [Fact]
    public void State_reason_and_shared_colour_are_read_from_outline_info()
    {
        var outline = Ui.World.Outline(Chest);
        var h = outline.Handle;
        FakeRender.Set(h, RenderNative.OutlineShown, 0, merged: 1);
        Assert.Equal((OutlineState.Shown, OutlineReason.None, true), (outline.State, outline.Reason, outline.ColorShared));
        FakeRender.Set(h, RenderNative.OutlineWaiting, 2);
        Assert.Equal((OutlineState.Waiting, OutlineReason.Outshone, false), (outline.State, outline.Reason, outline.ColorShared));
        FakeRender.Set(h, RenderNative.OutlineGame, 0);
        Assert.Equal(OutlineState.GameHighlight, outline.State);
        FakeRender.Set(h, RenderNative.OutlineWaiting, 4);
        Assert.Equal(OutlineReason.SwitchedOff, outline.Reason);
        FakeRender.Set(h, RenderNative.OutlineEnded, 17);  // the chest despawned
        Assert.Equal((OutlineState.Ended, OutlineReason.Despawned), (outline.State, outline.Reason));
        Assert.Equal(0, WorldOutlines.LiveCount);  // ended there: nothing held
        outline.Dispose();
        Assert.Empty(FakeRender.Removed);
        Assert.Equal(OutlineReason.Despawned, outline.Reason);
    }

    [Fact]
    public void Dispose_of_an_outline_that_ended_there_keeps_its_reason()
    {
        var outline = Ui.World.Outline(Chest, new OutlineOptions { Duration = TimeSpan.FromSeconds(1) });
        FakeRender.Set(outline.Handle, RenderNative.OutlineEnded, 19);
        outline.Dispose();
        Assert.Equal((OutlineState.Ended, OutlineReason.Expired), (outline.State, outline.Reason));
    }

    [Fact]
    public void The_enums_are_the_native_values()
    {
        Assert.Equal([0, 1, 2, 3], Enum.GetValues<OutlineState>().Select(v => (int)v));
        Assert.Equal(["Waiting", "Shown", "GameHighlight", "Ended"], Enum.GetNames<OutlineState>());
        var reasons = new Dictionary<OutlineReason, int>
        {
            [OutlineReason.None] = 0, [OutlineReason.Pending] = 1, [OutlineReason.Outshone] = 2, [OutlineReason.NoModel] = 3,
            [OutlineReason.SwitchedOff] = 4, [OutlineReason.Removed] = 16, [OutlineReason.Despawned] = 17,
            [OutlineReason.WorldEnded] = 18, [OutlineReason.Expired] = 19, [OutlineReason.ModUnloaded] = 20, [OutlineReason.Failed] = 21,
        };
        Assert.Equal(reasons.Count, Enum.GetValues<OutlineReason>().Length);
        foreach (var (r, v) in reasons) Assert.Equal(v, (int)r);
        Assert.Equal(24, sizeof(RenderNative.Outline));
        Assert.Equal(56, sizeof(RenderNative.OutlineInfo));  // the position appended in 0.2.0-dev.30.5
        Assert.Equal(208, sizeof(RenderNative.OutlineStatus));
        Assert.Equal(112, sizeof(RenderNative.Table));
        Assert.Equal(152, sizeof(RenderNative.TableV2));
    }

    [Fact]
    public void A_handle_kiln_render_forgot_reads_as_ended()
    {
        var outline = Ui.World.Outline(Chest);
        FakeRender.Infos.Remove(outline.Handle);
        Assert.Equal((OutlineState.Ended, OutlineReason.Removed), (outline.State, outline.Reason));
        outline.Dispose();
        Assert.Empty(FakeRender.Removed);
    }

    [Fact]
    public void A_v1_table_no_table_or_an_off_row_is_KilnUnavailable()
    {
        FakeRender.Install(v2: false);
        Use(new FakeRender.Backend(Rows));
        Assert.False(Ui.World.OutlinesAvailable);
        var e = Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest));
        Assert.Equal(Ui.World.OutlineCapability, e.Capability);
        Ui.World.ClearOutlines();  // never throws
        Assert.Equal(CapabilityReason.ServiceOlder, Capabilities.Get(Ui.World.OutlineCapability).Reason);

        Use(new FakeRender.Backend(Rows, withTable: false));
        Assert.False(Ui.World.OutlinesAvailable);
        Assert.Equal(Ui.World.OutlineCapability, Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest)).Capability);

        FakeRender.Install();
        Use(new FakeRender.Backend([]));
        Assert.False(Ui.World.OutlinesAvailable);
        Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest));
        Assert.Empty(FakeRender.Added);
    }

    [Fact]
    public void Native_refusals_throw_and_keep_nothing()
    {
        FakeRender.AddRc = 3;
        FakeRender.Detail = "feature ui.world_outline is off";
        var e = Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest));
        Assert.Contains("feature ui.world_outline is off", e.Message);
        FakeRender.AddRc = 5;
        Assert.Throws<InvalidOperationException>(() => Ui.World.Outline(Chest));
        FakeRender.AddRc = 1;
        Assert.Throws<ArgumentException>(() => Ui.World.Outline(Chest));
        Assert.Equal(0, WorldOutlines.LiveCount);
    }

    [Fact]
    public void ClearOutlines_ends_the_calling_mods_outlines_only()
    {
        var a = NewMod(72);
        var b = NewMod(73);
        var a1 = As(a, () => Ui.World.Outline(Chest));
        var a2 = As(a, () => Ui.World.Outline(new EntityId(4101), new OutlineOptions { Color = Color.Cyan }));
        var b1 = As(b, () => Ui.World.Outline(Chest, new OutlineOptions { Priority = 5 }));
        Assert.Equal([72ul, 72ul, 73ul], FakeRender.Added.Select(x => x.Owner));
        As(a, () => { Ui.World.ClearOutlines(); return 0; });
        Assert.Equal([72ul], FakeRender.Cleared);
        Assert.Equal((OutlineState.Ended, OutlineReason.Removed), (a1.State, a1.Reason));
        Assert.Equal((OutlineState.Ended, OutlineReason.Removed), (a2.State, a2.Reason));
        Assert.True(b1.Active);
        Assert.Equal(1, WorldOutlines.LiveCount);
        a1.Dispose();
        Assert.DoesNotContain(FakeRender.Added[0].Handle, FakeRender.Removed.Skip(2));  // ended already: no second remove
    }

    [Fact]
    public void A_mods_unload_ends_its_outlines_and_clears_its_owner()
    {
        var mod = NewMod(72);
        var outline = As(mod, () => Ui.World.Outline(Chest, new OutlineOptions { Pulse = true }));
        mod.Retire();
        Assert.Contains(72ul, FakeRender.Cleared);
        Assert.Equal((OutlineState.Ended, OutlineReason.ModUnloaded, false), (outline.State, outline.Reason, outline.Active));
        var removed = FakeRender.Removed.Count;
        outline.Dispose();  // after the unload: a no-op
        Assert.Equal(removed, FakeRender.Removed.Count);
        Assert.Equal(0, WorldOutlines.LiveCount);
        Assert.Throws<InvalidOperationException>(() => As(mod, () => Ui.World.Outline(Chest)));
    }
    private static int _silhouettePolylines;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SilhouetteStatus(RenderNative.Status* s) { s->Camera = 1; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SilhouetteOffline(RenderNative.Status* s) => 3;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SilhouetteCamera(RenderNative.Camera* c)
    {
        *c = new() { Size = (uint)sizeof(RenderNative.Camera), Valid = 1, Available = 1, Qw = 1, FovY = MathF.PI / 3 };
        return 0;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void SilhouettePolyline(float* xy, uint count, uint color, float width, int closed, int filled) => _silhouettePolylines++;
    private static void DrawSilhouettes() => typeof(ThroughWalls).GetMethod("Draw",
        System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!.Invoke(null,
        [new UiDraw { Frame = new UiNative.Frame { Width = 1920, Height = 1080, DpiScale = 1 } }]);
    private static void PrepareSilhouettes(HashSet<string> rows)
    {
        FakeUiTable.Install();
        if (rows.Contains(Ui.World.ThroughWallsCapability)) rows.Add("render.camera");
        Use(new FakeRender.Backend(rows, withUi: true));
        FakeRender.Table->Base.Header.Version = 3;
        FakeRender.Table->Base.GetStatus = &SilhouetteStatus;
        FakeRender.Table->Base.GetCamera = &SilhouetteCamera;
        FakeRender.Table->Base.Polyline = &SilhouettePolyline;
        _silhouettePolylines = 0;
    }
    private static void Position(ulong handle, uint state, uint reason)
    {
        FakeRender.Set(handle, state, reason);
        var (owner, info) = FakeRender.Infos[handle];
        info.PositionOk = 1; info.Z = 10;
        FakeRender.Infos[handle] = (owner, info);
    }

    [Theory]
    [InlineData(0u, 4u, true)] // setting off
    [InlineData(0u, 2u, true)] // another priority winner
    [InlineData(0u, 1u, true)] // pending the next step
    [InlineData(0u, 3u, true)] // no model
    [InlineData(2u, 0u, true)] // the game's or another tool's highlight wins
    [InlineData(1u, 0u, false)] // capability lost after the request
    public void Silhouettes_respect_native_policy_winner_and_capability(uint state, uint reason, bool capability)
    {
        HashSet<string> rows = [Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability];
        PrepareSilhouettes(rows);
        using var outline = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true });
        Position(outline.Handle, state, reason);
        if (!capability) Capabilities.Report(Ui.World.ThroughWallsCapability, CapabilityState.Unavailable, CapabilityReason.Policy, "silhouettes switched off by the test");
        DrawSilhouettes();
        Assert.Equal(0, _silhouettePolylines);
    }

    [Fact]
    public void Silhouettes_draw_only_the_native_winner_and_can_resume()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        using var low = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true });
        using var high = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Priority = 5 });
        Position(low.Handle, RenderNative.OutlineWaiting, (uint)OutlineReason.Outshone);
        Position(high.Handle, RenderNative.OutlineShown, 0);
        DrawSilhouettes();
        Assert.Equal(3, _silhouettePolylines); // one halo, one fill and one edge (0.2.0-dev.32.13), not two requests
        Position(high.Handle, RenderNative.OutlineWaiting, (uint)OutlineReason.SwitchedOff);
        DrawSilhouettes();
        Assert.Equal(3, _silhouettePolylines);
        Position(high.Handle, RenderNative.OutlineShown, 0);
        DrawSilhouettes();
        Assert.Equal(6, _silhouettePolylines);
    }

    [Fact]
    public void Mesh_silhouettes_are_refused_without_their_row_and_Auto_draws_the_box_with_the_reason()
    {
        // 0.2.0-dev.32.13: kiln.render v3 here (no shapes): the row ui.world_outline.mesh is not on
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        Assert.False(Ui.World.MeshSilhouettesAvailable);
        var e = Assert.Throws<KilnUnavailableException>(() =>
            Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Silhouette = SilhouetteShape.Mesh }));
        Assert.Equal(Ui.World.MeshSilhouetteCapability, e.Capability);
        Assert.Throws<ArgumentException>(() =>
            Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, Silhouette = (SilhouetteShape)7 }));
        using (var plain = Ui.World.Outline(Chest, new OutlineOptions { Silhouette = SilhouetteShape.Mesh }))  // no effect without ThroughWalls
            Assert.Equal((null, SilhouetteReason.NotThroughWalls), (plain.SilhouetteShown, plain.SilhouetteReason));
        using var auto = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true, GlowIntensity = 0.5f });
        Assert.Equal((null, SilhouetteReason.OutlineNotShown), (auto.SilhouetteShown, auto.SilhouetteReason));
        Position(auto.Handle, RenderNative.OutlineShown, 0);
        DrawSilhouettes();
        Assert.Equal(3, _silhouettePolylines);
        Assert.Equal((SilhouetteShape.Box, SilhouetteReason.MeshUnavailable), (auto.SilhouetteShown, auto.SilhouetteReason));
        auto.Dispose();
        Assert.Equal((null, SilhouetteReason.OutlineNotShown), (auto.SilhouetteShown, auto.SilhouetteReason));
    }

    [Fact]
    public void GlowIntensity_is_above_zero_and_at_most_one()
    {
        Assert.Equal((1f, SilhouetteShape.Auto), (new OutlineOptions().GlowIntensity, new OutlineOptions().Silhouette));
        Assert.Equal(0.25f, new OutlineOptions { GlowIntensity = 0.25f }.GlowIntensity);
        foreach (var bad in new[] { 0f, -1f, 1.01f, float.NaN })
            Assert.Throws<ArgumentOutOfRangeException>(() => new OutlineOptions { GlowIntensity = bad });
        Assert.Equal(80, sizeof(RenderNative.OutlineShape));
        Assert.Equal(184, sizeof(RenderNative.ShapeStatus));
        Assert.Equal(176, sizeof(RenderNative.TableV5));
        Assert.Equal([0, 1, 2], Enum.GetValues<SilhouetteShape>().Select(v => (int)v));
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int MeshStatus(RenderNative.ShapeStatus* s) { s->Available = 1; return 0; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int MeshShape(ulong h, RenderNative.OutlineShape* s, void* head, uint cap)
    {
        s->State = RenderNative.ShapeOk;
        s->ModelKey = h;
        s->HeadBytes = 352 + 56;
        s->Z = 10; s->Qw = 1; s->Sx = s->Sy = s->Sz = 1;
        if (head != null)
        {
            var bytes = new Span<byte>(head, (int)cap);
            bytes.Clear();
            void U(int at, uint v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(new Span<byte>((byte*)head + at, 4), v);
            void F(int at, float v) => U(at, BitConverter.SingleToUInt32Bits(v));
            F(64, 1); F(68, 1); F(72, 1);
            U(108, 352 - 108); U(112, 1); U(272, 8);
            U(352 + 20, 1); bytes[352 + 55] = 1;  // a single support point: cannot draw a mesh hull
        }
        return 0;
    }
    private static void InstallMeshTable()
    {
        FakeRender.Table->Base.Header.Size = (uint)sizeof(RenderNative.TableV5);
        FakeRender.Table->Base.Header.Version = 5;
        var t = (RenderNative.TableV5*)FakeRender.Table;
        t->GetShapeStatus = &MeshStatus;
        t->GetOutlineShape = &MeshShape;
        typeof(MeshShapes).GetField("_layout", System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!
            .SetValue(null, new MeshLayout(352, 64, 68, 72, 76, 80, 84, 108, 116, 272, 16, 320, 56, 20, 40, 55, 1, 12, 0, 4));
    }

    [Fact]
    public void An_incomplete_v5_tail_degrades_to_service_older()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability, Ui.World.MeshSilhouetteCapability]);
        InstallMeshTable();
        ((RenderNative.TableV5*)FakeRender.Table)->GetOutlineShape = null;
        Assert.False(RenderNative.HasShapes);
        Assert.Equal(CapabilityReason.ServiceOlder, UiCaps.MeshSilhouettesState().Reason);
    }

    [Fact]
    public void Auto_keeps_the_box_when_a_decoded_shape_cannot_form_a_hull()
    {
        MeshShapes.ResetForTests();
        try
        {
            PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability, Ui.World.MeshSilhouetteCapability]);
            InstallMeshTable();
            MeshShapes.ReadBlob = _ => new byte[8];
            using var o = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true });
            Position(o.Handle, 1, 0);
            DrawSilhouettes();  // queues the decode
            Assert.True(SpinWait.SpinUntil(() => MeshShapes.TryShape(o.Handle, out _, out _, out _), 5000));
            _silhouettePolylines = 0;
            DrawSilhouettes();
            Assert.Equal(3, _silhouettePolylines);
            Assert.Equal(SilhouetteShape.Box, o.SilhouetteShown);
        }
        finally { MeshShapes.ResetForTests(); }
    }

    [Fact]
    public void Decode_work_is_bounded_and_idle_discards_queued_models()
    {
        MeshShapes.ResetForTests();
        using var entered = new ManualResetEventSlim();
        using var release = new ManualResetEventSlim();
        using var drained = new ManualResetEventSlim();
        var reads = 0;
        try
        {
            PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability, Ui.World.MeshSilhouetteCapability]);
            InstallMeshTable();
            MeshShapes.ReadBlob = _ =>
            {
                Interlocked.Increment(ref reads);
                entered.Set();
                release.Wait(TimeSpan.FromSeconds(10));
                drained.Set();
                return new byte[8];
            };
            for (ulong h = 1; h <= MeshShapes.MaxModels + 16; h++) MeshShapes.TryShape(h, out _, out _, out _);
            Assert.True(entered.Wait(TimeSpan.FromSeconds(5)));
            Assert.False(SpinWait.SpinUntil(() => Volatile.Read(ref reads) > 1, 200));
            // No live through-walls requests: unloading the last mod/world must cancel the queue, without joining it.
            ThroughWalls.StopIfIdle();
            release.Set();
            Assert.True(drained.Wait(TimeSpan.FromSeconds(5)));
            Assert.False(SpinWait.SpinUntil(() => Volatile.Read(ref reads) > 1, 200));
        }
        finally { release.Set(); MeshShapes.ResetForTests(); }
    }

    [Fact]
    public void Silhouette_support_tolerates_a_table_without_an_optional_status_probe()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        FakeUiTable.Table->Base.Base.Base.Status = null;
        Assert.True(UiCaps.ThroughWallsState().Ok);
    }

    [Fact]
    public void Silhouette_support_is_refused_when_overlay_drawing_is_explicitly_off()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        FakeUiTable.StatusError = "the overlay's drawing is off: disabled by the player";
        var state = UiCaps.ThroughWallsState();
        Assert.False(state.Ok);
        Assert.Equal(CapabilityReason.Faulted, state.Reason);
        Assert.Equal(FakeUiTable.StatusError, state.Why);
    }

    [Fact]
    public void An_unavailable_silhouette_is_refused_with_its_capability_reason()
    {
        PrepareSilhouettes([Ui.World.OutlineCapability]);
        Assert.False(Ui.World.ThroughWallsAvailable);
        var e = Assert.Throws<KilnUnavailableException>(() => Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true }));
        Assert.Equal(Ui.World.ThroughWallsCapability, e.Capability);
        Assert.Contains(Capabilities.Why(Ui.World.ThroughWallsCapability), e.Message);
        Assert.Empty(FakeRender.Added);
        Assert.Equal(0, WorldOutlines.LiveCount);
        Assert.False(ThroughWalls.Drawing);
        using var plain = Ui.World.Outline(Chest); // the normal highlight is still available
    }

    [Theory]
    [InlineData(false, OutlineReason.Expired, true)]
    [InlineData(false, OutlineReason.Despawned, true)]
    [InlineData(false, OutlineReason.WorldEnded, true)]
    [InlineData(true, OutlineReason.Removed, true)]
    [InlineData(false, OutlineReason.Expired, false)]
    [InlineData(true, OutlineReason.Removed, false)]
    public void Ended_or_forgotten_silhouettes_retire_without_a_mod_state_read(bool missing, OutlineReason reason, bool canDraw)
    {
        HashSet<string> rows = [Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability];
        PrepareSilhouettes(rows);
        var outline = Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true });
        if (missing) FakeRender.Infos.Remove(outline.Handle);
        else FakeRender.Set(outline.Handle, RenderNative.OutlineEnded, (uint)reason);
        if (!canDraw)
        {
            Capabilities.Report(Ui.World.ThroughWallsCapability, CapabilityState.Unavailable, CapabilityReason.Policy, "silhouettes switched off by the test");
            FakeRender.Table->Base.GetStatus = &SilhouetteOffline;
        }
        DrawSilhouettes();
        Assert.Equal(0, WorldOutlines.LiveCount);
        Assert.False(ThroughWalls.Drawing);
        Assert.Equal(0ul, outline.Handle); // retired before the mod reads State
        Assert.Equal((OutlineState.Ended, reason), (outline.State, outline.Reason));
        Assert.Equal(0, _silhouettePolylines);
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Removing_the_last_silhouette_stops_drawing_without_another_frame(bool unload)
    {
        PrepareSilhouettes([Ui.World.OutlineCapability, Ui.World.ThroughWallsCapability]);
        var mod = NewMod(72);
        var outline = As(mod, () => Ui.World.Outline(Chest, new OutlineOptions { ThroughWalls = true }));
        Assert.True(ThroughWalls.Drawing);
        if (unload) mod.Retire();
        else outline.Dispose();
        Assert.Equal(0, WorldOutlines.LiveCount);
        Assert.False(ThroughWalls.Drawing);
        Assert.Equal((OutlineState.Ended, unload ? OutlineReason.ModUnloaded : OutlineReason.Removed), (outline.State, outline.Reason));
    }
}
