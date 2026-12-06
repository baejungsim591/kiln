// SPDX-License-Identifier: MIT
// The option, content and result types of Kiln's game-look widgets (UiDrawWidgets.cs, over kiln.ui.widgets:
// WidgetsNative.cs), the scroll list's state (UiScrollList) and the widgets' input facts (UiWidgets.Input). Experimental
// (KILNX033) while the redesign lands in 0.2.0-dev.32.2.
using System.Diagnostics.CodeAnalysis;
using System.Numerics;

#pragma warning disable KILNX033 // this file defines the experimental surface

namespace Kiln;

/// <summary>What a game-look widget did this frame (<see cref="UiWidgetState.Result"/>, and the passive widgets' answer).</summary>
[Flags]
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiWidgetResult : uint
{
    /// <summary>Nothing: not drawn, or nothing happened.</summary>
    None = 0,
    /// <summary>Activated: clicked, or A / Enter / Space while focused.</summary>
    Clicked = 1u << 0,
    /// <summary>Its value changed this frame (a toggle, a slider step, a choice, a typed letter, a cleared search).</summary>
    Changed = 1u << 1,
    /// <summary>The pointer is over it.</summary>
    Hovered = 1u << 2,
    /// <summary>It has keyboard or controller focus.</summary>
    Focused = 1u << 3,
    /// <summary>Held: a press in progress, a slider drag, a field being typed in, a drop-down open.</summary>
    Active = 1u << 4,
    /// <summary>A gesture starts: a slider drag, a held key, typing in a field. A gesture is one Undo step.</summary>
    GestureBegin = 1u << 5,
    /// <summary>The gesture ends: the value it leaves is the one to save.</summary>
    GestureEnd = 1u << 6,
    /// <summary>Enter in a text or search field, or a slider's typed value committed.</summary>
    Submitted = 1u << 7,
    /// <summary>Esc / B: an edit dropped, a drop-down closed without a choice, an empty search left.</summary>
    Cancelled = 1u << 8,
}

/// <summary>How a game-look widget is drawn (the last argument of <see cref="UiDraw.ActionButton"/>, <see cref="UiDraw.Toggle"/>,
/// <see cref="UiDraw.ValueSlider"/> and the others): <c>new() { Disabled = busy, Error = problem }</c>. The default draws
/// the widget in its normal state.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly struct UiWidgetOptions
{
    /// <summary>Drawn at 0.48 alpha, takes no input and is skipped by keyboard and controller navigation.</summary>
    public bool Disabled { get; init; }

    /// <summary>The error state's message line, drawn under the widget with a 1-unit red edge on it; null or empty: none.</summary>
    public string? Error { get; init; }

    /// <summary>The error state (the red edge) without a message line. <see cref="Error"/> implies it.</summary>
    public bool Invalid { get; init; }

    /// <summary>Takes keyboard and controller focus when its window appears: a dialog's safe choice.</summary>
    public bool DefaultFocus { get; init; }

    /// <summary>Tabs, rows, cards and slots: the selected one (the subdued band, kept while focus moves).</summary>
    public bool Selected { get; init; }

    /// <summary>The smaller size, for dense forms and tool windows.</summary>
    public bool Compact { get; init; }

    /// <summary>The widget's width in UI units (pixels at 1920x1080, times <see cref="UiScaleInfo.Scale"/> on screen). 0: its
    /// own width (a button fits its label, at least 170 units; a card fits its content); negative: the width available.</summary>
    public float Width { get; init; }

    /// <summary><see cref="UiDraw.SearchField"/> only: Ctrl+F and Y / Triangle do not focus this field (another search on the
    /// page takes them).</summary>
    public bool NoFindKeys { get; init; }

    internal uint Flags =>
        (Disabled ? WidgetsNative.FDisabled : 0) | (Invalid || !string.IsNullOrEmpty(Error) ? WidgetsNative.FError : 0) |
        (DefaultFocus ? WidgetsNative.FDefaultFocus : 0) | (Selected ? WidgetsNative.FSelected : 0) |
        (Compact ? WidgetsNative.FCompact : 0) | (NoFindKeys ? WidgetsNative.FNoFindKeys : 0);
}

