// SPDX-License-Identifier: MIT
// Non-linear sliders and the slider's commit (UiSliderScale.cs): the scales' points and their value <-> place mapping (the
// rules kiln.ui.widgets' slider_map follows: widgets_state.h map_fraction / map_value), the points refused, when a slider's
// value is the one to send (a drag or a held key let go, a typed value, a wheel notch; never mid-gesture), and the calls over
// the fake kiln.ui.widgets table (WidgetsTests): slider_map with the scale's points, the linear slider on an older kiln.ui,
// LastWidget.Committed for the slider that committed in this frame only.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.WidgetsTests;

public sealed class UiSliderScaleTests
{
    [Fact]
    public void ALogScaleGivesEveryTenfoldTheSameTrack()
    {
        var s = UiSliderScale.Log(1, 1000);
        Assert.Equal(1, s.Min);
        Assert.Equal(1000, s.Max);
        Assert.Equal(UiSliderScale.LogPoints, s.Points.Count);
        Assert.Equal("Logarithmic", s.DisplayName);
        Assert.Equal(1f / 3, s.ToPosition(10), 0.01f);
        Assert.Equal(2f / 3, s.ToPosition(100), 0.01f);
        Assert.Equal(10, s.ToValue(1f / 3), 0.2f);
        Assert.Equal(0, s.ToPosition(0.5f));
        Assert.Equal(1, s.ToPosition(5000));
        Assert.Equal(0, s.ToPosition(float.NaN));
        Assert.Equal(1, s.ToValue(-1));
        Assert.Equal(1000, s.ToValue(2));
        Assert.Equal(1, s.ToValue(float.NaN));
        for (var f = 0f; f <= 1; f += 0.05f) Assert.Equal(f, s.ToPosition(s.ToValue(f)), 0.001f);
        Assert.Equal("Logarithmic 1..1000", s.ToString());
    }

    [Fact]
    public void APiecewiseScaleGoesThroughItsPoints()
    {
        var s = UiSliderScale.Piecewise([(0, 0), (0.5f, 10), (0.75f, 10), (1, 100)]);
        Assert.Equal(0.25f, s.ToPosition(5), 0.0001f);
        Assert.Equal(0.5f, s.ToPosition(10), 0.0001f);   // a flat piece: its start
        Assert.Equal(10, s.ToValue(0.6f), 0.0001f);
        Assert.Equal(55, s.ToValue(0.875f), 0.0001f);
        var lin = UiSliderScale.Linear(-10, 10);
        Assert.Equal(0.5f, lin.ToPosition(0), 0.0001f);
        Assert.Equal(2, lin.Points.Count);
        Assert.Equal("Linear", lin.DisplayName);
    }

    [Fact]
    public void FiniteEndsDoNotOverflowDuringInterpolation()
    {
        var scale = UiSliderScale.Linear(-float.MaxValue, float.MaxValue);
        Assert.Equal(0, scale.ToValue(0.5f));
        Assert.Equal(0.5f, scale.ToPosition(0));
        Assert.Equal(0.25f, scale.ToPosition(scale.ToValue(0.25f)), 0.0001f);
    }

    [Fact]
    public void AFlatMaximumMapsToTheStartOfTheFlatPiece()
    {
        var scale = UiSliderScale.Piecewise([(0, 0), (0.5f, 50), (1, 50)]);
        Assert.Equal(0.5f, scale.ToPosition(50));
        Assert.Equal(1, scale.ToPosition(51));
    }

    [Fact]
    public void PointsThatMakeNoTrackAreRefused()
    {
        Assert.Throws<ArgumentException>(() => UiSliderScale.Log(0, 10));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Log(10, 10));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Linear(float.NaN, 1));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Linear(5, 1));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 0)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 0), (0.9f, 1)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0.1f, 0), (1, 1)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 0), (0.6f, 5), (0.5f, 6), (1, 9)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 5), (0.5f, 4), (1, 9)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 5), (1, 5)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise([(0, 0), (1, float.PositiveInfinity)]));
        Assert.Throws<ArgumentException>(() => UiSliderScale.Piecewise(Enumerable.Range(0, 65).Select(i => (i / 64f, (float)i)).ToArray()));
        Assert.Throws<ArgumentNullException>(() => UiSliderScale.Piecewise(null!));
    }

    private const uint Changed = WidgetsNative.Changed, Begin = WidgetsNative.GestureBegin, End = WidgetsNative.GestureEnd,
        Active = WidgetsNative.Active, Submitted = WidgetsNative.Submitted, Cancelled = WidgetsNative.Cancelled;

    [Fact]
    public void ASliderCommitsWhenThePlayerIsDone()
    {
        // a drag: begins (and changes), goes on, changes again, ends
        Assert.False(SliderCommit.Commits(false, Begin | Changed | Active, out var still));
        Assert.True(still);
        Assert.False(SliderCommit.Commits(true, Changed | Active, out still));
        Assert.True(still);
        Assert.True(SliderCommit.Commits(true, End, out still));
        Assert.False(still);
        // a held key or d-pad: kiln.ui marks no Active, the gesture alone says it is held
        Assert.False(SliderCommit.Commits(false, Begin | Changed, out still));
        Assert.False(SliderCommit.Commits(true, Changed, out still));
        Assert.True(still);
        Assert.True(SliderCommit.Commits(true, End, out _));
        // a wheel notch or a press within one frame: a change with no gesture
        Assert.True(SliderCommit.Commits(false, Changed, out still));
        Assert.False(still);
        // a typed value: submitted (changed or not); a typed value dropped: nothing
        Assert.True(SliderCommit.Commits(false, Submitted | Changed, out _));
        Assert.True(SliderCommit.Commits(false, Submitted, out _));
        Assert.False(SliderCommit.Commits(false, Cancelled, out _));
        // being typed in (Active), or nothing at all
        Assert.False(SliderCommit.Commits(false, Active, out _));
        Assert.False(SliderCommit.Commits(false, 0, out still));
        Assert.False(still);
    }
}

