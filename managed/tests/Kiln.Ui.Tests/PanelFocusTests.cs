// SPDX-License-Identifier: MIT
// A crafting panel given the keyboard and the controller (UiPanelFocus.cs, 0.2.0-dev.32.24): FocusPanel only for a shown,
// interactive panel of AddPanel's; the focus counts as a capture (UiEngine.CaptureWanted) so kiln.ui gives Kiln the input; the
// panel's window takes the window focus (no NoFocusOnAppearing that frame); Esc / B, a click outside it, the panel not drawn,
// the screen closing and the panel disposed give the focus back.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln;

[Collection(FakeUi.UiSerial.Name)]
public sealed unsafe class PanelFocusTests : IDisposable
{
    // Kiln.Ui (the class) is hidden behind this assembly's namespace Kiln.Ui.Tests: its nested Crafting through reflection
    private static readonly Type Crafting = typeof(CraftingScreen).Assembly.GetType("Kiln.Ui+Crafting", throwOnError: true)!;
    private const System.Reflection.BindingFlags Any = System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public |
                                                       System.Reflection.BindingFlags.NonPublic;

    private static object? Call(string name, params object?[] args) => Crafting.GetMethod(name, Any)!.Invoke(null, args);
    private static void ScreenChanged(GameScreen cur) => Call("ScreenChanged", GameScreen.None, cur);
    private static bool FocusPanel(IDisposable p) => (bool)Call("FocusPanel", p)!;
    private static bool PanelFocused(IDisposable p) => (bool)Call("PanelFocused", p)!;
    private static void ReturnFocus() => Call("ReturnFocus");
    private static uint FocusCapture => (uint)Crafting.GetProperty("FocusCapture", Any)!.GetValue(null)!;
    private static void DrawPanels(UiDraw ui) => Call("DrawPanels", ui);

    private static int _drawn;
    private static byte _beginDrawn = 1;
    private static readonly List<uint> Begun = [];

    private static IDisposable AddPanel(CraftingPanelOptions? options = null) =>
        (IDisposable)Call("AddPanel", (UiText)"test", (Action<UiDraw, CraftingScreen>)((_, _) => _drawn++), options ?? new CraftingPanelOptions())!;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte Begin(NativeStr title, byte* open, uint flags)
    {
        lock (Begun) Begun.Add(flags);
        return _beginDrawn;
    }

    private readonly IKilnBackend _previous = Backend.Current;
    private readonly UiDraw _ui = new();

    public PanelFocusTests()
    {
        FakeUi.FakeUiTable.Install();
        Backend.Current = new FakeUi.HudReflectionBackend(new FakeUi.FakeUiTable.Backend(), FakeUi.FakeHudTypes.Default);
        UiNative.ResetForTests();
        UiNative.ScreenTargetOverride = () => 12205;
        FakeUi.FakeUiTable.Table->Base.Base.Base.Begin = &Begin;
        _drawn = 0;
        _beginDrawn = 1;
        lock (Begun) Begun.Clear();
    }

    public void Dispose()
    {
        ScreenChanged(GameScreen.None);
        Call("ResetFocusForTests");
        Backend.Current = _previous;
        UiNative.ScreenTargetOverride = null;
        UiNative.ResetForTests();
        FakeUi.FakeUiTable.Free();
    }

    private static UiNative.Screen Native(byte hud, byte crafting = 0, uint interaction = 0) => new()
    {
        Size = (uint)Unsafe.SizeOf<UiNative.Screen>(), UiState = (byte)GameUiState.Play, HudScreen = hud, Crafting = crafting,
        Available = 1, Interaction = interaction,
    };

    private static GameScreen Bench => GameScreen.From(Native((byte)HudScreen.StationBasedCrafting, crafting: 1, interaction: 0x4da88f73));
    private static GameScreen KilnScreen => GameScreen.From(Native((byte)HudScreen.FactoryCrafting, interaction: 0x2546ae49));