/// <summary>Which stone a button is (<see cref="UiDraw.ActionButton"/>).</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiButtonKind
{
    /// <summary>The main action: the game's pointed stone with its gold ornament and a cream label.</summary>
    Primary = 0,
    /// <summary>A secondary action: the square-ended plain stone (Settings, Undo, Cancel).</summary>
    Secondary = 1,
    /// <summary>A destructive main action: the red stone (Remove, Reset). Ask first, with focus on the safe choice.</summary>
    Destructive = 2,
    /// <summary>A destructive secondary action: the square-ended red stone.</summary>
    DestructivePlain = 3,
}

/// <summary>The tone of a state badge or a list row's badge: a colour token, a glyph, and the words given.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiTone
{
    /// <summary>Off, idle (<see cref="UiToken.Sub"/>).</summary>
    Neutral = 0,
    /// <summary>On, Ready (<see cref="UiToken.Ok"/>, a diamond).</summary>
    Ok = 1,
    /// <summary>Information (<see cref="UiToken.Info"/>, a ring).</summary>
    Info = 2,
    /// <summary>Needs restart, Modified (<see cref="UiToken.Warn"/>, a triangle).</summary>
    Warn = 3,
    /// <summary>Error, Failed (<see cref="UiToken.Bad"/>, a cross).</summary>
    Bad = 4,
}

/// <summary>How a panel is drawn (<see cref="UiDraw.BeginGamePanel"/>).</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiPanelStyle
{
    /// <summary>The opaque reading surface with its edge.</summary>
    Plain = 0,
    /// <summary>The detail frame: the surface, the ring pattern and the game's ornamented frame.</summary>
    Framed = 1,
    /// <summary>The list book: the list surface's gradient and a quiet frame.</summary>
    Book = 2,
}

/// <summary>What a key cap or controller glyph stands for (<see cref="UiDraw.KeyHint"/>, <see cref="UiHint"/>). The glyph
/// follows the device the player used last: the keyboard's key, or the controller family's button.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiHintAction
{
    /// <summary>A / Cross; Enter.</summary>
    Confirm = 0,
    /// <summary>B / Circle; Esc.</summary>
    Back = 1,
    /// <summary>X / Square (a mod's settings, clearing a search); no default key.</summary>
    Alt = 2,
    /// <summary>Y / Triangle; Ctrl+F.</summary>
    Search = 3,
    /// <summary>LB / L1; Q (the previous section).</summary>
    Previous = 4,
    /// <summary>RB / R1; E (the next section).</summary>
    Next = 5,
    /// <summary>LT / L2.</summary>
    LeftTrigger = 6,
    /// <summary>RT / R2.</summary>
    RightTrigger = 7,
    /// <summary>The d-pad or left stick; the arrow keys.</summary>
    Move = 8,
    /// <summary>The right stick; the mouse wheel.</summary>
    Scroll = 9,
    /// <summary>Menu / Options; Insert (the Kiln menu).</summary>
    Menu = 10,
    /// <summary>View / Create; Tab.</summary>
    View = 11,
}

/// <summary>One entry of a hint bar (<see cref="UiDraw.HintBar"/>): "A Select", "B Back".</summary>
/// <param name="Action">The action whose key cap or controller glyph is drawn.</param>
/// <param name="Label">The words after it; null or empty: this hint belongs to the next one in the bar ([Q][E] Sections).</param>
/// <param name="Key">The keyboard legend: "+" separates key caps ("Ctrl+F" draws [Ctrl][F]), and an arrow (U+2190 to U+2193)
/// is drawn as an arrow cap. Null or empty: the action's default key (<see cref="UiHintAction.Move"/> and
/// <see cref="UiHintAction.Scroll"/>: the up and down arrows).</param>
/// <param name="Disabled">Shown dimmed: the action is not available now.</param>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly record struct UiHint(UiHintAction Action, string Label, string? Key = null, bool Disabled = false);