public sealed unsafe partial class WidgetsTests
{
    private static int _knots;
    private static float _first, _last;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint SliderMap(NativeStr id, NativeStr label, float* v, WidgetsNative.Knot* knots, uint count, float step, NativeStr format,
        uint flags, NativeStr error)
    {
        Log($"slidermap {id}|{label}|{*v}|{count}|{step}|{format}|{flags}|{error}");
        (_knots, _first, _last) = ((int)count, knots[0].Value, knots[count - 1].Value);
        if (_setFloat is { } f) *v = f;
        return _answer;
    }

    // the fake table with slider_map (Table3) for the length of a test
    private WidgetsNative.Table3* WithSliderMap()
    {
        var t3 = (WidgetsNative.Table3*)NativeMemory.AllocZeroed((nuint)sizeof(WidgetsNative.Table3));
        t3->V2 = *(WidgetsNative.Table2*)_table;
        t3->V2.V1.Header.Size = (uint)sizeof(WidgetsNative.Table3);
        t3->SliderMap = &SliderMap;
        FakeUiTable.Other[WidgetsNative.Service] = (nint)t3;
        WidgetsNative.ResetForTests();
        return t3;
    }

    private void Without(WidgetsNative.Table3* t3)
    {
        FakeUiTable.Other[WidgetsNative.Service] = (nint)_table;
        WidgetsNative.ResetForTests();
        NativeMemory.Free(t3);
    }

    [Fact]
    public void AScaledSliderHandsKilnUiTheScalesPoints()
    {
        var t3 = WithSliderMap();
        try
        {
            var v = 50f;
            _setFloat = 75;
            _answer = WidgetsNative.Changed;
            Assert.True(_ui.ValueSlider("Radius##r", ref v, UiSliderScale.Log(1, 1000), 1, "%.0f m"));
            Assert.Equal(75, v);
            Assert.StartsWith("slidermap Radius##r|Radius|50|33|1|%.0f m|0|", Last, StringComparison.Ordinal);
            Assert.Equal((33, 1f, 1000f), (_knots, _first, _last));
        }
        finally { Without(t3); }
        // an older kiln.ui (no slider_map): the linear slider between the scale's ends
        var w = 5f;
        _setFloat = null;
        _ui.ValueSlider("##r", ref w, UiSliderScale.Log(2, 500));
        Assert.StartsWith("slider ##r||5|2|500|0|", Last, StringComparison.Ordinal);
    }

    [Fact]
    public void LastWidgetSaysWhenASlidersValueIsTheOneToSend()
    {
        UiDraw.ResetSlidersForTests();
        var v = 1f;
        _state = new WidgetsNative.State { Size = (uint)sizeof(WidgetsNative.State), Id = 42 };
        var frames = new (uint Answer, bool Committed)[]
        {
            (WidgetsNative.GestureBegin | WidgetsNative.Changed, false),   // a d-pad press held: it steps
            (WidgetsNative.Changed, false),                                // the key repeats
            (0, false),
            (WidgetsNative.GestureEnd, true),                              // let go: send now
            (0, false),
            (WidgetsNative.Changed, true),                                 // a wheel notch
        };
        ulong frame = 100;
        foreach (var (answer, committed) in frames)
        {
            _ui.Frame.Number = ++frame;
            _answer = answer;
            _state = _state with { Result = answer };
            _ui.ValueSlider("##s", ref v, 0, 10, 1);
            Assert.Equal(committed, _ui.LastWidget.Committed);
        }
        // the next frame, or another widget's state: not the slider's commit any more
        _ui.Frame.Number = ++frame;
        Assert.False(_ui.LastWidget.Committed);
        _ui.Frame.Number = frame - 1;
        _state = _state with { Id = 7 };
        Assert.False(_ui.LastWidget.Committed);
        UiDraw.ResetSlidersForTests();
    }

    [Fact]
    public void ATipLeavesTheLastWidgetToTheWidgetItIsTheTipOf()
    {
        UiDraw.ResetSlidersForTests();
        var v = 1f;
        _ui.Frame.Number = 500;
        _state = new WidgetsNative.State { Size = (uint)sizeof(WidgetsNative.State), Id = 42, Result = WidgetsNative.GestureEnd };
        _answer = WidgetsNative.GestureEnd;
        _ui.ValueSlider("##s", ref v, 0, 10, 1);
        var before = _ui.LastWidget;
        _answer = WidgetsNative.Hovered;
        Assert.Equal(UiWidgetResult.Hovered, _ui.InfoTip("How far the lanterns reach"));
        Assert.Equal("tip How far the lanterns reach|0|", Last);  // kiln.ui's pop-up only: no widget, no state of its own
        Assert.Equal(before, _ui.LastWidget);
        Assert.True(_ui.LastWidget.Committed);
        UiDraw.ResetSlidersForTests();
    }
}
