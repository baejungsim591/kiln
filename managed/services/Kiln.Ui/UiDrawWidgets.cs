// SPDX-License-Identifier: MIT
// UiDraw's game-look widgets over kiln.ui.widgets (kiln_ui_widgets.h, WidgetsNative.cs): the redesign's buttons, toggles,
// check boxes, sliders, drop-downs, fields, search, tabs, dividers, value rows, badges, key hints, info tips, panels,
// list rows, cards, item slots, meters and the hint bar (the design's plate 13), drawn by Kiln with the game's own art,
// type and sounds. New names, not overloads: Button, Checkbox, Slider, InputText, TextField, Combo, Selectable and the tab
// calls keep their shipped shapes (Kiln.Contract.Tests' OldCallShapesTests). Experimental (KILNX033) while the redesign
// lands in 0.2.0-dev.32.2. Types: UiWidgetTypes.cs.
using System.Diagnostics.CodeAnalysis;
using System.Text;

#pragma warning disable KILNX033 // this file defines the experimental surface

namespace Kiln;

public sealed unsafe partial class UiDraw
{
    private static WidgetsNative.Table* W => WidgetsNative.T;

    // the sizes an item's icon is read at (UI units): a row's icon slot (UiMetric.ListIcon), a card's picture, a slot
    private const float ListIconUnits = 56, CardImageUnits = 128, SlotImageUnits = 96;

    // A label follows Dear ImGui's id rules: "Remove##mod42" shows "Remove" and is told apart by the whole string. The shown
    // part is the id's own UTF-8 cut before "##" (no copy of the string per frame; "##" is ASCII, so the cut is a character
    // boundary).
    private static NativeStr Shown(NativeStr id, string label)
    {
        var i = label.IndexOf("##", StringComparison.Ordinal);
        if (i >= 0) id.Len = (nuint)Encoding.UTF8.GetByteCount(label.AsSpan(0, i));
        return id;
    }

    // -FLT_MIN: Dear ImGui's "the rest of the line". Not a subnormal: a thread that flushes denormals to zero would read
    // that as 0 (the widget's own width).
    private const float FillWidth = -1.17549435E-38f;

    // UiWidgetOptions.Width for the widgets that take kiln.ui's next item width (UI units to pixels at the widgets' scale here,
    // UiWindowChrome.WidgetScale; negative: all of it)
    private static void NextWidth(float units)
    {
        if (units == 0 || float.IsNaN(units)) return;
        var t = T3;
        if (t == null) return;
        t->SetNextItemWidth(units > 0 ? units * UiWindowChrome.WidgetScale : FillWidth);
    }

    // A kiln.ui image handle for a picture drawn about `units` UI units across (an item's icon is read at that size).
    private static ulong ImageHandle(UiImage? image, float units) => ImagePixels(image, units * UiWindowChrome.WidgetScale);

    // ... about `pixels` across.
    private static ulong ImagePixels(UiImage? image, float pixels)
    {
        if (image is null) return 0;
        if (image.Item is { } item) return ItemIcons.Handle(item, pixels, out _, out _);
        return image.Handle;
    }

    private static bool Has(uint result, uint bit) => (result & bit) != 0;

    // An interactive widget's result, noted for the Kiln shell (UiWidgets.HeldBack: a widget that had Esc / B).
    private uint Noted(uint result)
    {
        UiWidgets.Note(FrameNumber, result);
        return result;
    }

    // ---- layout and state ----

    /// <summary>
    /// The next game-look widget fills (<paramref name="x0"/>, <paramref name="y0"/>)-(<paramref name="x1"/>, <paramref
    /// name="y1"/>) screen pixels instead of going at the cursor, for a page laid out by hand; the cursor does not move. Only
    /// the next widget. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void PlaceNextWidget(float x0, float y0, float x1, float y1)
    {
        var w = W;
        if (w != null) w->Place(x0, y0, x1, y1);
    }

