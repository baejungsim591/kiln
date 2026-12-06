// SPDX-License-Identifier: MIT
// The kit's amount stepper (UiKit.Stepper, 0.2.0-dev.32.24): [-] value [+] for a whole amount between two ends, what the Busy
// Hands 0.2.12 rewrite built by hand from two compact buttons and a plate. Both buttons are the game's (ActionButton), so the
// mouse, Enter and A press them and the d-pad moves between them; the signs are drawn as bars (no glyph the game's font may
// lack); a button whose way is at its end is dimmed. A press steps once, ten times with Shift or one trigger held, a hundred
// times with Ctrl or both triggers. The steps are fixed, or round numbers that grow with the amount (1, 5, 50, 500, 5000).
// The arithmetic (UiStepper) has no drawing in it and is what the tests check. Render thread.
using System.Diagnostics.CodeAnalysis;
using System.Globalization;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>How far one press of a <see cref="UiKit.Stepper"/> goes: one step, ten, or a hundred.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiStepSize
{
    /// <summary>One step.</summary>
    Normal = 0,
    /// <summary>Ten steps: Shift held, or one controller trigger.</summary>
    Big = 1,
    /// <summary>A hundred steps: Ctrl held, or both triggers.</summary>
    Huge = 2,
}

/// <summary>How a <see cref="UiKit.Stepper"/> steps and looks: <c>new() { Step = 5, Tip = "Crafts to keep" }</c>. The default
/// steps by round amounts and draws the normal size.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly struct UiStepperOptions
{
    /// <summary>One step (above 0). 0: round amounts that grow with the value (1 below 10, 5 below 100, 50 below 1,000, 500
    /// below 10,000, then 5,000), and a press from between two of them lands on the next one (195 down: 150).</summary>
    public long Step { get; init; }

    /// <summary>The words of the tip over both buttons (what the amount is); Kiln adds the big-step keys to it. Null: only
    /// those.</summary>
    public string? Tip { get; init; }

    /// <summary>The text on the plate between the buttons ("1.2k", "3 stacks"). Null: the amount in the player's culture
    /// (1,250).</summary>
    public string? Text { get; init; }

    /// <summary>Neither button takes input (both dimmed) and the amount is drawn muted.</summary>
    public bool Disabled { get; init; }

    /// <summary>The smaller buttons (40 units tall, as a compact <see cref="UiDraw.ActionButton"/>), for an inspector.</summary>
    public bool Compact { get; init; }

    /// <summary>The plate's least width in UI units (0: 128); it grows to its text.</summary>
    public float PlateWidth { get; init; }
}