/// <summary>A library row's content (<see cref="UiDraw.ListRow"/>): an icon, the name, a second line, a right-aligned text
/// and a state badge. <c>new UiRowContent { Title = mod.Name, Subtitle = mod.Author, Badge = "On", Tone = UiTone.Ok }</c>.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly struct UiRowContent
{
    /// <summary>The name.</summary>
    public string? Title { get; init; }

    /// <summary>The second line (author and engine); null or empty: one line.</summary>
    public string? Subtitle { get; init; }

    /// <summary>Right-aligned text (the installed version); null or empty: none.</summary>
    public string? Trailing { get; init; }

    /// <summary>The state badge's words (On, Off, Error, Needs restart); null or empty: no badge.</summary>
    public string? Badge { get; init; }

    /// <summary>The badge's tone.</summary>
    public UiTone Tone { get; init; }

    /// <summary>The icon: a mod's icon, an image of the mod's own (<see cref="Ui.LoadImage(byte[])"/>) or an item's icon
    /// (<see cref="Ui.ItemImage"/>); null: none.</summary>
    public UiImage? Icon { get; init; }

    /// <summary>A "&gt;" at the right end: the row opens something.</summary>
    public bool Chevron { get; init; }

    /// <summary>The icon at text height (a compact list), not in the 56-unit slot.</summary>
    public bool SmallIcon { get; init; }

    /// <summary>The row's height in UI units; 0: the list's row height (outside a list: the library row, 82 units).</summary>
    public float Height { get; init; }
}

/// <summary>A card's content (<see cref="UiDraw.Card"/>): an image, a small capitals caption over a title, a second line.
/// Its width is <see cref="UiWidgetOptions.Width"/>.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly struct UiCardContent
{
    /// <summary>The picture (<see cref="Ui.LoadImage(byte[])"/>, an item's icon); null: none.</summary>
    public UiImage? Image { get; init; }

    /// <summary>The small capitals caption ("WORLD"); null or empty: none.</summary>
    public string? Caption { get; init; }

    /// <summary>The title.</summary>
    public string? Title { get; init; }

    /// <summary>The second line; null or empty: none.</summary>
    public string? Subtitle { get; init; }

    /// <summary>The card's height in UI units; 0: it fits its content.</summary>
    public float Height { get; init; }
}

/// <summary>The game-look widget drawn last (<see cref="UiDraw.LastWidget"/>; after a scroll list: the list).</summary>
/// <param name="Result">What it did this frame (also its hover, focus and active state).</param>
/// <param name="MinX">Its left edge, screen pixels.</param>
/// <param name="MinY">Its top edge (without the error line).</param>
/// <param name="MaxX">Its right edge.</param>
/// <param name="MaxY">Its bottom edge (without the error line).</param>
/// <param name="Id">Its Dear ImGui id; 0 for a passive widget without one.</param>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly record struct UiWidgetState(UiWidgetResult Result, float MinX, float MinY, float MaxX, float MaxY, uint Id)
{
    /// <summary>Its width in pixels.</summary>
    public float Width => MaxX - MinX;
    /// <summary>Its height in pixels.</summary>
    public float Height => MaxY - MinY;
    /// <summary>It was activated this frame.</summary>
    public bool Clicked => (Result & UiWidgetResult.Clicked) != 0;
    /// <summary>Its value changed this frame.</summary>
    public bool Changed => (Result & UiWidgetResult.Changed) != 0;
    /// <summary>The pointer is over it.</summary>
    public bool Hovered => (Result & UiWidgetResult.Hovered) != 0;
    /// <summary>It has keyboard or controller focus.</summary>
    public bool Focused => (Result & UiWidgetResult.Focused) != 0;
    /// <summary>It is held: a press, a drag, typing, an open drop-down.</summary>
    public bool Active => (Result & UiWidgetResult.Active) != 0;
    /// <summary>A gesture (one Undo step) started this frame.</summary>
    public bool GestureBegin => (Result & UiWidgetResult.GestureBegin) != 0;
    /// <summary>The gesture ended this frame: save the value it left.</summary>
    public bool GestureEnd => (Result & UiWidgetResult.GestureEnd) != 0;
    /// <summary>Enter in a field, or a slider's typed value committed.</summary>
    public bool Submitted => (Result & UiWidgetResult.Submitted) != 0;
    /// <summary>Esc / B dropped an edit or closed a drop-down.</summary>
    public bool Cancelled => (Result & UiWidgetResult.Cancelled) != 0;

    /// <summary>A slider's value is the one to send now (<see cref="UiDraw.ValueSlider(string, ref float, float, float, float,
    /// string, UiWidgetOptions)"/>, either overload): a drag let go, a key or the d-pad let go after it stepped (however long
    /// it was held), a typed value committed, or a wheel notch; never in the middle of a drag or a held key. Kiln follows
    /// each slider's gesture for this (kiln.ui says only when one begins and ends), so <c>if (ui.LastWidget.Committed)
    /// Send(value);</c> after the slider sends once per change, with the mouse, the keyboard and a controller alike. False
    /// for every other widget. Since 0.2.0-dev.32.23.</summary>
    public bool Committed { get; init; }
}