    /// <summary>
    /// The game-look widget drawn last (after a <see cref="UiScrollList"/>: the list): what it did this frame
    /// (<see cref="UiWidgetState.GestureBegin"/> and <see cref="UiWidgetState.GestureEnd"/> frame one Undo step,
    /// <see cref="UiWidgetState.Submitted"/>, <see cref="UiWidgetState.Cancelled"/>), its hover and focus, its rectangle.
    /// Default outside a draw callback or without kiln.ui.widgets. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetState LastWidget
    {
        get
        {
            var w = W;
            if (w == null) return default;
            var s = new WidgetsNative.State { Size = (uint)sizeof(WidgetsNative.State) };
            if (w->GetState(&s) != 0) return default;
            return new UiWidgetState((UiWidgetResult)s.Result, s.X0, s.Y0, s.X1, s.Y1, s.Id) { Committed = CommittedNow(s.Id) };
        }
    }

    // ---- controls ----

    /// <summary>
    /// A button in the game's look: the gold-trimmed stone for the main action (<see cref="UiButtonKind.Primary"/>), the
    /// plain stone, or the red ones for destructive actions. True on the frame it is activated (a click released over it, or
    /// A / Enter while focused). <see cref="UiWidgetOptions.Width"/> in UI units: 0 fits the label (at least 170 units),
    /// negative fills the line. The label follows Dear ImGui's id rules ("Remove##mod42"). Experimental (KILNX033).
    /// </summary>
    /// <example><c>if (ui.ActionButton("Remove", UiButtonKind.Destructive, new() { Disabled = busy })) AskFirst();</c></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ActionButton(string label, UiButtonKind kind = UiButtonKind.Primary, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        var w = W;
        if (w == null) return false;
        var id = Utf8.Of(label);
        var r = Noted(w->Button(id, Shown(id, label), (uint)kind, options.Width, options.Flags, Utf8.Of(options.Error)));
        return Has(r, WidgetsNative.Clicked);
    }

    /// <summary>
    /// The game's switch, with <paramref name="label"/> after it (a label of only an id, "##sound", shows the state's word:
    /// On / Off in the player's language). A click, A or Enter flips <paramref name="value"/>; true on that frame (sound
    /// Toggle). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool Toggle(string label, ref bool value, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var v = value ? (byte)1 : (byte)0;
        var id = Utf8.Of(label);
        var shown = Shown(id, label);
        // only an id: the state's word in the player's language (kiln.ui's own fallback is English)
        if (shown.Len == 0) shown = Utf8.Of(value ? KilnText.T("widgets.on") : KilnText.T("widgets.off"));
        var r = Noted(w->Toggle(id, shown, &v, options.Flags, Utf8.Of(options.Error)));
        value = v != 0;
        return Has(r, WidgetsNative.Changed);
    }

    /// <summary>
    /// A check box in the game's look with <paramref name="label"/> after it. A click, A or Enter flips <paramref
    /// name="value"/>; true on that frame. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool CheckOption(string label, ref bool value, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var v = value ? (byte)1 : (byte)0;
        var id = Utf8.Of(label);
        var r = Noted(w->Check(id, Shown(id, label), &v, options.Flags, Utf8.Of(options.Error)));
        value = v != 0;
        return Has(r, WidgetsNative.Changed);
    }

    /// <summary>
    /// A slider in the game's look from <paramref name="min"/> to <paramref name="max"/> in steps of <paramref
    /// name="step"/> (0: continuous), with the value as text after it; true on every frame <paramref name="value"/> changes.
    /// <paramref name="format"/> is printf-style with exactly one float conversion (<c>%f %e %g %a</c> or their capitals, with
    /// flags <c>- + space # 0</c> and at most two digits each of width and precision) and any words around it, a literal %
    /// written %% ("%.0f m", "%.1f%%"), under 64 bytes of UTF-8; empty: the step's digits. Any other format (%s, %d, a
    /// second conversion, '*', a length modifier, a NUL) is never handed to the C runtime: the step's digits show instead,
    /// so a format read from a config file or typed by a player is safe to pass. A drag is one gesture (<see cref="LastWidget"/>:
    /// <see cref="UiWidgetState.GestureBegin"/> ... <see cref="UiWidgetState.GestureEnd"/>, one Undo step); left / right and
    /// the d-pad move one step, LT / RT held ten. The mouse wheel changes it by one step only after the pointer has rested on
    /// it (so a page scrolled past it never changes it). Clicking the value (or A / Enter on it) types a number: Enter
    /// commits (<see cref="UiWidgetState.Submitted"/>, clamped and snapped), Esc / B cancels. To send the value once, when the
    /// player is done (a drag or a held key let go, a typed value, a wheel notch), read <see cref="UiWidgetState.Committed"/>
    /// of <see cref="LastWidget"/> after it (since 0.2.0-dev.32.24). A non-linear track: the <see cref="UiSliderScale"/>
    /// overload. A label of only an id ("##volume") draws no label. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ValueSlider(string label, ref float value, float min, float max, float step = 0, string format = "",
        UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var v = value;
        var id = Utf8.Of(label);
        var r = Noted(w->Slider(id, Shown(id, label), &v, min, max, step, Utf8.Of(WidgetsNative.SliderFormat(format)), options.Flags,
            Utf8.Of(options.Error)));
        SliderDone(r);
        value = v;
        return Has(r, WidgetsNative.Changed);
    }

    /// <summary>
    /// A drop-down in the game's look: the chosen one of <paramref name="choices"/> in a sunken box with a chevron; a click,
    /// A or Enter opens the list in the game's pop-up box. True on the frame a choice sets <paramref name="index"/>. An index
    /// outside the choices shows the box empty. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool Dropdown(string label, ref int index, IReadOnlyList<string> choices, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        ArgumentNullException.ThrowIfNull(choices);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var list = WidgetsNative.Strings(choices);
        var i = index;
        var id = Utf8.Of(label);
        var r = Noted(w->Dropdown(id, Shown(id, label), &i, list, (uint)choices.Count, options.Flags, Utf8.Of(options.Error)));
        index = i;
        return Has(r, WidgetsNative.Changed);
    }

    /// <summary>
    /// A one-line text field in the game's look editing <paramref name="text"/> (at most <paramref name="maxBytes"/> UTF-8
    /// bytes, 2..65536), with <paramref name="placeholder"/> in italics while it is empty; true on every frame the text
    /// changes. Typing is one gesture (<see cref="LastWidget"/>: GestureBegin ... GestureEnd); Enter answers
    /// <see cref="UiWidgetState.Submitted"/>; Esc or B drops the edit (<see cref="UiWidgetState.Cancelled"/>): the text goes
    /// back to what it was when typing began, and the call answers true if that differs. A text that does not
    /// fit (or holds a NUL) is shown cut and disabled, and <paramref name="text"/> stays as it is. A label of only an id
    /// ("##name") draws no label. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool TextBox(string label, ref string text, string placeholder = "", int maxBytes = 256, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(label);
        ArgumentNullException.ThrowIfNull(text);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        maxBytes = Math.Clamp(maxBytes, 2, 1 << 16);
        if (_textBuf == null || _textBuf.Length < maxBytes + 1) _textBuf = GC.AllocateArray<byte>(maxBytes + 1, pinned: true);
        var whole = Fill(text, _textBuf, maxBytes);
        var flags = options.Flags | (whole ? 0 : WidgetsNative.FDisabled);
        uint r;
        var id = Utf8.Of(label);
        fixed (byte* p = _textBuf)
            r = Noted(w->TextField(id, Shown(id, label), p, (nuint)(maxBytes + 1), Utf8.Of(placeholder), flags, Utf8.Of(options.Error)));
        if (!whole || !Has(r, WidgetsNative.Changed)) return false;
        text = ReadBack(_textBuf, maxBytes);
        return true;
    }

    /// <summary>
    /// A search box in the game's look: the magnifier, <paramref name="placeholder"/> while it is empty, and an "X" inside its
    /// right end while it holds a term that erases the term in one click. True on every frame <paramref name="text"/>
    /// changes (typing, the X, Esc on a box that holds a term, X / Square on a focused box). Esc on an empty box leaves it
    /// (<see cref="UiWidgetState.Cancelled"/>); Enter answers <see cref="UiWidgetState.Submitted"/>. Ctrl+F and Y / Triangle
    /// focus the first search box of the frame (<see cref="UiWidgetOptions.NoFindKeys"/> opts one out). Up to 256 bytes of
    /// UTF-8 are typed (a longer term set by code is kept whole). Experimental (KILNX033).
    /// </summary>
    /// <example><c>if (ui.SearchField("##find", ref _term, "Search mods")) _list.ScrollToTop();</c></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool SearchField(string id, ref string text, string placeholder = "", UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        ArgumentNullException.ThrowIfNull(text);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var maxBytes = Math.Clamp(Math.Max(256, Encoding.UTF8.GetByteCount(text)), 2, 1 << 16);
        if (_textBuf == null || _textBuf.Length < maxBytes + 1) _textBuf = GC.AllocateArray<byte>(maxBytes + 1, pinned: true);
        var whole = Fill(text, _textBuf, maxBytes);
        var flags = options.Flags | (whole ? 0 : WidgetsNative.FDisabled);
        uint r;
        fixed (byte* p = _textBuf)
            r = Noted(w->Search(Utf8.Of(id), p, (nuint)(maxBytes + 1), Utf8.Of(placeholder), flags, Utf8.Of(options.Error)));
        if (!whole || !Has(r, WidgetsNative.Changed)) return false;
        text = ReadBack(_textBuf, maxBytes);
        return true;
    }

    private static string ReadBack(byte[] buffer, int maxBytes)
    {
        var len = Array.IndexOf(buffer, (byte)0, 0, maxBytes + 1);
        return Encoding.UTF8.GetString(buffer, 0, len < 0 ? maxBytes : len);
    }

    /// <summary>
    /// Tabs in the game's look: <paramref name="labels"/> as letter-spaced capitals over a rule, the chosen one in ink with the
    /// gold rule under it. A click, or left / right while focused, sets <paramref name="selected"/>; true on that frame (sound
    /// Tab). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool TabStrip(string id, IReadOnlyList<string> labels, ref int selected, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        ArgumentNullException.ThrowIfNull(labels);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var list = WidgetsNative.Strings(labels);
        var s = selected;
        var r = Noted(w->Tabs(Utf8.Of(id), list, (uint)labels.Count, &s, options.Flags, Utf8.Of(options.Error)));
        selected = s;
        return Has(r, WidgetsNative.Changed);
    }

    /// <summary>
    /// A section caption in gold capitals, the diamond-tipped rule, and <paramref name="trailing"/> in muted type at its right
    /// end; an empty caption draws the rule alone. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void SectionDivider(string caption, string? trailing = null)
    {
        ArgumentNullException.ThrowIfNull(caption);
        var w = W;
        if (w != null) w->Divider(Utf8.Of(caption), Utf8.Of(trailing));
    }

    /// <summary>
    /// A key and value pair over a hairline (the key in the secondary colour on the left, the value right-aligned), as a
    /// mod's details show its version or author. Answers what it did (hover, focus). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetResult ValueRow(string key, string value, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(key);
        ArgumentNullException.ThrowIfNull(value);
        var w = W;
        if (w == null) return UiWidgetResult.None;
        NextWidth(options.Width);
        return (UiWidgetResult)w->ValueRow(Utf8.Of(key), Utf8.Of(value), options.Flags);
    }

    /// <summary>
    /// A state badge: <paramref name="tone"/>'s glyph and <paramref name="text"/> in its colour on a tinted ground ("On",
    /// "Needs restart"). Words always come with the colour. Answers what it did (hover). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetResult StateBadge(string text, UiTone tone, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(text);
        var w = W;
        if (w == null) return UiWidgetResult.None;
        return (UiWidgetResult)w->Badge(Utf8.Of(text), (uint)tone, options.Flags);
    }

    /// <summary>
    /// One key cap or controller glyph for <paramref name="action"/> (the device the player used last: see
    /// <see cref="UiWidgets.Input"/>) and <paramref name="label"/> after it. True when clicked with the mouse: a hint is a
    /// button for mouse players too. For a custom key legend or a dimmed hint use <see cref="HintBar"/>. Experimental
    /// (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool KeyHint(UiHintAction action, string label)
    {
        ArgumentNullException.ThrowIfNull(label);
        var w = W;
        return w != null && Has(w->Hint((uint)action, Utf8.Of(label)), WidgetsNative.Clicked);
    }

    /// <summary>
    /// A row of hints (the shell's footer, a dialog's foot), each the last-used device's key caps or controller glyph and its
    /// words. At the cursor the row starts there; after <see cref="PlaceNextWidget"/> it is right-aligned in that rectangle
    /// and centred in its height, like the game's own hint bar. A hint with an empty <see cref="UiHint.Label"/> belongs to
    /// the hint after it: (Previous, "") + (Next, "Sections") reads [Q][E] Sections. Answers the index of the hint clicked
    /// with the mouse this frame, else -1. Experimental (KILNX033).
    /// </summary>
    /// <example><c>static readonly UiHint[] Foot = [new(UiHintAction.Confirm, "Select"), new(UiHintAction.Back, "Back")];</c> once,
    /// then <c>ui.HintBar(Foot);</c> every frame (a list written in the call is a new one each frame).</example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public int HintBar(IReadOnlyList<UiHint> hints)
    {
        ArgumentNullException.ThrowIfNull(hints);
        var w = W;
        if (w == null) return -1;
        // no hints still goes to kiln.ui: it takes a PlaceNextWidget meant for the bar, which would otherwise move the next widget
        var n = hints.Count;
        var i = w->HintBar(n == 0 ? null : WidgetsNative.Hints(hints), (uint)n);
        return i >= 0 && i < n ? i : -1;
    }

    /// <summary>
    /// The size in pixels <see cref="HintBar"/> draws <paramref name="hints"/> with at the cursor: every hint, with the key
    /// caps or controller glyphs of the device the player used last and its words (measure it each frame: the device
    /// changes). For a foot that holds more than the bar (a message, a badge): size the rest by it, then give the bar what
    /// is left with <see cref="PlaceNextWidget"/> (placed narrower than this, the bar drops whole hints from its start).
    /// (0, 0) for no hints, outside a draw callback or without kiln.ui.widgets. Since 0.2.0-dev.32.9. Experimental
    /// (KILNX033).
    /// </summary>
    /// <example><code>
    /// var (barW, _) = ui.MeasureHintBar(Foot);
    /// var room = foot.Width - barW - k.U(24);   // what the message may take: k.Fit(message, ..., room)
    /// ui.PlaceNextWidget(foot.X + foot.Width - barW, foot.Y, foot.X + foot.Width, foot.Y + foot.Height);
    /// ui.HintBar(Foot);
    /// </code></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public (float Width, float Height) MeasureHintBar(IReadOnlyList<UiHint> hints)
    {
        ArgumentNullException.ThrowIfNull(hints);
        var t = WidgetsNative.T2;
        var n = hints.Count;
        if (t == null || t->HintBarSize == null || n == 0) return (0, 0);
        float w = 0, h = 0;
        t->HintBarSize(WidgetsNative.Hints(hints), (uint)n, &w, &h);
        return (float.IsFinite(w) ? Math.Max(0, w) : 0, float.IsFinite(h) ? Math.Max(0, h) : 0);
    }

    /// <summary>
    /// The design's tooltip (the pop-up surface with a gold-brown edge and a tail) with <paramref name="text"/>, over the
    /// widget drawn last while it is hovered or focused. Answers what it did (shown: hovered or focused). It is no widget
    /// of its own: <see cref="LastWidget"/> (and Dear ImGui's last item) still answer for the widget it is the tip of, so
    /// read <c>LastWidget</c> before or after it alike. For a line in the layout instead use <see cref="InfoLine"/>.
    /// Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetResult InfoTip(string text, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(text);
        var w = W;
        if (w == null) return UiWidgetResult.None;
        return (UiWidgetResult)w->InfoTip(Utf8.Of(text), options.Flags, Utf8.Of(options.Error));
    }

    /// <summary>
    /// The design's tooltip surface with <paramref name="text"/> drawn in the layout at the cursor (an inspector line beside a
    /// form), not as a pop-up. It is a widget in the layout: after it <see cref="LastWidget"/> is the line's (read the
    /// widget before's state first), and an <see cref="InfoTip"/> after it is the line's tip. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetResult InfoLine(string text, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(text);
        var w = W;
        if (w == null) return UiWidgetResult.None;
        NextWidth(options.Width);
        return (UiWidgetResult)w->InfoTip(Utf8.Of(text), options.Flags | WidgetsNative.FInline, Utf8.Of(options.Error));
    }

    /// <summary>
    /// The focus outline (gold, outside the rectangle) around (<paramref name="x0"/>, <paramref name="y0"/>)-(<paramref
    /// name="x1"/>, <paramref name="y1"/>) screen pixels, for rows a page draws by hand. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void FocusRing(float x0, float y0, float x1, float y1)
    {
        var w = W;
        if (w != null) w->FocusRing(x0, y0, x1, y1);
    }

    /// <summary>
    /// A panel in the game's look (a child region: <paramref name="style"/>'s surface, pattern and frame), <paramref
    /// name="width"/> x <paramref name="height"/> UI units (0: the space available; negative: the space available less that
    /// much). True: draw its contents, then call <see cref="EndGamePanel"/>. False: nothing to draw, do not call
    /// EndGamePanel. Panels nest. Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool BeginGamePanel(string id, UiPanelStyle style, float width = 0, float height = 0)
    {
        ArgumentNullException.ThrowIfNull(id);
        var w = W;
        return w != null && w->PanelBegin(Utf8.Of(id), (uint)style, width, height) != 0;
    }

    /// <summary>Ends a panel <see cref="BeginGamePanel"/> returned true for. Experimental (KILNX033).</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void EndGamePanel()
    {
        var w = W;
        if (w != null) w->PanelEnd();
    }

    // ---- lists ----

    /// <summary>
    /// A library row (82 units: the icon in a 56-unit slot, the name, a second line, a right-aligned text and a state badge)
    /// at the cursor; inside a <see cref="UiScrollList"/>, the next row's place. <see cref="UiWidgetOptions.Selected"/> draws
    /// the selected band; focus draws the cream fill. True when clicked or activated (A, Enter). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ListRow(string id, in UiRowContent row, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        var w = W;
        if (w == null) return false;
        var n = new WidgetsNative.Row
        {
            Size = (uint)sizeof(WidgetsNative.Row), Tone = (uint)row.Tone,
            Icon = ImageHandle(row.Icon, ListIconUnits),
            Title = Utf8.Of(row.Title), Subtitle = Utf8.Of(row.Subtitle), Trailing = Utf8.Of(row.Trailing),
            Badge = Utf8.Of(row.Badge), Error = Utf8.Of(options.Error),
            RowFlags = (row.Chevron ? WidgetsNative.RowChevron : 0) | (row.SmallIcon ? WidgetsNative.RowSmallIcon : 0),
            HeightUnits = row.Height,
        };
        return Has(Noted(w->ListRow(Utf8.Of(id), &n, options.Flags)), WidgetsNative.Clicked);
    }

    /// <summary>
    /// A card (an image, a small capitals caption over a title, a second line). <see cref="UiWidgetOptions.Width"/> in UI
    /// units: 0 fits its content, negative fills the line. True when clicked or activated (A). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool Card(string id, in UiCardContent card, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        var w = W;
        if (w == null) return false;
        var n = new WidgetsNative.Card
        {
            Size = (uint)sizeof(WidgetsNative.Card), Image = ImageHandle(card.Image, CardImageUnits),
            Caption = Utf8.Of(card.Caption), Title = Utf8.Of(card.Title), Subtitle = Utf8.Of(card.Subtitle),
            Error = Utf8.Of(options.Error), WidthUnits = options.Width, HeightUnits = card.Height,
        };
        return Has(Noted(w->CardFn(Utf8.Of(id), &n, options.Flags)), WidgetsNative.Clicked);
    }

    /// <summary>
    /// The game's item slot with <paramref name="icon"/> in it (an item's icon from <see cref="Ui.ItemImage"/>, or an image;
    /// null: empty), its shape and outline tinted by <paramref name="rarity"/> (null: the plain slot). True when clicked or
    /// activated (A). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool ItemSlotTile(string id, UiImage? icon, Color? rarity = null, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        var w = W;
        if (w == null) return false;
        NextWidth(options.Width);
        var r = Noted(w->ItemSlot(Utf8.Of(id), ImageHandle(icon, SlotImageUnits), rarity?.Rgba ?? 0, options.Flags, Utf8.Of(options.Error)));
        return Has(r, WidgetsNative.Clicked);
    }

    // The slot ItemSlotTile draws at the design's size (54 units) and the size its icon is read at (96).
    private const float SlotUnits = 54;

    /// <summary>kiln.ui.widgets' item_slot_look (<see cref="UiKit.ItemSlot"/>): <see cref="ItemSlotTile"/>'s look over the
    /// rectangle, drawn only; <paramref name="look"/> is KILN_UI_SLOT_* bits. False without it (an older kiln.ui).</summary>
    internal bool ItemSlotLook(float x0, float y0, float x1, float y1, UiImage? icon, Color? rarity, string? corner, uint look)
    {
        var t = WidgetsNative.T2;
        if (t == null || t->ItemSlotLook == null) return false;
        var side = Math.Max(Math.Abs(x1 - x0), Math.Abs(y1 - y0));
        var s = new WidgetsNative.SlotLook
        {
            Size = (uint)sizeof(WidgetsNative.SlotLook), Look = look, X0 = x0, Y0 = y0, X1 = x1, Y1 = y1,
            Image = ImagePixels(icon, side * (SlotImageUnits / SlotUnits)),  // as sharp as ItemSlotTile's
            RarityRgba = rarity?.Rgba ?? 0, Corner = Utf8.Of(corner),
        };
        t->ItemSlotLook(&s);
        return true;
    }

    /// <summary>
    /// A progress bar in the game's look (its loading-bar art) filled to <paramref name="fraction"/> (0 to 1) with
    /// <paramref name="label"/> after it ("3 / 6"; null: none). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public UiWidgetResult Meter(string id, float fraction, string? label = null, UiWidgetOptions options = default)
    {
        ArgumentNullException.ThrowIfNull(id);
        var w = W;
        if (w == null) return UiWidgetResult.None;
        NextWidth(options.Width);
        var f = float.IsNaN(fraction) ? 0 : Math.Clamp(fraction, 0, 1);
        return (UiWidgetResult)w->Meter(Utf8.Of(id), f, Utf8.Of(label), options.Flags, Utf8.Of(options.Error));
    }
}
