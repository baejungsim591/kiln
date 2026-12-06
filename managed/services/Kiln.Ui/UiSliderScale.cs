// SPDX-License-Identifier: MIT
// Non-linear sliders and the slider's "save now" (0.2.0-dev.32.23). UiSliderScale maps a slider's track to its values (a
// log scale for 1..100,000, a piecewise one with a fine start): kiln.ui.widgets' slider_map (kiln_ui_widgets.h) draws and
// drives the slider by the same points this class answers ToPosition / ToValue with (a log scale is 33 points between its
// ends, linear between them). UiWidgetState.Committed says when a slider's value is the one to send: a drag or a held
// key or d-pad let go, a typed value committed, a wheel notch; never mid-gesture. Render thread.
using System.Diagnostics.CodeAnalysis;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>
/// How a <see cref="UiDraw.ValueSlider(string, ref float, UiSliderScale, float, string, UiWidgetOptions)"/>'s track maps to
/// its values: linear, logarithmic (each tenfold the same length of track: 1, 10, 100, 1,000 at quarters), or piecewise
/// through points you give (a fine start and a coarse end). Make one once and keep it; it never changes.
/// </summary>
/// <example><code>
/// private static readonly UiSliderScale Range = UiSliderScale.Log(1, 100_000);
/// ...
/// if (ui.ValueSlider("Radius##m.radius", ref _radius, Range, 1, "%.0f m")) Preview(_radius);
/// if (ui.LastWidget.Committed) Send(_radius);   // the drag or the held key let go: send it once
/// </code></example>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class UiSliderScale
{
    /// <summary>The points of a <see cref="Log"/> scale: 32 straight pieces between its ends.</summary>
    internal const int LogPoints = 33;

    private readonly WidgetsNative.Knot[] _knots;

    private UiSliderScale(WidgetsNative.Knot[] knots, string kind)
    {
        _knots = knots;
        DisplayName = kind;
    }

    /// <summary>The scale's kind in words ("Linear", "Logarithmic", "Piecewise"), for a log line or a tip. Never null.</summary>
    public string DisplayName { get; }

    /// <summary>The value at the track's left end.</summary>
    public float Min => _knots[0].Value;

    /// <summary>The value at the track's right end.</summary>
    public float Max => _knots[^1].Value;

    /// <summary>The points of the scale: each place of the track (0 at the left end, 1 at the right) and the value shown
    /// there, both increasing.</summary>
    public IReadOnlyList<(float Position, float Value)> Points => Array.ConvertAll(_knots, k => (k.At, k.Value));

    /// <summary>The ordinary slider from <paramref name="min"/> to <paramref name="max"/>.</summary>
    /// <exception cref="ArgumentException">Not finite, or <paramref name="max"/> not above <paramref name="min"/>.</exception>
    public static UiSliderScale Linear(float min, float max)
    {
        Ends(min, max);
        return new UiSliderScale([new() { At = 0, Value = min }, new() { At = 1, Value = max }], "Linear");
    }

    /// <summary>A logarithmic track from <paramref name="min"/> to <paramref name="max"/> (both above 0): every tenfold
    /// takes the same length of track, so 1..100,000 is as easy to set at 3 as at 30,000.</summary>
    /// <exception cref="ArgumentException">Not finite, <paramref name="min"/> not above 0, or <paramref name="max"/> not
    /// above <paramref name="min"/>.</exception>
    public static UiSliderScale Log(float min, float max)
    {
        Ends(min, max);
        if (!(min > 0)) throw new ArgumentException("A logarithmic slider starts above 0.", nameof(min));
        var k = new WidgetsNative.Knot[LogPoints];
        double lo = Math.Log(min), span = Math.Log(max) - lo;
        for (var i = 0; i < LogPoints; i++)
        {
            var at = i / (float)(LogPoints - 1);
            k[i] = new WidgetsNative.Knot { At = at, Value = i == 0 ? min : i == LogPoints - 1 ? max : (float)Math.Exp(lo + span * at) };
        }
        return new UiSliderScale(k, "Logarithmic");
    }

    /// <summary>A track through <paramref name="points"/>: each a place of the track (0 to 1) and the value shown there,
    /// linear between two. Places from 0 (the first) to 1 (the last), increasing; values increasing (a flat piece of equal
    /// values is allowed); 2 to 64 points.</summary>
    /// <example><c>UiSliderScale.Piecewise([(0, 0), (0.5f, 10), (1, 100)])</c>: 0 to 10 on the first half of the track,
    /// 10 to 100 on the second.</example>
    /// <exception cref="ArgumentException">The points do not make such a track.</exception>
    public static UiSliderScale Piecewise(IReadOnlyList<(float Position, float Value)> points)
    {
        ArgumentNullException.ThrowIfNull(points);
        if (points.Count is < 2 or > WidgetsNative.KnotsMax) throw new ArgumentException($"A piecewise slider takes 2 to {WidgetsNative.KnotsMax} points.", nameof(points));
        var k = new WidgetsNative.Knot[points.Count];
        for (var i = 0; i < k.Length; i++)
        {
            var (at, value) = points[i];
            if (!float.IsFinite(at) || !float.IsFinite(value)) throw new ArgumentException("Every point is a finite number.", nameof(points));
            if (i > 0 && (!(at > k[i - 1].At) || value < k[i - 1].Value))
                throw new ArgumentException("The points' places increase and their values do not fall.", nameof(points));
            k[i] = new WidgetsNative.Knot { At = at, Value = value };
        }
        if (k[0].At != 0 || k[^1].At != 1) throw new ArgumentException("The points run from place 0 to place 1.", nameof(points));
        if (!(k[^1].Value > k[0].Value)) throw new ArgumentException("The last value is above the first.", nameof(points));
        return new UiSliderScale(k, "Piecewise");
    }

    private static void Ends(float min, float max)
    {
        if (!float.IsFinite(min) || !float.IsFinite(max)) throw new ArgumentException("The ends are finite numbers.");
        if (!(max > min)) throw new ArgumentException("The slider's end is above its start.", nameof(max));
    }

    /// <summary>The place of the track (0 to 1) that shows <paramref name="value"/> (0 below <see cref="Min"/> or NaN, 1 above
    /// <see cref="Max"/>; on a flat piece, its start). kiln.ui.widgets places the knob by the same rule.</summary>
    public float ToPosition(float value)
    {
        var k = _knots;
        if (float.IsNaN(value) || value <= k[0].Value) return 0;
        if (value > k[^1].Value) return 1;
        for (var i = 1; i < k.Length; i++)
        {
            if (value > k[i].Value) continue;
            var span = (double)k[i].Value - k[i - 1].Value;
            return span > 0 ? (float)(k[i - 1].At + (k[i].At - k[i - 1].At) * (((double)value - k[i - 1].Value) / span)) : k[i - 1].At;
        }
        return 1;
    }

    /// <summary>The value the track shows at <paramref name="position"/> (0 to 1; outside: the end's value).</summary>
    public float ToValue(float position)
    {
        var k = _knots;
        if (!(position > 0)) return k[0].Value;
        if (position >= 1) return k[^1].Value;
        for (var i = 1; i < k.Length; i++)
        {
            if (position > k[i].At) continue;
            return (float)(k[i - 1].Value + ((double)k[i].Value - k[i - 1].Value) * ((position - k[i - 1].At) / (k[i].At - k[i - 1].At)));
        }
        return k[^1].Value;
    }

    /// <summary>The knots for kiln.ui.widgets' slider_map.</summary>
    internal WidgetsNative.Knot[] Knots => _knots;

    /// <summary>The scale's kind and ends: "Logarithmic 1..100000".</summary>
    public override string ToString() => $"{DisplayName} {Min.ToString(System.Globalization.CultureInfo.InvariantCulture)}..{Max.ToString(System.Globalization.CultureInfo.InvariantCulture)}";
}