/// <summary>The device the player used last (<see cref="UiWidgetInput.Device"/>).</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiInputDevice
{
    /// <summary>Keyboard and mouse (also until a controller is used).</summary>
    KeyboardMouse = 0,
    /// <summary>A controller.</summary>
    Gamepad = 1,
}

/// <summary>A family of controller glyphs (<see cref="UiWidgetInput.Glyphs"/>).</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiGlyphFamily
{
    /// <summary>The player's setting only, "Automatic": Xbox style for now (no controller family is detected yet); pick
    /// PlayStation or Switch to match your controller.</summary>
    Auto = 0,
    /// <summary>Xbox: A, B, X, Y, LB, RB.</summary>
    Xbox = 1,
    /// <summary>PlayStation: Cross, Circle, Square, Triangle, L1, R1.</summary>
    PlayStation = 2,
    /// <summary>Nintendo Switch.</summary>
    Switch = 3,
}

/// <summary>The input facts Kiln's widgets read this frame (<see cref="UiWidgets.Input"/>): the last device, the glyph
/// family hints draw, the triggers and the right stick.</summary>
/// <param name="Device">The device the player used last.</param>
/// <param name="Glyphs">The controller family hints draw (never <see cref="UiGlyphFamily.Auto"/>).</param>
/// <param name="GlyphSetting">The player's setting (Settings, Kiln); <see cref="UiGlyphFamily.Auto"/> by default.</param>
/// <param name="Live">Kiln's input layer filled this snapshot this frame; false: the defaults (keyboard, Xbox glyphs,
/// nothing held).</param>
/// <param name="PadConnected">A controller is connected.</param>
/// <param name="PointerMoved">The mouse pointer moved this frame.</param>
/// <param name="TextActive">A text field has the keyboard.</param>
/// <param name="LeftTrigger">The left trigger, 0 to 1.</param>
/// <param name="RightTrigger">The right trigger, 0 to 1.</param>
/// <param name="RightStick">The right stick, -1 to 1 each way after the dead zone (right and up positive).</param>
/// <param name="PadHeld">The controller buttons held now.</param>
/// <param name="Frame">The overlay frame this snapshot is of (0: never filled).</param>
/// <param name="DeviceFrame">The overlay frame <paramref name="Device"/> last changed.</param>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly record struct UiWidgetInput(UiInputDevice Device, UiGlyphFamily Glyphs, UiGlyphFamily GlyphSetting, bool Live,
    bool PadConnected, bool PointerMoved, bool TextActive, float LeftTrigger, float RightTrigger, Vector2 RightStick,
    PadButtons PadHeld, ulong Frame, ulong DeviceFrame);

