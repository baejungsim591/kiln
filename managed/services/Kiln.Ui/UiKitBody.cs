// SPDX-License-Identifier: MIT
// Kit helpers (0.2.0-dev.32.23): the game button's own size for a label (kiln.ui.widgets' button rule, widgets_state.h
// button_width: the label plus 19 units each side, at least 170 units, 120 compact; the theme's button height, 40 units
// compact), a button placed at a point in that size, and an inspector's scrolling body with the thin rail right of its text
// column (Kiln's Commands detail; what Busy Hands' and the storage terminal's Look.BeginBody / ButtonWidth copied).
// Render thread, inside a draw callback.
using System.Diagnostics.CodeAnalysis;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>An inspector's scrolling body (<see cref="UiKit.BeginBody"/>): its text column from <see cref="X0"/> to
/// <see cref="X1"/> and where its first line goes (<see cref="Top"/>, scrolled), in screen pixels.</summary>
/// <param name="X0">The text column's left edge.</param>
/// <param name="X1">The text column's right edge (the rail is right of it).</param>
/// <param name="Top">The first line's top, the scroll included: lay the body out down from here.</param>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly record struct UiBody(float X0, float X1, float Top)
{
    /// <summary>The text column's width in pixels.</summary>
    public float Width => X1 - X0;
}

public sealed partial class UiKit
{
    // kiln.ui.widgets' button (widgets_state.h): 19 units of padding each side of the label, at least 170 units wide (120
    // compact), the theme's button height (40 units compact)
    internal const float ButtonPadUnits = 19, ButtonMinUnits = 170, CompactButtonMinUnits = 120, CompactButtonHeightUnits = 40;

    // the body's gutter right of the text column: the rail 8 units out, 4 wide
    internal const float BodyGutterUnits = 14, BodyRailUnits = 8;

    /// <summary>
    /// The size in pixels <see cref="UiDraw.ActionButton"/> gives a button with <paramref name="label"/> (the part before
    /// "##"): the label in the button's type with the game's padding, at least 170 units wide (120 when
    /// <paramref name="compact"/>) and at least <paramref name="minUnits"/>; the theme's button height (40 units compact).
    /// For laying out a row of buttons (right-aligned, two side by side) before drawing them. Since 0.2.0-dev.32.23.
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public (float Width, float Height) ButtonSize(string label, bool compact = false, float minUnits = 0)
    {
        ArgumentNullException.ThrowIfNull(label);
        var cut = label.IndexOf("##", StringComparison.Ordinal);
        var shown = cut >= 0 ? label[..cut] : label;
        var w = Math.Max(Measure(shown, GameTextStyle.UiButton).Width + U(2 * ButtonPadUnits),
            U(Math.Max(compact ? CompactButtonMinUnits : ButtonMinUnits, float.IsFinite(minUnits) ? minUnits : 0)));
        return (w, ButtonHeight(compact));
    }

    /// <summary>The game button's height in pixels: the theme's (<see cref="UiMetric.ButtonHeight"/>), 40 units
    /// <paramref name="compact"/>. Since 0.2.0-dev.32.23.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public float ButtonHeight(bool compact = false) => U(compact ? CompactButtonHeightUnits : Tokens.Metric(UiMetric.ButtonHeight));

    /// <summary>
    /// A game button (<see cref="UiDraw.ActionButton"/>) with its top left at (<paramref name="x"/>, <paramref name="y"/>)
    /// screen pixels in its own size (<see cref="ButtonSize"/>; <paramref name="options"/>' Compact and Width count, Width
    /// in units), at most <paramref name="maxWidth"/> pixels wide (0: any). True when clicked or activated, never while
    /// Disabled. Its rectangle is <see cref="LastButton"/> after the call; an <see cref="UiDraw.InfoTip"/> straight after it
    /// is its tip. Since 0.2.0-dev.32.23.
    /// </summary>
    /// <example><code>
    /// var (w, h) = k.ButtonSize("Clear all", compact: true);
    /// if (k.ButtonAt(right - w, y, "Clear all", UiButtonKind.Secondary, new() { Compact = true })) ClearAll();
    /// </code></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ButtonAt(float x, float y, string label, UiButtonKind kind = UiButtonKind.Secondary, UiWidgetOptions options = default,
        float maxWidth = 0)
    {
        ArgumentNullException.ThrowIfNull(label);
        var (w, h) = ButtonSize(label, options.Compact);
        if (options.Width > 0 && float.IsFinite(options.Width)) w = U(options.Width);
        if (maxWidth > 0 && w > maxWidth) w = maxWidth;
        LastButton = new UiRect(x, y, w, h);
        Draw.PlaceNextWidget(x, y, x + w, y + h);
        return Draw.ActionButton(label, kind, options with { Width = 0 }) && !options.Disabled;
    }

    /// <summary>The rectangle of the last <see cref="ButtonAt"/> in screen pixels.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiRect LastButton { get; private set; }

    /// <summary>
    /// Starts an inspector's scrolling body, as Kiln's Commands detail: a region from <paramref name="top"/> to
    /// <paramref name="bottom"/> whose text column is <paramref name="x0"/> to <paramref name="x1"/>, with the game's thin
    /// rail and gold thumb right of it (in the 14 units after <paramref name="x1"/>; leave them free). The wheel scrolls it
    /// under the pointer, the right stick under the focus, and the d-pad and the arrows move into and through its widgets
    /// as if they were the window's own (it is no separate stop). Lay the body out down from the answer's
    /// <see cref="UiBody.Top"/> and always end it with <see cref="EndBody"/>, with where the content ended. Since
    /// 0.2.0-dev.32.23.
    /// </summary>
    /// <example><code>
    /// var body = k.BeginBody("ledger.detail", x0, x1, headBottom, footTop);
    /// var y = body.Top;
    /// y += k.Paragraph(body.X0, y, body.Width, entry.Text, GameTextStyle.UiBody, 21, UiToken.Sub) + k.U(8);
    /// if (k.ButtonAt(body.X0, y, "Pin", UiButtonKind.Secondary, new() { Compact = true })) Pin(entry);
    /// k.EndBody(k.LastButton.Y + k.LastButton.Height);
    /// </code></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiBody BeginBody(string id, float x0, float x1, float top, float bottom)
    {
        ArgumentNullException.ThrowIfNull(id);
        At(x0, top);
        Draw.BeginChild(id, Math.Max(U(1), x1 - x0) + U(BodyGutterUnits), Math.Max(U(40), bottom - top), UiChildFlags.NavFlattened,
            UiWindowFlags.NoBackground | UiWindowFlags.NoScrollbar);
        var c = Draw.Cursor;
        return new UiBody(c.WindowX, c.WindowX + c.WindowWidth - U(BodyGutterUnits), c.WindowY - c.ScrollY);
    }

    /// <summary>Ends <see cref="BeginBody"/>: the body scrolls as far as <paramref name="end"/> (the bottom of what you drew,
    /// in the same scrolled pixels as <see cref="UiBody.Top"/>) and its rail shows when it is longer than its region.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void EndBody(float end)
    {
        var ui = Draw;
        var c = ui.Cursor;
        At(c.WindowX, end);
        ui.Space(1, 1);  // the region's height: an empty item at the content's end
        c = ui.Cursor;
        ScrollRail(c.WindowX + c.WindowWidth - U(BodyGutterUnits - BodyRailUnits), c.WindowY + U(6), c.WindowY + c.WindowHeight - U(6),
            c.ScrollY, c.ScrollMaxY);
        ui.EndChild();
    }
}
