// SPDX-License-Identifier: MIT
// Kit helpers (UiKitBody.cs): a button's own size (kiln.ui.widgets' button_width: the label and 19 units each side, at least
// 170 / 120 compact; the theme's height, 40 compact), a button placed at a point in it, and the inspector's scrolling body
// (a nav-flattened child without background or scrollbar, 14 units wider than its text column, the rail at its right).
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.WidgetsTests;

public sealed unsafe partial class WidgetsTests
{
    [Fact]
    public void AButtonsSizeIsKiln_uisRule()
    {
        var k = KitWithButtons(null);
        var height = k.U(k.Tokens.Metric(UiMetric.ButtonHeight));
        // no theme here: a label measures 0, so the least width shows
        Assert.Equal((k.U(170), height), k.ButtonSize("Run##bh.run"));
        Assert.Equal((k.U(120), k.U(40)), k.ButtonSize("Run", compact: true));
        Assert.Equal((k.U(220), height), k.ButtonSize("Run", minUnits: 220));
        Assert.Equal((k.U(170), height), k.ButtonSize("Run", minUnits: float.NaN));
        Assert.Equal(k.U(40), k.ButtonHeight(compact: true));
        Assert.Throws<ArgumentNullException>(() => k.ButtonSize(null!));
    }

    [Fact]
    public void AButtonAtAPointIsPlacedInItsOwnSize()
    {
        var k = KitWithButtons("##clear");
        Assert.True(k.ButtonAt(300, 40, "Clear all##clear", UiButtonKind.Secondary, new UiWidgetOptions { Compact = true }));
        string[] calls;
        lock (Calls) calls = [.. Calls];
        var place = Array.FindLastIndex(calls, c => c.StartsWith("place ", StringComparison.Ordinal));
        Assert.Equal($"place 300 40 {300 + k.U(120)} {40 + k.U(40)}", calls[place]);
        Assert.StartsWith("button Clear all##clear|Clear all|1|0|" + WidgetsNative.FCompact + "|", calls[place + 1], StringComparison.Ordinal);
        Assert.Equal(new UiRect(300, 40, k.U(120), k.U(40)), k.LastButton);
        // a width of its own (units), at most maxWidth pixels; disabled: never true
        Assert.False(k.ButtonAt(0, 0, "Clear all##clear", UiButtonKind.Primary, new UiWidgetOptions { Width = 300, Disabled = true }, maxWidth: 250));
        Assert.Equal(new UiRect(0, 0, 250, k.U(k.Tokens.Metric(UiMetric.ButtonHeight))), k.LastButton);
        Assert.Equal(WidgetsNative.FDisabled, Flags(Buttons()[^1]));
        Assert.False(k.ButtonAt(0, 0, "Other", UiButtonKind.Primary));
    }

    private static readonly List<string> Children = [];

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte BodyChild(NativeStr id, float w, float h, uint flags, uint windowFlags)
    {
        lock (Children) Children.Add($"child {id}|{w}|{h}|{flags}|{windowFlags}");
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void BodyCursor(UiNative.Cursor* c)
    {
        var size = c->Size;
        *c = default;
        c->Size = size;
        (c->WindowX, c->WindowY, c->WindowWidth, c->WindowHeight, c->ScrollY, c->ScrollMaxY) = (50, 100, 414, 300, 20, 200);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void BodyEnd()
    {
        lock (Children) Children.Add("end");
    }

    [Fact]
    public void ABodyIsAFlattenedChildWithItsRailRightOfTheText()
    {
        var k = KitWithButtons(null);
        FakeUiTable.Table->Base.BeginChildEx = &BodyChild;
        FakeUiTable.Table->Base.GetCursor = &BodyCursor;
        FakeUiTable.Table->Base.Base.Base.EndChild = &BodyEnd;
        lock (Children) Children.Clear();
        var body = k.BeginBody("ledger.detail", 50, 450, 100, 400);
        Assert.Equal(new UiBody(50, 50 + 414 - k.U(14), 80), body);
        Assert.Equal(body.X1 - body.X0, body.Width);
        var flags = (uint)UiChildFlags.NavFlattened;
        var windowFlags = (uint)(UiWindowFlags.NoBackground | UiWindowFlags.NoScrollbar);
        lock (Children) Assert.Equal([$"child ledger.detail|{400 + k.U(14)}|300|{flags}|{windowFlags}"], Children);
        k.EndBody(700);
        lock (Children) Assert.Equal("end", Children[^1]);
        // a body squeezed to nothing still has a region to scroll
        lock (Children) Children.Clear();
        k.BeginBody("b", 10, 5, 100, 90);
        lock (Children) Assert.Equal($"child b|{k.U(1) + k.U(14)}|{k.U(40)}|{flags}|{windowFlags}", Children[0]);
        k.EndBody(0);
        Assert.Throws<ArgumentNullException>(() => k.BeginBody(null!, 0, 1, 0, 1));
    }
}