/// <summary>A run of rows of a <see cref="UiScrollList"/> (<see cref="UiScrollList.Visible"/>): <c>foreach (var i in
/// list.Visible) ...</c> visits <see cref="First"/> to <see cref="Last"/>; an empty run visits nothing.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public readonly struct UiListRange
{
    internal UiListRange(int first, int last) => (First, Last) = first < 0 || last < first ? (-1, -1) : (first, last);

    /// <summary>The first row, -1 when the run is empty.</summary>
    public int First { get; }

    /// <summary>The last row (inclusive), -1 when the run is empty.</summary>
    public int Last { get; }

    /// <summary>How many rows: <see cref="Last"/> - <see cref="First"/> + 1, or 0.</summary>
    public int Count => First < 0 ? 0 : Last - First + 1;

    /// <summary>Whether <paramref name="row"/> is in the run.</summary>
    public bool Contains(int row) => First >= 0 && row >= First && row <= Last;

    /// <summary>The rows in order, for <c>foreach</c>.</summary>
    public Enumerator GetEnumerator() => new(First, Last);

    /// <summary>Visits the rows of a <see cref="UiListRange"/> (no allocation).</summary>
    public struct Enumerator
    {
        private readonly int _last;
        private int _at;

        internal Enumerator(int first, int last) => (_at, _last) = (first < 0 ? 0 : first - 1, first < 0 ? -1 : last);

        /// <summary>The row.</summary>
        public readonly int Current => _at;

        /// <summary>Moves to the next row; false after the last.</summary>
        public bool MoveNext() => ++_at <= _last;
    }
}

/// <summary>
/// A virtualised scroll list in Kiln's game look (the Mods library, the Settings directory): the game's gold thumb on its dark
/// rail, fades at a cut edge, the wheel and the right stick scroll smoothly, the arrows and the d-pad move the selection one
/// row and keep it in view. Keep one per list (it remembers the selection; Kiln keeps the scroll position per id) and draw
/// only the rows in view:
/// <code>
/// if (_list.Begin(ui, "mods", mods.Count, 82))
/// {
///     foreach (var i in _list.Visible)
///         if (ui.ListRow("m" + i, Row(mods[i]), new() { Selected = i == _list.Selected })) _list.Selected = i;
///     _list.End();
/// }
/// </code>
/// </summary>
/// <remarks>Render thread, inside a draw callback, like <see cref="UiDraw"/>. Without kiln.ui.widgets <see cref="Begin"/>
/// answers false.</remarks>
[ClientOnly]
[RenderThread]
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed unsafe partial class UiScrollList
{
    // pinned for the list's life: kiln.ui reads and writes it between list_begin and list_end
    private readonly WidgetsNative.ListState[] _state = GC.AllocateArray<WidgetsNative.ListState>(1, pinned: true);
    private bool _open;

    /// <summary>A list with nothing selected.</summary>
    public UiScrollList()
    {
        ref var s = ref _state[0];
        s.Size = (uint)sizeof(WidgetsNative.ListState);
        s.Selected = s.First = s.Last = s.FirstFull = s.LastFull = -1;
    }

    internal WidgetsNative.ListState* Native
    {
        get
        {
            fixed (WidgetsNative.ListState* p = _state) return p;  // pinned array: the pointer stays valid
        }
    }

    /// <summary>
    /// Starts the list: <paramref name="count"/> rows of <paramref name="rowUnits"/> UI units each (82: the library row) in the
    /// space left in the current window or panel. True: draw the rows of <see cref="Visible"/> (with
    /// <see cref="UiDraw.ListRow"/> or by hand), then call <see cref="End"/>. False: nothing to draw, do not call End.
    /// </summary>
    public bool Begin(UiDraw ui, string id, int count, float rowUnits)
    {
        ArgumentNullException.ThrowIfNull(ui);
        ArgumentNullException.ThrowIfNull(id);
        var t = WidgetsNative.T;
        if (t == null) return false;
        _open = t->ListBegin(Utf8.Of(id), (uint)Math.Max(count, 0), rowUnits, Native) != 0;
        return _open;
    }

    /// <summary>Ends a list <see cref="Begin"/> returned true for (the rail, the fades, the selection's keys).</summary>
    public void End()
    {
        if (!_open) return;
        _open = false;
        var t = WidgetsNative.T;
        if (t != null) t->ListEnd(Native);
    }

    /// <summary>The selected row, -1 for none. Set it to select a row (a click on a row, a search result); the arrows and the
    /// d-pad move it, and free scrolling that carries it over a cut edge selects the nearest fully visible row.</summary>
    public int Selected
    {
        get => Native->Selected;
        set => Native->Selected = value < 0 ? -1 : value;
    }

    /// <summary>The next <see cref="Begin"/> starts at the first row and selects it (the search or a filter changed).</summary>
    public void ScrollToTop() => Native->Request |= WidgetsNative.ReqTop;

    /// <summary>The next <see cref="Begin"/> scrolls <see cref="Selected"/> fully into view.</summary>
    public void Reveal() => Native->Request |= WidgetsNative.ReqReveal;

    /// <summary>The rows in view, partly visible ones included: draw these. The design's range counter ("12-19 of 46") is
    /// <c>Visible.First + 1</c>, <c>Visible.Last + 1</c> and <see cref="Count"/>.</summary>
    public UiListRange Visible => new(Native->First, Native->Last);

    /// <summary>The rows fully in view.</summary>
    public UiListRange FullyVisible => new(Native->FirstFull, Native->LastFull);

    /// <summary>The row count the last <see cref="Begin"/> had.</summary>
    public int Count => (int)Native->Count;

    /// <summary><see cref="Selected"/> changed this frame (keys, a click, free scrolling): refresh what shows the selection.</summary>
    public bool SelectionMoved => (Native->Flags & WidgetsNative.ListSelectionMoved) != 0;

    /// <summary>The list moved this frame.</summary>
    public bool Scrolled => (Native->Flags & WidgetsNative.ListScrolled) != 0;

    /// <summary>The first row's top is in view (no fade at the top).</summary>
    public bool AtTop => (Native->Flags & WidgetsNative.ListAtTop) != 0;

    /// <summary>The last row's bottom is in view (no fade at the bottom).</summary>
    public bool AtBottom => (Native->Flags & WidgetsNative.ListAtBottom) != 0;

    /// <summary>Every row fits: no rail.</summary>
    public bool Fits => (Native->Flags & WidgetsNative.ListFits) != 0;

    /// <summary>The list has keyboard or controller focus.</summary>
    public bool Focused => (Native->Flags & WidgetsNative.ListFocused) != 0;

    /// <summary>The scroll offset in UI units (kept per id across frames and sections).</summary>
    public float Scroll => Native->Scroll;

    /// <summary>The largest scroll offset in UI units.</summary>
    public float ScrollMax => Native->ScrollMax;

    /// <summary>One row's height in pixels.</summary>
    public float RowHeight => Native->RowHeight;
}