public sealed unsafe partial class UiDraw
{
    /// <summary>
    /// A slider in the game's look over <paramref name="scale"/>'s track (<see cref="UiSliderScale.Log"/>, <see
    /// cref="UiSliderScale.Piecewise"/>): the knob sits where the scale puts <paramref name="value"/>, a drag follows the
    /// scale, left / right and the d-pad move the knob 1 % of the track (10 % with LT / RT held) and at least one
    /// <paramref name="step"/>, as does a wheel notch; the value is snapped to <paramref name="step"/> (0: none) and typed
    /// as a value. Everything else as <see cref="ValueSlider(string, ref float, float, float, float, string, UiWidgetOptions)"/>
    /// (the format, the label, the gesture, <see cref="UiWidgetState.Committed"/>). On a kiln.ui older than 0.2.0-dev.32.23
    /// the track is linear between the scale's ends. True on every frame <paramref name="value"/> changes. Experimental
    /// (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ValueSlider(string label, ref float value, UiSliderScale scale, float step = 0, string format = "", UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        ArgumentNullException.ThrowIfNull(scale);
        var t = WidgetsNative.T3;
        if (t == null || t->SliderMap == null) return ValueSlider(label, ref value, scale.Min, scale.Max, step, format, options);
        NextWidth(options.Width);
        var v = value;
        var id = Utf8.Of(label);
        var knots = scale.Knots;
        uint r;
        fixed (WidgetsNative.Knot* k = knots)
            r = Noted(t->SliderMap(id, Shown(id, label), &v, k, (uint)knots.Length, step, Utf8.Of(WidgetsNative.SliderFormat(format)),
                options.Flags, Utf8.Of(options.Error)));
        SliderDone(r);
        value = v;
        return Has(r, WidgetsNative.Changed);
    }

    // ---- the slider's commit (UiWidgetState.Committed) ----

    // the sliders in a gesture (a drag, a held key) by id, and the overlay frame each was last drawn; the slider that
    // committed last and its frame (LastWidget answers Committed for it, in that frame)
    private static readonly Dictionary<uint, ulong> SliderGestures = [];
    private static uint _committedId;
    private static ulong _committedFrame;

    /// <summary>A slider answered <paramref name="result"/>: its gesture is followed, and whether its value is the one to
    /// send now is kept for <see cref="LastWidget"/>.</summary>
    private void SliderDone(uint result)
    {
        var w = W;
        if (w == null || w->GetState == null) return;
        var s = new WidgetsNative.State { Size = (uint)sizeof(WidgetsNative.State) };
        if (w->GetState(&s) != 0) return;
        var frame = FrameNumber;
        var was = SliderGestures.ContainsKey(s.Id);
        var commit = SliderCommit.Commits(was, result, out var still);
        if (still) SliderGestures[s.Id] = frame;
        else SliderGestures.Remove(s.Id);
        if (SliderGestures.Count > 32)  // sliders that went away mid-gesture (a closed window): forget the old ones
            foreach (var (id, seen) in SliderGestures.ToArray())
                if (frame - seen > 600) SliderGestures.Remove(id);
        (_committedId, _committedFrame) = commit ? (s.Id, frame) : (0u, 0ul);
    }

    /// <summary>The slider drawn last committed in this frame (<see cref="UiWidgetState.Committed"/>).</summary>
    private bool CommittedNow(uint id) => id != 0 && id == _committedId && _committedFrame == FrameNumber;

    /// <summary>Tests: no slider in a gesture.</summary>
    internal static void ResetSlidersForTests()
    {
        SliderGestures.Clear();
        (_committedId, _committedFrame) = (0u, 0ul);
    }
}

/// <summary>When a slider's value is the one to send (<see cref="UiWidgetState.Committed"/>).</summary>
internal static class SliderCommit
{
    /// <summary>A slider in a gesture before this frame (<paramref name="inGesture"/>) answered <paramref name="result"/>:
    /// commit now (a gesture ended: a drag or a held key or d-pad let go; a typed value submitted; a change outside any
    /// gesture: a wheel notch), and whether a gesture goes on after this frame (<paramref name="still"/>).</summary>
    internal static bool Commits(bool inGesture, uint result, out bool still)
    {
        bool begin = (result & WidgetsNative.GestureBegin) != 0, end = (result & WidgetsNative.GestureEnd) != 0;
        still = (inGesture || begin) && !end;
        if (end || (result & WidgetsNative.Submitted) != 0) return true;
        return (result & WidgetsNative.Changed) != 0 && !still && (result & WidgetsNative.Active) == 0;
    }
}
