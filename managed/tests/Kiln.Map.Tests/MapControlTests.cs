// SPDX-License-Identifier: MIT
// Kiln.Map's map control (GitHub issue 178): Map.State from kiln.map v2's state, the calls' refusals (not a client, off
// the main thread, unavailable, Social, a centre's zoom step), the request that goes to kiln.map and its result (a
// centre's position and zoom step: map-178-center), the screen handle a view carries, the zoom step the state reads, and
// the press listener keeping mouse presses from the game while Kiln's close runs. kiln.map is faked:
// MapNative.StateOverride, MapControl.RequestOverride (the native result comes through the same Finish as kiln.map's).
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace MapTests;

public sealed class MapControlTests : MapTestBase
{
    internal MapStateData? StateData;
    internal readonly List<MapNative.Request> Asked = new();
    internal readonly List<Action<MapNative.Result>> Dones = new();
    internal readonly List<ulong> Owners = new();
    internal int AskRc = MapNative.Ok;

    // every operation here (close, open, switch-tab, centre)
    private const uint AllOps = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);

    public MapControlTests()
    {
        MapRuntime.IsClientOverride = () => true;
        MapControl.ResetForTests();
        MapControl.MainThreadOverride = () => true;
        StateData = State(MapNative.StateOpen | MapNative.StateMenu, screen: MapNative.ScreenStandalone, tab: 1);
        MapNative.StateOverride = () => StateData;
        MapControl.RequestOverride = (owner, q, done) =>
        {
            Owners.Add(owner);
            Asked.Add(q);
            Dones.Add(done);
            return (AskRc, AskRc == MapNative.Ok ? (ulong)Asked.Count : 0);
        };
    }

    internal static MapStateData State(uint flags, ulong gen = 12, ulong session = 3, uint screen = 0, uint tab = 0,
        uint ops = AllOps, string reason = "") =>
        new(flags | MapNative.StateZoom, 41, session, gen, screen, tab, ops, 0, reason) { ZoomStep = 2, ZoomSteps = 4 };

    private static unsafe MapNative.Result Result(uint status, uint why, string text)
    {
        var r = new MapNative.Result { Size = (uint)sizeof(MapNative.Result), Status = status, Why = why };
        var b = System.Text.Encoding.UTF8.GetBytes(text);
        for (var i = 0; i < b.Length && i < MapNative.ReasonBytes - 1; i++) r.Reason[i] = b[i];
        return r;
    }

    [Fact]
    public unsafe void TheV2MirrorsMatchTheHeader()
    {
        Assert.Equal(160, sizeof(MapNative.Table));  // with v3's optional tail and v4's layer slots (MapLayersTests)
        Assert.Equal(32, MapNative.V2Size);
        Assert.Equal(16, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.ReadState)));
        Assert.Equal(24, (int)Marshal.OffsetOf<MapNative.Table>(nameof(MapNative.Table.Ask)));
        Assert.Equal(216, sizeof(MapNative.State));
        Assert.Equal(24, (int)Marshal.OffsetOf<MapNative.State>(nameof(MapNative.State.Generation)));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapNative.State>(nameof(MapNative.State.Screen)));
        Assert.Equal(48, (int)Marshal.OffsetOf<MapNative.State>("Reason"));
        Assert.Equal(208, (int)Marshal.OffsetOf<MapNative.State>(nameof(MapNative.State.ZoomStep)));
        Assert.Equal(212, (int)Marshal.OffsetOf<MapNative.State>(nameof(MapNative.State.ZoomSteps)));
        Assert.Equal(56, sizeof(MapNative.Request));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapNative.Request>(nameof(MapNative.Request.X)));
        Assert.Equal(48, (int)Marshal.OffsetOf<MapNative.Request>(nameof(MapNative.Request.ZoomStep)));
        Assert.Equal(192, sizeof(MapNative.Result));
        Assert.Equal(24, (int)Marshal.OffsetOf<MapNative.Result>(nameof(MapNative.Result.Frame)));
        Assert.Equal(32, (int)Marshal.OffsetOf<MapNative.Result>("Reason"));
    }

    [Fact]
    public void StateReadsTheScreenTheTabAndTheView()
    {
        var s = Map.State;
        Assert.True(s.IsOpen);
        Assert.Equal(MapScreenKind.Standalone, s.Screen);
        Assert.Equal(MapMenuTab.Map, s.Tab);
        Assert.Equal("Map", s.TabDisplayName);
        Assert.Equal(new MapScreen(3, 12), s.Handle);
        Assert.Equal(0.25, s.Zoom);
        Assert.NotNull(s.Center);
        Assert.False(s.Closing);
        Assert.Equal(2, s.ZoomStep);
        Assert.Equal(4, s.ZoomStepCount);
        Assert.True(s.CanZoom);

        StateData = State(MapNative.StateMenu, screen: MapNative.ScreenNone, tab: 4);
        s = Map.State;
        Assert.False(s.IsOpen);
        Assert.Equal(MapMenuTab.Inventory, s.Tab);
        Assert.Null(s.Center);
        Assert.Null(s.Zoom);
        Assert.Null(s.ZoomStep);  // the map does not show
        Assert.Null(s.ZoomStepCount);
        Assert.True(s.CanZoom);

        // a build whose zoom steps are not read: no step, CanZoom false
        StateData = new MapStateData(MapNative.StateOpen, 41, 3, 12, 1, 1, AllOps, 0, "map.zoom is off");
        s = Map.State;
        Assert.True(s.IsOpen);
        Assert.Null(s.ZoomStep);
        Assert.Null(s.ZoomStepCount);
        Assert.False(s.CanZoom);

        StateData = State(MapNative.StateInGame, tab: 0);
        Assert.Equal("No menu", Map.State.TabDisplayName);
        Assert.True(Map.State.InGame);

        StateData = null;  // kiln.map v2 not here
        Assert.False(Map.State.IsOpen);
        Assert.Equal(MapScreen.None, Map.State.Handle);
    }

    [Fact]
    public void AViewCarriesTheScreenOfItsFrame()
    {
        Assert.Equal(new MapScreen(3, 12), Map.View!.Screen);
        StateData = State(MapNative.StateOpen, gen: 13) with { Frame = 40 };  // another frame than the view's
        Assert.Equal(MapScreen.None, Map.View!.Screen);
    }

    [Fact]
    public async Task CloseAsksKilnMapAndCompletesWithItsResult()
    {
        var handle = Map.State.Handle;
        var task = Map.Close(handle);
        Assert.False(task.IsCompleted);
        var q = Assert.Single(Asked);
        Assert.Equal(MapNative.OpClose, q.Op);
        Assert.Equal(12ul, q.Generation);
        Assert.Equal(3ul, q.Session);
        Assert.Equal(-1, q.ZoomStep);
        Dones[0](Result(MapNative.Done, 0, "the game closes the map with its own close"));
        var r = await task;
        Assert.True(r.Ok);
        Assert.Equal(MapOperation.Close, r.Operation);
        Assert.Null(r.Reason);
        Assert.Contains("own close", r.Message);
    }

    [Fact]
    public async Task ARefusalComesBackTyped()
    {
        var task = Map.Close();
        Assert.Equal(0ul, Asked[0].Generation);
        Dones[0](Result(MapNative.Refused, 3, "the map that showed is gone"));
        var r = await task;
        Assert.False(r.Ok);
        Assert.Equal(MapControlRefusal.StaleScreen, r.Refusal);
        Assert.Equal("the map that showed is gone", r.Reason);

        task = Map.Close();
        Dones[1](Result(MapNative.Refused, 6, "a mouse button stayed down"));
        Assert.Equal(MapControlRefusal.InputHeld, (await task).Refusal);
        task = Map.Close();
        Dones[2](Result(MapNative.Refused, 42, "a reason of a newer kiln-core"));
        Assert.Equal(MapControlRefusal.NotSeen, (await task).Refusal);
    }

    [Fact]
    public async Task RefusedBeforeAskingOffTheMainThreadOrOnAServer()
    {
        MapControl.MainThreadOverride = () => false;
        var r = await Map.Close();
        Assert.Equal(MapControlRefusal.WrongThread, r.Refusal);
        Assert.Empty(Asked);
        MapControl.MainThreadOverride = () => true;
        MapRuntime.IsClientOverride = () => false;
        Assert.Equal(MapControlRefusal.NotOnClient, (await Map.Open()).Refusal);
        Assert.False(Map.CanControl(MapOperation.Close));
        Assert.Empty(Asked);
    }

    [Fact]
    public async Task UnavailableOperationsSayWhy()
    {
        StateData = State(MapNative.StateOpen, ops: 1u << 2, reason: "map.close is measured on game builds 26430625, 27054636, 27063612 only");
        Assert.False(Map.CanControl(MapOperation.Close));
        Assert.Contains("26430625", Map.ControlUnavailableReason(MapOperation.Close));
        var r = await Map.Close();
        Assert.Equal(MapControlRefusal.Unavailable, r.Refusal);
        Assert.Contains("26430625", r.Reason);
        Assert.True(Map.CanControl(MapOperation.Open));
        Assert.Equal("", Map.ControlUnavailableReason(MapOperation.Open));

        // the Social tab is not switched to
        Assert.Equal(MapControlRefusal.Unavailable, (await Map.SwitchTab(MapMenuTab.Social)).Refusal);
        Assert.Empty(Asked);
        Assert.Throws<ArgumentOutOfRangeException>(() => { _ = Map.SwitchTab(MapMenuTab.None); });
        Assert.Throws<ArgumentOutOfRangeException>(() => { _ = Map.Open(MapScreenKind.None); });

        StateData = null;
        Assert.Equal(MapControlRefusal.Unavailable, (await Map.Close()).Refusal);
    }

    [Fact]
    public async Task CenterOnSendsThePositionAndTheZoomStepAndCompletesWithTheResult()
    {
        Assert.True(Map.CanControl(MapOperation.CenterOn));
        Assert.Equal("", Map.ControlUnavailableReason(MapOperation.CenterOn));
        var task = Map.CenterOn(new WorldPosition(4000, 120, 3000), 3, Map.State.Handle);
        var q = Assert.Single(Asked);
        Assert.Equal(MapNative.OpCenter, q.Op);
        Assert.Equal(4000, q.X);
        Assert.Equal(3000, q.Z);
        Assert.Equal(3, q.ZoomStep);
        Assert.Equal(12ul, q.Generation);
        Assert.Equal(3ul, q.Session);
        Dones[0](Result(MapNative.Done, 0, "the map glides to 4000, 3000; zoom step 3 of 4"));
        var r = await task;
        Assert.True(r.Ok);
        Assert.Equal(MapOperation.CenterOn, r.Operation);
        Assert.Contains("glides", r.Message);

        var second = Map.CenterOn(new WorldPosition(10, 0, 20));
        Assert.Equal(-1, Asked[1].ZoomStep);  // the player's zoom stays
        Assert.Equal(0ul, Asked[1].Generation);
        Dones[1](Result(MapNative.Refused, 2, "the map does not show: not centred"));
        var n = await second;
        Assert.Equal(MapControlRefusal.NotOpen, n.Refusal);
        Assert.Equal("the map does not show: not centred", n.Reason);
    }

    [Fact]
    public async Task CenterOnRefusesWhatItCannotDo()
    {
        Assert.Throws<ArgumentException>(() => { _ = Map.CenterOn(new WorldPosition(double.NaN, 0, 0)); });
        Assert.Throws<ArgumentException>(() => { _ = Map.CenterOn(new WorldPosition(0, 0, double.PositiveInfinity)); });
        Assert.Throws<ArgumentOutOfRangeException>(() => { _ = Map.CenterOn(new WorldPosition(0, 0, 0), -1); });
        Assert.Empty(Asked);

        // centring not available on this build: refused with kiln.map's reason, nothing asked
        StateData = State(MapNative.StateOpen, ops: AllOps & ~(1u << 4),
            reason: "map.center is measured on game builds 26430625, 27054636, 27063612 only");
        Assert.False(Map.CanControl(MapOperation.CenterOn));
        var c = await Map.CenterOn(new WorldPosition(4000, 0, 3000));
        Assert.Equal(MapControlRefusal.Unavailable, c.Refusal);
        Assert.Contains("map.center", c.Reason);
        Assert.Empty(Asked);

        // centring here, zoom steps not read: a zoom step is refused (nothing moves), no step goes through
        StateData = new MapStateData(MapNative.StateOpen, 41, 3, 12, 1, 1, AllOps, 0, "map.zoom is off");
        c = await Map.CenterOn(new WorldPosition(4000, 0, 3000), 1);
        Assert.Equal(MapControlRefusal.Unavailable, c.Refusal);
        Assert.Contains("zoom", c.Reason);
        Assert.Empty(Asked);
        _ = Map.CenterOn(new WorldPosition(4000, 0, 3000));
        Assert.Single(Asked);

        // a native refusal comes back typed
        var t = Map.CenterOn(new WorldPosition(1, 0, 1));
        Dones[1](Result(MapNative.Refused, 8, "the map is closing: not centred"));
        Assert.Equal(MapControlRefusal.Closing, (await t).Refusal);
    }

    [Fact]
    public async Task OpenAndSwitchTabSendTheirArguments()
    {
        _ = Map.Open(MapScreenKind.MenuTab);
        _ = Map.SwitchTab(MapMenuTab.Journal, new MapScreen(3, 12));
        Assert.Equal(2, Asked.Count);
        Assert.Equal(MapNative.OpOpen, Asked[0].Op);
        Assert.Equal(MapNative.ScreenMenuTab, Asked[0].Screen);
        Assert.Equal(MapNative.OpSwitchTab, Asked[1].Op);
        Assert.Equal((uint)MapMenuTab.Journal, Asked[1].Tab);
        Assert.Equal(12ul, Asked[1].Generation);
        _ = Map.Open();
        Assert.Equal(MapNative.ScreenStandalone, Asked[2].Screen);

        AskRc = MapNative.BufferTooSmall;
        var r = await Map.Close();
        Assert.Equal(MapControlRefusal.QueueFull, r.Refusal);
        AskRc = MapNative.WrongThread;
        Assert.Equal(MapControlRefusal.WrongThread, (await Map.Close()).Refusal);
    }

    [Fact]
    public void ThePressListenerKeepsMousePressesFromTheGameWhileKilnCloses()
    {
        StateData = State(MapNative.StateMenu | MapNative.StateClosing | MapNative.StateKilnClosing);
        Assert.True(MapControl.TakesPresses());
        StateData = State(MapNative.StateMenu | MapNative.StateClosing);  // the player's own Escape: Kiln takes nothing
        Assert.False(MapControl.TakesPresses());
        StateData = State(MapNative.StateInGame);
        Assert.False(MapControl.TakesPresses());
        StateData = null;
        Assert.False(MapControl.TakesPresses());
    }

    [Fact]
    public async Task AnUnloadedModsRequestIsCancelled()
    {
        var mod = HostAccess.CreateContext(new ModInfo("modA", "Mod A", "1.0.0", Path.GetTempPath()), 0, Path.GetTempPath());
        var previous = ModContext.CurrentMod;
        ModContext.CurrentMod = mod;
        Task<MapControlResult> task;
        try { task = Map.Close(); }
        finally { ModContext.CurrentMod = previous; }
        mod.Retire();
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => task);
        Dones[0](Result(MapNative.Done, 0, "late"));  // a late native result changes nothing
        Assert.Equal(0, MapControl.Open);
    }

    [Fact]
    public async Task AModsRequestsGoWithItsOwnOwnerSoItsUnloadEndsThemInKilnMapToo()
    {
        // the mod's native owner (77): the host revokes it at the unload, and kiln.map then ends its open requests without
        // acting (a close, open or tab switch of a mod that is gone never happens a frame later)
        var mod = HostAccess.CreateContext(new ModInfo("modB", "Mod B", "1.0.0", Path.GetTempPath()), 77, Path.GetTempPath());
        var previous = ModContext.CurrentMod;
        ModContext.CurrentMod = mod;
        Task<MapControlResult> close, tab;
        try
        {
            close = Map.Close();
            tab = Map.SwitchTab(MapMenuTab.Journal);
        }
        finally { ModContext.CurrentMod = previous; }
        _ = Map.Open();  // no mod: Kiln.Map's own owner
        Assert.Equal(new ulong[] { 77, 77, 0 }, Owners);
        mod.Retire();
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => close);
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => tab);
        Assert.Equal(1, MapControl.Open);  // Kiln.Map's own open stays
    }

    public new void Dispose()
    {
        MapNative.StateOverride = null;
        MapControl.ResetForTests();
        base.Dispose();
    }
}