/// <summary>The stepper's arithmetic (<see cref="UiKit.Stepper"/>), for a mod that steps an amount its own way (a key of its
/// own, a pad shortcut): the next value, whether a way is open, the step size the held keys ask for.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public static class UiStepper
{
    /// <summary>A step that way changes <paramref name="value"/>: false at that end of <paramref name="min"/>..<paramref
    /// name="max"/> (the stepper dims that button). A value outside the range can always step back into it.</summary>
    public static bool CanStep(long value, bool up, long min, long max)
    {
        if (min > max) (min, max) = (max, min);
        return up ? value < max : value > min;
    }

    /// <summary>The round step at <paramref name="value"/> (its size): 1 below 10, 5 below 100, 50 below 1,000, 500 below
    /// 10,000, then 5,000 (negative amounts by their size).</summary>
    public static long RoundStep(long value)
    {
        var a = value == long.MinValue ? long.MaxValue : Math.Abs(value);
        return a < 10 ? 1 : a < 100 ? 5 : a < 1000 ? 50 : a < 10_000 ? 500 : 5000;
    }

    /// <summary>
    /// The value one press makes from <paramref name="value"/>, kept in <paramref name="min"/>..<paramref name="max"/>.
    /// <paramref name="step"/> above 0 is a fixed step (the press adds or takes <c>step</c>, ten or a hundred of them);
    /// 0 steps by round amounts (<see cref="RoundStep"/>): going up lands on the next multiple of the step, going down from
    /// between two multiples on the one below (195 down by 50: 150). Never overflows.
    /// </summary>
    public static long Next(long value, bool up, long min, long max, long step = 0, UiStepSize size = UiStepSize.Normal)
    {
        if (min > max) (min, max) = (max, min);
        var times = size switch { UiStepSize.Huge => 100, UiStepSize.Big => 10, _ => 1 };
        // in 128 bits: no step, multiple or sum can overflow, and the end clamps it back
        Int128 v = value, next;
        if (step > 0)
        {
            var by = (Int128)step * times;
            next = up ? v + by : v - by;
        }
        else
        {
            // the step of the amount the press leaves from: down from 100 steps by the step below it (5), not 50's
            Int128 s = RoundStep(up || value == long.MinValue ? value : value - 1) * times;
            var floor = v - ((v % s) + s) % s;  // rounded down to a multiple of s
            next = up ? floor + s : floor == v ? v - s : floor;
        }
        return (long)Int128.Clamp(next, min, max);
    }

    /// <summary>The step size the keys and triggers held now ask for: Ctrl or both triggers (pulled past half) a hundred,
    /// Shift or one trigger ten, else one.</summary>
    public static UiStepSize SizeOf(KeyMods mods, float leftTrigger, float rightTrigger)
    {
        bool lt = leftTrigger > 0.5f, rt = rightTrigger > 0.5f;
        if ((mods & KeyMods.Ctrl) != 0 || (lt && rt)) return UiStepSize.Huge;
        if ((mods & KeyMods.Shift) != 0 || lt || rt) return UiStepSize.Big;
        return UiStepSize.Normal;
    }
}

public sealed partial class UiKit
{
    // the stepper's buttons and gaps in UI units (the Busy Hands stepper's), and its plate's least width and padding
    private const float StepperButton = 58, StepperGap = 6, StepperPlate = 128, StepperPlatePad = 28, StepperText = 21;

    /// <summary>The rectangle (screen pixels) of the <see cref="Stepper"/> drawn last, from its [-] button's left to its [+]
    /// button's right: for what goes beside or under it.</summary>
    public UiRect LastStepper { get; private set; }

    /// <summary>
    /// The amount stepper at (<paramref name="x"/>, <paramref name="y"/>) screen pixels: a [-] button, the amount on a sunken
    /// plate, a [+] button. Both are the game's buttons: the mouse, Enter and A press them, the d-pad moves between them, and
    /// they play the game's sounds. A press steps <paramref name="value"/> once, ten times with Shift or one controller
    /// trigger held, a hundred times with Ctrl or both triggers (<see cref="UiStepper.Next"/>), kept in <paramref
    /// name="min"/>..<paramref name="max"/>; the button whose way is at its end is dimmed. The tip over the buttons is
    /// <see cref="UiStepperOptions.Tip"/> with those keys. True on the frame a press changed <paramref name="value"/>;
    /// <see cref="LastStepper"/> is its rectangle after the call. <paramref name="id"/> keeps the buttons apart from every
    /// other widget in the window ("bh.run42").
    /// </summary>
    /// <example><code>
    /// if (k.Stepper("ledger.target", x, y, ref _target, 1, 1_000_000, new() { Tip = "The stock to keep", Compact = true }))
    ///     _dirty = true;
    /// var after = k.LastStepper;   // a "Set" button beside it: after.X + after.Width + k.U(12)
    /// </code></example>
    public bool Stepper(string id, float x, float y, ref long value, long min, long max, UiStepperOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        var ui = Draw;
        var text = options.Text ?? value.ToString("N0", CultureInfo.CurrentCulture);
        var (bw, h, plate) = StepperParts(text, options);
        var input = UiWidgets.Input;
        var size = UiStepper.SizeOf(ui.HeldMods, input.LeftTrigger, input.RightTrigger);
        var tip = StepperTip(options.Tip);
        var before = value;

        if (StepButton(ui, id + ".down", x, y, bw, h, options, !UiStepper.CanStep(value, false, min, max), false, tip))
            value = UiStepper.Next(value, false, min, max, options.Step, size);

        var px = x + bw + U(StepperGap);
        Rect(px, y, px + plate, y + h, TokenColor(UiToken.Field));
        Rect(px, y, px + plate, y + h, TokenColor(UiToken.FieldEdge), Math.Max(1, U(1)));
        var shown = Fit(text, GameTextStyle.UiControl, StepperText, Math.Max(0, plate - U(12)));
        var (tw, th) = Measure(shown, GameTextStyle.UiControl, StepperText);
        Text(px + (plate - tw) / 2, y + (h - th) / 2, shown, GameTextStyle.UiControl, StepperText, options.Disabled ? UiToken.Muted : UiToken.Ink);

        var plusX = px + plate + U(StepperGap);
        if (StepButton(ui, id + ".up", plusX, y, bw, h, options, !UiStepper.CanStep(value, true, min, max), true, tip))
            value = UiStepper.Next(value, true, min, max, options.Step, size);

        LastStepper = new UiRect(x, y, plusX + bw - x, h);
        return value != before;
    }