/// <summary>Kiln's game-look widgets outside a draw callback: whether they are here, and the input facts they draw by.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public static unsafe class UiWidgets
{
    /// <summary>Whether kiln.ui.widgets is here (a game client whose overlay draws, with this Kiln's kiln.ui). Without it
    /// the game-look widgets draw nothing and answer false.</summary>
    [AnyThread]
    public static bool Available => WidgetsNative.Available;

    /// <summary>This frame's input facts: the device the player used last, the controller glyph family, the triggers and
    /// the right stick. The defaults (keyboard, Xbox glyphs, nothing held) where kiln.ui.widgets is not here. Any thread.</summary>
    [AnyThread]
    public static UiWidgetInput Input
    {
        get
        {
            var t = WidgetsNative.T;
            var i = new WidgetsNative.Input { Size = (uint)sizeof(WidgetsNative.Input), Glyphs = WidgetsNative.PadGlyphsXbox };
            if (t == null || t->GetInput(&i) != 0)
                i = new WidgetsNative.Input { Size = (uint)sizeof(WidgetsNative.Input), Glyphs = WidgetsNative.PadGlyphsXbox };
            return From(i);
        }
    }

    // ---- Back taken by a widget (the Kiln shell: one press of Esc / B, one effect) ----
    private static ulong _backFrame;          // the overlay frame _backNow is of
    private static uint _backNow, _backLast;  // ACTIVE | CANCELLED of the widgets drawn in that frame, and in the one before

    /// <summary>UiDraw's wrappers: a game-look widget answered <paramref name="result"/> in overlay frame
    /// <paramref name="frame"/> (its ACTIVE and CANCELLED bits are kept for <see cref="HeldBack"/>). Render thread.</summary>
    internal static void Note(ulong frame, uint result)
    {
        Roll(frame);
        _backNow |= result & (WidgetsNative.Active | WidgetsNative.Cancelled);
    }

    /// <summary>A game-look widget had this frame's Esc / B: one was held during the previous frame (a drop-down open, a
    /// field or a slider's number being typed in, a drag, a press: Dear ImGui hands it Esc / B at this frame's start), or one
    /// answered CANCELLED in this frame (the press closed it). The Kiln shell then takes neither Back nor its section keys
    /// for that press, for a page's widgets and its confirmation's alike; the next press is the shell's again. Render
    /// thread, after this frame's widgets drew.</summary>
    internal static bool HeldBack(ulong frame)
    {
        Roll(frame);
        return (_backLast & WidgetsNative.Active) != 0 || (_backNow & WidgetsNative.Cancelled) != 0;
    }

    // A new frame: this frame's bits become the last frame's (none when a frame passed without a widget).
    private static void Roll(ulong frame)
    {
        if (frame == _backFrame) return;
        _backLast = frame == _backFrame + 1 ? _backNow : 0;
        _backNow = 0;
        _backFrame = frame;
    }

    /// <summary>The player's controller glyph setting (Kiln.Ui's call, Settings, Kiln; kiln.ui refuses native plugins).</summary>
    internal static bool SetGlyphs(UiGlyphFamily family)
    {
        var t = WidgetsNative.T;
        return t != null && t->SetGlyphs((uint)family) == 0;
    }

    internal static UiWidgetInput From(in WidgetsNative.Input i)
    {
        var glyphs = i.Glyphs is >= WidgetsNative.PadGlyphsXbox and <= WidgetsNative.PadGlyphsSwitch ? (UiGlyphFamily)i.Glyphs : UiGlyphFamily.Xbox;
        var setting = i.GlyphSetting <= WidgetsNative.PadGlyphsSwitch ? (UiGlyphFamily)i.GlyphSetting : UiGlyphFamily.Auto;
        return new UiWidgetInput(i.Device == WidgetsNative.DeviceGamepad ? UiInputDevice.Gamepad : UiInputDevice.KeyboardMouse,
            glyphs, setting, (i.Flags & WidgetsNative.InputLive) != 0, (i.Flags & WidgetsNative.InputPadConnected) != 0,
            (i.Flags & WidgetsNative.InputPointerMoved) != 0, (i.Flags & WidgetsNative.InputTextActive) != 0, i.LeftTrigger,
            i.RightTrigger, new Vector2(i.RightStickX, i.RightStickY), Pad(i.PadHeld), i.Frame, i.DeviceFrame);
    }

    // KILN_UI_PAD_* bits as Kiln's PadButtons
    internal static PadButtons Pad(uint held)
    {
        var b = PadButtons.None;
        if ((held & WidgetsNative.PadA) != 0) b |= PadButtons.A;
        if ((held & WidgetsNative.PadB) != 0) b |= PadButtons.B;
        if ((held & WidgetsNative.PadX) != 0) b |= PadButtons.X;
        if ((held & WidgetsNative.PadY) != 0) b |= PadButtons.Y;
        if ((held & WidgetsNative.PadLB) != 0) b |= PadButtons.LB;
        if ((held & WidgetsNative.PadRB) != 0) b |= PadButtons.RB;
        if ((held & WidgetsNative.PadLT) != 0) b |= PadButtons.LT;
        if ((held & WidgetsNative.PadRT) != 0) b |= PadButtons.RT;
        if ((held & WidgetsNative.PadUp) != 0) b |= PadButtons.Up;
        if ((held & WidgetsNative.PadDown) != 0) b |= PadButtons.Down;
        if ((held & WidgetsNative.PadLeft) != 0) b |= PadButtons.Left;
        if ((held & WidgetsNative.PadRight) != 0) b |= PadButtons.Right;
        if ((held & WidgetsNative.PadStart) != 0) b |= PadButtons.Start;
        if ((held & WidgetsNative.PadBack) != 0) b |= PadButtons.Back;
        if ((held & WidgetsNative.PadLStick) != 0) b |= PadButtons.LeftStick;
        if ((held & WidgetsNative.PadRStick) != 0) b |= PadButtons.RightStick;
        return b;
    }
}