    [Fact]
    public void APanelShownBesideTheScreenTakesTheInputOnRequest()
    {
        using var panel = AddPanel();
        using var passive = AddPanel(new CraftingPanelOptions { Interactive = false });
        Assert.False(FocusPanel(panel));  // no crafting screen open: not shown
        ScreenChanged(Bench);
        var before = UiEngine.CaptureWanted();
        Assert.False(FocusPanel(passive));  // takes no input
        Assert.False(FocusPanel(new MemoryStream()));  // not a panel
        Assert.True(FocusPanel(panel));
        Assert.True(PanelFocused(panel));
        Assert.False(PanelFocused(passive));
        Assert.Equal(1u, FocusCapture);
        Assert.Equal(before + 1, UiEngine.CaptureWanted());
        ReturnFocus();
        Assert.False(PanelFocused(panel));
        Assert.Equal(before, UiEngine.CaptureWanted());
    }

    [Fact]
    public void TheScreenClosingOrThePanelGoingGivesTheFocusBack()
    {
        var panel = AddPanel();
        ScreenChanged(Bench);
        Assert.True(FocusPanel(panel));
        ScreenChanged(GameScreen.None);
        Assert.False(PanelFocused(panel));
        Assert.Equal(0u, FocusCapture);
        ScreenChanged(Bench);
        Assert.True(FocusPanel(panel));
        panel.Dispose();
        Assert.Equal(0u, FocusCapture);
        // a factory screen shows only the panels that ask for it
        using var menuOnly = AddPanel();
        ScreenChanged(KilnScreen);
        Assert.False(FocusPanel(menuOnly));
    }

    [Fact]
    public void TheFocusedPanelTakesTheWindowFocusAndEscapeGivesItBack()
    {
        using var panel = AddPanel();
        ScreenChanged(Bench);
        DrawPanels(_ui);
        lock (Begun) Assert.NotEqual(0u, Begun[^1] & ImGuiFlags.NoFocusOnAppearing);  // not focused: the game keeps the keys
        Assert.True(FocusPanel(panel));
        DrawPanels(_ui);
        lock (Begun) Assert.Equal(0u, Begun[^1] & ImGuiFlags.NoFocusOnAppearing);
        DrawPanels(_ui);  // the frame its outline shows
        Assert.True(PanelFocused(panel));
        Assert.Equal(3, _drawn);
        FakeUi.FakeUiTable.Pressed.Add(UiKey.Escape);
        DrawPanels(_ui);
        Assert.False(PanelFocused(panel));
        FakeUi.FakeUiTable.Pressed.Clear();
        // B too
        Assert.True(FocusPanel(panel));
        FakeUi.FakeUiTable.Pressed.Add(UiKey.GamepadB);
        DrawPanels(_ui);
        Assert.False(PanelFocused(panel));
    }

    [Fact]
    public void UnloadingTheFocusedPanelsModReleasesCaptureAndRetiresItsHandle()
    {
        var mod = HostAccess.CreateContext(new ModInfo("focused-panel", "Panel", "1.0.0", Path.GetTempPath()), 955, Path.GetTempPath());
        var previous = HostAccess.Current;
        IDisposable panel;
        HostAccess.Current = mod;
        try { panel = AddPanel(); }
        finally { HostAccess.Current = previous; }
        using (panel)
        {
            ScreenChanged(Bench);
            Assert.True(FocusPanel(panel));
            Call("RemoveOwnedBy", mod);
            Assert.False(PanelFocused(panel));
            Assert.Equal(0u, FocusCapture);
            Assert.False(FocusPanel(panel));
        }
    }

    [Fact]
    public void APanelWhoseWindowIsNotDrawnLetsGo()
    {
        using var panel = AddPanel();
        ScreenChanged(Bench);
        Assert.True(FocusPanel(panel));
        _beginDrawn = 0;
        DrawPanels(_ui);
        Assert.Equal(0, _drawn);
        Assert.False(PanelFocused(panel));
    }

    [Fact]
    public void APanelNotDrawnLetsGo()
    {
        var show = true;
        using var panel = AddPanel(new CraftingPanelOptions { When = _ => show });
        ScreenChanged(Bench);
        Assert.True(FocusPanel(panel));
        DrawPanels(_ui);
        Assert.True(PanelFocused(panel));
        show = false;
        DrawPanels(_ui);
        Assert.False(PanelFocused(panel));
    }

    [Theory]
    [InlineData(10f, 10f, true)]
    [InlineData(109.9f, 59.9f, true)]
    [InlineData(110f, 10f, false)]
    [InlineData(9f, 10f, false)]
    public void AClickOutsideThePanelIsOutside(float x, float y, bool inside) =>
        Assert.Equal(inside, (bool)Call("Inside", (10f, 10f, 100f, 50f), x, y)!);
}