    /// <summary>The width in pixels a <see cref="Stepper"/> takes with <paramref name="text"/> on its plate (the amount as
    /// it will show), for laying out what goes beside it before you draw it.</summary>
    public float StepperWidth(string text, UiStepperOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(text);
        var (bw, _, plate) = StepperParts(text, options);
        return 2 * bw + 2 * U(StepperGap) + plate;
    }

    // the buttons' width and height and the plate's width, pixels
    private (float Button, float Height, float Plate) StepperParts(string text, in UiStepperOptions o)
    {
        var h = U(o.Compact ? CompactButtonUnits : Tokens.Metric(UiMetric.ButtonHeight));
        var least = U(o.PlateWidth > 0 ? o.PlateWidth : StepperPlate);
        var plate = Math.Max(least, Measure(text, GameTextStyle.UiControl, StepperText).Width + U(StepperPlatePad));
        return (U(StepperButton), h, plate);
    }

    // the tip: the caller's words and the big-step keys, made once per text
    private string? _stepTipFor, _stepTip;
    private string StepperTip(string? tip)
    {
        var hint = KilnText.T("widgets.stepper.hint");
        var key = (tip ?? "") + "\n" + hint;
        if (_stepTipFor != key) (_stepTipFor, _stepTip) = (key, string.IsNullOrEmpty(tip) ? hint : $"{tip} ({hint})");
        return _stepTip!;
    }

    // One of the stepper's buttons, its sign drawn as bars over it; true when pressed (never while dimmed).
    private bool StepButton(UiDraw ui, string id, float x, float y, float w, float h, in UiStepperOptions o, bool atEnd, bool plus, string tip)
    {
        var dim = o.Disabled || atEnd;
        ui.PlaceNextWidget(x, y, x + w, y + h);
        var pressed = ui.ActionButton("##" + id, UiButtonKind.Secondary, new UiWidgetOptions { Compact = o.Compact, Width = w / Scale, Disabled = dim });
        var b = ui.LastWidget;
        _ = ui.InfoTip(tip);
        // the sign at the middle of the button as drawn (its press travel included), else of the place asked
        float cx = b.Width > 0 ? (b.MinX + b.MaxX) / 2 : x + w / 2, cy = b.Height > 0 ? (b.MinY + b.MaxY) / 2 : y + h / 2;
        float arm = U(o.Compact ? 8 : 9), bar = Math.Max(1, U(2.5f));
        var ink = TokenColor(UiToken.Ink, dim ? 0.48f : 1);
        Rect(cx - arm, cy - bar / 2, cx + arm, cy + bar / 2, ink);
        if (plus) Rect(cx - bar / 2, cy - arm, cx + bar / 2, cy + arm, ink);
        return pressed && !dim;
    }

    /// <summary>kiln.ui.widgets' compact button height in units (widgets_state.h kButtonCompactHeight).</summary>
    internal const float CompactButtonUnits = 40;
}
