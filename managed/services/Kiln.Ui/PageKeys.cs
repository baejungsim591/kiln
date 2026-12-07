// SPDX-License-Identifier: MIT
// The Kiln shell's Keys page (lane C4, plate 03): every key binding grouped by its owner (Kiln first, with the menu's own
// key), a Keyboard and a Controller column, the actions that share a key marked "Shared binding" and listed in the
// inspector, rebinding by press (the column says which device it listens for), reset per binding and per owner (asked
// first), unbind. The model and the capture's rules are PageKeysModel.cs; the bindings and keybinds.json are KeyBindings'
// (unchanged). Without kiln.ui.widgets today's Keys tab shows instead. Render thread only (the capture's presses arrive on
// the window thread through UiEngine's capture box).
#pragma warning disable KILNX033 // the redesign's own use of its experimental surface

namespace Kiln;

internal static partial class KilnShell
{
    static partial void KeysPage(ref IKilnPage? page) => page = new PageKeys();
}

/// <summary>The Keys page.</summary>
internal sealed class PageKeys : IKilnPage
{
    internal const string BoxId = "keys.page\n";  // UiEngine's capture box while a binding waits for its key

    // a binding's row, UI units (HadToRegister 12-01: "a lot of vertical space in each entry that causes more scrolling than
    // necessary"; was 76 units with 44-unit cells): as the Settings rows of 0.2.0-dev.32.3, a row is its 36-unit cells with a
    // 6-unit margin over and under them (48), a row with a second line ("Shared binding") is 62; the rows grow with the
    // player's text scale (PageSettings.Grow), the cells keep their size
    internal const float RowUnits = PageSettings.FieldRow, SharedRowUnits = PageSettings.NoteRow, CellUnits = PageSettings.ControlRow;
    // a controller glyph in a cell (was 32 in the 44-unit cell)
    internal const float GlyphUnits = 28;
    // an owner's caption: 20 units over its line, 4 under it to its first row (was 26 and 12)
    internal const float CaptionOver = 20, CaptionUnder = 4;
    // the search over the list (the Commands page's: 30 units in, 47 tall, 108 down under a head that ends at 111) and the gap
    // under it; its focus key for the shell
    private const float SearchX = 30, SearchH = 47, SearchLift = 3, SearchGap = 8;
    internal const string SearchFocus = "keys.search";

    /// <summary>A binding's row height in UI units: one line, or a second one under the name (a shared key), at the
    /// player's text scale <paramref name="grow"/>.</summary>
    internal static float RowHeightUnits(bool shared, float grow = 1) => (shared ? SharedRowUnits : RowUnits) * grow;

    private readonly SystemDraw _d = new();
    internal readonly KeyCapture Capture = new();
    private IReadOnlyList<KeyGroup> _groups = [];
    private IReadOnlyList<KeyGroup> _shown = [];  // the groups the search leaves (all of them when it is empty)
    private string _search = "";
    private bool _searchTyping, _toTop;           // the search box has the keyboard; the list starts at its top (a new search)
    private IReadOnlyDictionary<KeyChord, IReadOnlyList<KeyAction>> _clashes = new Dictionary<KeyChord, IReadOnlyList<KeyAction>>();
    private string? _selected;         // the action the inspector shows (follows the focus, or a click)
    private string? _confirmGroup;     // "reset this owner's keys?" is asked
    private bool _raw;                 // the raw-ID view
    private bool _focusConfirm, _restoreCell;
    private string? _captureCell;      // the cell that started the capture (focus goes back to it)
    private int _builtCount = -1;
    private long _builtStamp;
    // what each row draws every frame, made when the bindings change (no string building per frame): its controls' ids and
    // focus keys, its key's face in words, the actions it shares its key with
    private Dictionary<string, RowText> _text = new(StringComparer.Ordinal);
    private (long Stamp, float Scale, uint Revision) _columnsOf = (0, -1, 0);
    private (float Keyboard, float Controller) _columns;

    private sealed class RowText(KeyAction a, IReadOnlyList<KeyAction> shared)
    {
        public readonly string HitK = "##kiln.keys." + a.Id + ".k", HitC = "##kiln.keys." + a.Id + ".c";
        public readonly string CellK = CellKey(a.Id, KeyDevice.Keyboard), CellC = CellKey(a.Id, KeyDevice.Controller);
        public readonly string Face = a.Key.IsNone ? "" : a.Key.IsPad ? KeysModel.PadWords(a.Key) : KeyLayout.Show(a.Key);
        public readonly IReadOnlyList<KeyAction> Shared = shared;
    }

    private static readonly RowText NoText = new(new KeyAction("", "", "", KeyChord.None, KeyChord.None, false, false), []);

    private RowText TextOf(KeyAction a) => _text.TryGetValue(a.Id, out var t) ? t : NoText;

    public ShellSection Section => ShellSection.Keys;

    public int Badge => 0;

    // ---- the model ----

    private void Refresh()
    {
        var all = KeyBindings.All;
        var stamp = 0L;
        foreach (var b in all) stamp = stamp * 31 + b.Key.GetHashCode() + (b.Enabled ? 1 : 0) + b.Description.GetHashCode();
        // the keyboard layout names punctuation keys (KeyLayout): a switch of layouts shows at once
        stamp = (stamp * 31 + KeyBindings.MenuKey.GetHashCode() + KilnText.Generation) * 31 + KeyLayout.Stamp().GetHashCode();
        if (all.Count == _builtCount && stamp == _builtStamp) return;
        _builtCount = all.Count;
        _builtStamp = stamp;
        _groups = KeysModel.Build(all, KeyBindings.MenuKey, KilnText.T("keyspage.kiln"), KilnText.T("keyspage.menu"));
        _clashes = KeysModel.Clashes(_groups);
        _shown = KeysModel.Filter(_groups, _search);
        var text = new Dictionary<string, RowText>(StringComparer.Ordinal);
        foreach (var g in _groups)
            foreach (var a in g.Actions)
                text.TryAdd(a.Id, new RowText(a, KeysModel.SharedWith(a, _clashes)));
        _text = text;
    }

    /// <summary>Tests and the preview: the bindings read again now.</summary>
    internal void RefreshForTests()
    {
        _builtCount = -1;
        Refresh();
    }

    /// <summary>Tests: the search term as the box would have it (the list it leaves), and the box having the keyboard or not.</summary>
    internal void SearchForTests(string term, bool typing = false)
    {
        Refresh();
        _search = term;
        _shown = KeysModel.Filter(_groups, term);
        _searchTyping = typing;
    }

    /// <summary>Tests: the focus goes back to the cell a capture started from.</summary>
    internal bool RestoresCellForTests => _restoreCell;

    /// <summary>Tests: the groups the search leaves.</summary>
    internal IReadOnlyList<KeyGroup> ShownForTests
    {
        get
        {
            Refresh();
            return _shown;
        }
    }

    /// <summary>Tests and the preview: an action of the page by its binding's id.</summary>
    internal KeyAction? Action(string id)
    {
        Refresh();
        return Find(id);
    }

    private KeyAction? Find(string? id)
    {
        if (id is null) return null;
        foreach (var g in _groups)
            foreach (var a in g.Actions)
                if (a.Id == id) return a;
        return null;
    }

    private KeyGroup? GroupOf(string? id) => id is null ? null : _groups.FirstOrDefault(g => g.Actions.Any(a => a.Id == id));

    // ---- the shell's calls ----

    public void Draw(UiDraw ui, ShellPageContext ctx)
    {
        if (!UiWidgets.Available)
        {
            ShellLegacyPages.For(Section).Draw(ui, ctx);
            return;
        }
        var d = _d.Begin(ui, ctx);
        Refresh();
        Tick(ctx);
        var split = SystemSplit.Of(ctx.Content, d.S);
        DrawBook(d, split.Book);
        DrawInfo(d, split.Info);
        if (_searchTyping) ctx.HoldKeys();  // the search has the keyboard (its Esc and B are its own): the shell's keys wait
    }

    public bool Back(ShellPageContext ctx)
    {
        if (!UiWidgets.Available) return false;
        if (Capture.Armed)
        {
            StopCapture();
            UiGameLook.PlaySound(UiSound.Cancel);
            return true;
        }
        if (_confirmGroup is not null)
        {
            _confirmGroup = null;
            _restoreCell = true;
            return true;
        }
        if (_raw)
        {
            _raw = false;
            return true;
        }
        return false;
    }

    public void Hints(ShellHintList hints, ShellPageContext ctx)
    {
        if (!UiWidgets.Available) return;
        if (Capture.Armed)
        {
            hints.Add(ShellHintAction.Back, KilnText.T("keyspage.hint.cancel"));
            return;
        }
        hints.Add(ShellHintAction.Search, KilnText.T("shell.hints.search"));
        hints.Add(ShellHintAction.Scroll, KilnText.T("shell.hints.scroll"));
        hints.Add(ShellHintAction.Confirm, KilnText.T("keyspage.hint.rebind"));
    }

    public bool Open(string target, ShellPageContext ctx)
    {
        // "binding:<id>": that action selected and focused
        if (!target.StartsWith("binding:", StringComparison.Ordinal)) return false;
        Refresh();
        var id = target["binding:".Length..];
        if (Find(id) is null) return false;
        if (_search.Length > 0 && !_shown.Any(g => g.Actions.Any(a => a.Id == id)))
        {
            // never hidden by a term; no scroll to the top: the focus brings the cell into view
            _search = "";
            _shown = _groups;
        }
        _selected = id;
        _pendingFocus = CellKey(id, KeyDevice.Keyboard);
        return true;
    }

    private string? _pendingFocus;

    // ---- capture ----

    internal void StartCapture(KeyAction a, KeyDevice device)
    {
        if (!a.Accepts(device)) return;
        Capture.Arm(a.Id, device);
        _captureName = a.Name;
        _captureMenu = a.Menu;
        _captureCell = CellKey(a.Id, device);
        UiEngine.ArmCapture(new UiEngine.CaptureBox(BoxId, Take));
        UiGameLook.PlaySound(UiSound.Click);
    }

    private volatile string _captureName = "";
    private volatile bool _captureMenu;

    private void StopCapture(bool restoreCell = true)
    {
        Capture.Cancel();
        if (UiEngine.CaptureId == BoxId) UiEngine.ArmCapture(null);
        _restoreCell = restoreCell;
    }

    // The window thread: a press while the capture box is armed.
    private UiEngine.CaptureResult Take(uint vk, uint scan, KeyMods mods)
    {
        var id = Capture.Id;
        if (id is null) return UiEngine.CaptureResult.Done;
        // the menu's key is never the wheel (it would close the menu while you scroll it): refused, keep waiting
        if (_captureMenu && MouseKeys.IsWheel(vk)) return UiEngine.CaptureResult.Pass;
        if (KeyBindings.Find(id) is { WindowOnly: true } && (MouseKeys.IsButton(vk) || MouseKeys.IsWheel(vk)))
            return MouseKeys.IsWheel(vk) ? UiEngine.CaptureResult.Pass : UiEngine.CaptureResult.Refused;
        switch (Capture.Take(vk, scan, mods, out var chord))
        {
            case CaptureStep.Cancel:
                return UiEngine.CaptureResult.Done;
            case CaptureStep.Bind:
                Apply(id, chord);
                return UiEngine.CaptureResult.Done;
            case CaptureStep.Pass:
                return UiEngine.CaptureResult.Pass;
            default:
                return UiEngine.CaptureResult.Refused;
        }
    }

    // The new key (the window thread's press, or the render thread's look at a shoulder button let go): in use now,
    // keybinds.json written on a worker (KeyBindings.RebindSoon). A binding that went while the page listened (its mod
    // unloaded) gets nothing: keybinds.json would keep a key for a binding nobody has.
    private void Apply(string id, KeyChord chord)
    {
        if (id != KeyBindings.MenuId && KeyBindings.Find(id) is null) return;
        var shown = chord.IsPad ? KeysModel.PadWords(chord) : KeyLayout.Show(chord);
        if (KeyBindings.RebindSoon(id, chord))
            Hud.Toast(KilnText.T("keyspage.toast.bound", ("action", _captureName), ("key", shown)), ToastKind.Success, 2.5);
        else if (id == KeyBindings.MenuId)
            Hud.Toast(KilnText.T(chord.IsPad ? "keys.toast.pad_menu" : "keys.toast.wheel_menu", ("key", shown)), ToastKind.Warning, 4);
    }

    private int _holdFrames;  // frames the page still holds the shell's keys after a capture ended

    /// <summary>Each frame the page draws (also the tests' frame): the capture box stays armed while this page draws
    /// (UiEngine drops it otherwise), a shoulder button let go alone binds it, and the page holds the shell's keys while it
    /// listens and for two frames after: kiln.ui hands every Escape (and the pad's B) to ImGui too, even the one that
    /// cancelled the capture, so the shell must not also go Back on it, nor Q / E switch sections. The capture ends when the
    /// shell's confirmation comes up (the next key is the confirmation's) and when its binding went (its mod unloaded).</summary>
    internal void Tick(ShellPageContext ctx)
    {
        if (Capture.Armed && (ctx.ModalUp || Capture.Id is not { } waiting || (waiting != KeyBindings.MenuId && KeyBindings.Find(waiting) is null)))
            StopCapture();
        if (Capture.Armed && UiEngine.CaptureId != BoxId)
        {
            // the box went (the menu closed, a text field took the keyboard) or a press ended it: the focus goes back to the
            // cell, unless the search box is where the player is typing
            Capture.Cancel();
            _restoreCell = !_searchTyping;
        }
        else if (!Capture.Armed && UiEngine.CaptureId == BoxId) UiEngine.ArmCapture(null);
        if (Capture.Armed)
        {
            UiEngine.CaptureDrawn(BoxId);
            if (Capture.Held != 0 && Capture.Id is { } id && Capture.Released(PadHeld(), out var chord))
            {
                Apply(id, chord);
                UiEngine.ArmCapture(null);
                _restoreCell = true;
            }
        }
        if (Capture.Armed) _holdFrames = 2;
        else if (_holdFrames > 0) _holdFrames--;
        else return;
        ctx.HoldKeys();
    }

    // The controller buttons held now (kiln.ui's input snapshot, else the game's poll).
    private static PadButtons PadHeld()
    {
        var input = UiWidgets.Input;
        if (input.Live) return input.PadHeld;
        var held = PadButtons.None;
        if (!PadInput.Available) return held;
        for (var i = 0; i < 4; i++)
        {
            var st = PadInput.Read(i);
            if (st.Connected) held |= st.Buttons;
        }
        return held;
    }

    private static string CellKey(string id, KeyDevice device) => "keys:" + id + (device == KeyDevice.Keyboard ? ":k" : ":c");

    // ---- the book: the bindings ----

    private void DrawBook(SystemDraw d, PageRect b)
    {
        var ui = d.Ui;
        d.At(b.X, b.Y);
        ui.PlaceNextWidget(b.X, b.Y, b.Right, b.Bottom);
        if (!ui.BeginGamePanel("##kiln.keys.book", UiPanelStyle.Book)) return;
        try
        {
            var headBottom = d.Head(b, KilnText.T("keyspage.title"), null);
            var searchTop = headBottom - d.U(SearchLift);
            Search(d, b.X + d.U(SearchX), b.Right - d.U(SearchX), searchTop);
            var bodyTop = searchTop + d.U(SearchH + SearchGap);
            var footH = d.U(58);
            var footTop = b.Bottom - footH;
            Body(d, new PageRect(b.X + d.U(1), bodyTop, b.Width - d.U(2), Math.Max(d.U(40), footTop - bodyTop)));
            d.Rule(b.X + d.U(30), b.Right - d.U(30), footTop, UiToken.Rule, 0.8f);
            // the foot's line (the inspector and the hint bar say what a capture waits for)
            var foot = KilnText.T("keyspage.foot.idle");
            var (_, fh) = d.Measure(foot, GameTextStyle.UiSecondary, 17);
            d.Text(b.X + d.U(30), footTop + (footH - fh) / 2, foot, GameTextStyle.UiSecondary, 17, UiToken.Muted);
        }
        finally
        {
            ui.EndGamePanel();
        }
    }

    // The search over the list: the mods whose name has the term (any case) stay, each with its bindings; empty shows every one.
    // Esc in the box clears a term and then leaves the box (kiln.ui's search field), and while it has the keyboard the shell's
    // keys wait (Draw): what is typed is text, never a binding's key (UiEngine.Key lets no press through to bindings or a
    // capture while a text field has the keyboard), and a capture that was listening ends instead of taking the first letter.
    private void Search(SystemDraw d, float x0, float x1, float top)
    {
        var ui = d.Ui;
        var ctx = d.Ctx;
        if (ctx.WantsFocus(SearchFocus)) ui.FocusKeyboardHere();
        ui.PlaceNextWidget(x0, top, x1, top + d.U(SearchH));
        var term = _search;
        if (ui.SearchField("##kiln.keys.search", ref term, KilnText.T("keyspage.search")))
        {
            _search = term;
            _shown = KeysModel.Filter(_groups, term);
            _toTop = true;  // a new search starts at its first match
        }
        var st = ui.LastWidget;
        if (st.Focused || st.Active) ctx.Focused(SearchFocus);
        _searchTyping = st.Active;
        if (_searchTyping && Capture.Armed) StopCapture(restoreCell: false);
    }

    // The scrolled body: the caption, the column heads, each owner's caption and its rows.
    private void Body(SystemDraw d, PageRect r)
    {
        var ui = d.Ui;
        d.At(r.X, r.Y);
        var open = ui.BeginChild("##kiln.keys.body", r.Width, r.Height, UiChildFlags.NavFlattened, UiWindowFlags.NoScrollbar | UiWindowFlags.NoBackground);
        try
        {
            if (!open) return;
            var c = ui.Cursor;
            var top = c.WindowY - c.ScrollY;  // content space -> screen
            float x0 = c.WindowX + d.U(31), x1 = c.WindowX + c.WindowWidth - d.U(31);
            var y = d.Divider(x0, x1, top, KilnText.T("keyspage.caption")) - d.U(4);
            // the column heads (style.css .bindrow.columns: 40 units, muted capitals)
            var (ctrl0, ctrl1, key0, key1) = Columns(d, x0, x1);
            var (_, hh) = d.Measure("A", GameTextStyle.UiCaption, 14);
            var hy = y + (d.U(40) - hh) / 2;
            d.Text(x0 + d.U(10), hy, KilnText.T("keyspage.col.action").ToUpper(System.Globalization.CultureInfo.CurrentCulture), GameTextStyle.UiCaption, 14, UiToken.Muted);
            d.Text(key0, hy, KilnText.T("keyspage.col.keyboard").ToUpper(System.Globalization.CultureInfo.CurrentCulture), GameTextStyle.UiCaption, 14, UiToken.Muted);
            d.Text(ctrl0, hy, KilnText.T("keyspage.col.controller").ToUpper(System.Globalization.CultureInfo.CurrentCulture), GameTextStyle.UiCaption, 14, UiToken.Muted);
            y += d.U(40);
            d.Rule(x0, x1, y - d.U(1), UiToken.Rule, 0.6f);
            var view0 = c.WindowY;
            var view1 = c.WindowY + c.WindowHeight;
            var first = true;
            if (_shown.Count == 0)
            {
                y += d.U(CaptionOver);
                d.Text(x0 + d.U(10), y, d.Fit(KilnText.T("keyspage.no_match"), GameTextStyle.UiBody, 22, x1 - x0 - d.U(10)), GameTextStyle.UiBody, 22, UiToken.Muted);
                y += d.Line(GameTextStyle.UiBody, 22);
            }
            foreach (var g in _shown)
            {
                // the owner's caption, close over its rows (CaptionOver, CaptionUnder)
                y += d.U(CaptionOver);
                var cap = g.Name.ToUpper(System.Globalization.CultureInfo.CurrentCulture);
                var ch = d.Line(GameTextStyle.UiCaption, 16);
                if (y + ch > view0 && y < view1) d.Text(x0, y, d.Fit(cap, GameTextStyle.UiCaption, 16, x1 - x0), GameTextStyle.UiCaption, 16, UiToken.CaptionGold);
                y += ch + d.U(CaptionUnder);
                foreach (var a in g.Actions)
                {
                    y = Row(d, a, x0, x1, y, view0, view1, key0, key1, ctrl0, ctrl1, first);
                    first = false;
                }
            }
            // the content's end, so ImGui scrolls to it
            d.At(x0, y + d.U(24));
            ui.Selectable("##kiln.keys.end", false, 1, 1, UiSelectableFlags.Disabled);
            var after = ui.Cursor;
            if (_toTop)
            {
                _toTop = false;
                d.Kit.ScrollTo(0);
            }
            d.ScrollRail(c.WindowX + c.WindowWidth - d.U(12), c.WindowY + d.U(6), c.WindowY + c.WindowHeight - d.U(6), after.ScrollY, after.ScrollMaxY);
        }
        finally
        {
            ui.EndChild();
        }
    }

    // style.css .bindrow: minmax(0, 1fr) 146 135 with 12-unit gaps and 10-unit padding; no widths a player drags: the key
    // columns grow to the widest key in the list (KeysModel.Columns), the action's name takes the rest and is cut with "…"
    private (float Ctrl0, float Ctrl1, float Key0, float Key1) Columns(SystemDraw d, float x0, float x1)
    {
        // measured again only when the bindings, the scale or the type change (not each frame)
        if (_columnsOf != (_builtStamp, d.S, d.T.Revision))
        {
            _columnsOf = (_builtStamp, d.S, d.T.Revision);
            float widestKey = 0, widestPad = 0;
            foreach (var g in _groups)
                foreach (var a in g.Actions)
                {
                    if (a.Key.IsNone) continue;
                    var face = TextOf(a).Face;
                    if (!a.Key.IsPad) widestKey = Math.Max(widestKey, d.Measure(face, GameTextStyle.UiKeycap).W / d.S + 12);
                    else if (KeysModel.Glyph(a.Key) is null) widestPad = Math.Max(widestPad, d.Measure(face, GameTextStyle.UiControl, 19).W / d.S);
                }
            _columns = (widestKey, widestPad);
        }
        var (keyW, padW) = KeysModel.Columns(_columns.Keyboard, _columns.Controller, (x1 - x0) / d.S);
        var ctrl1 = x1 - d.U(10);
        var ctrl0 = ctrl1 - d.U(padW);
        var key1 = ctrl0 - d.U(12);
        return (ctrl0, ctrl1, key1 - d.U(keyW), key1);
    }

    private float Row(SystemDraw d, KeyAction a, float x0, float x1, float y, float view0, float view1, float key0, float key1,
        float ctrl0, float ctrl1, bool first)
    {
        var shared = TextOf(a).Shared;
        var h = d.U(RowHeightUnits(shared.Count > 0, PageSettings.Grow(d.T)));
        var visible = y + h > view0 && y < view1;
        var cellH = d.U(CellUnits);
        var cy0 = MathF.Round(y + (h - cellH) / 2);
        if (visible && shared.Count > 0)
        {
            d.Rect(x0, y, x1, y + h, d.C(UiToken.Ember, 0.14f));
            d.Rect(x0, y, x0 + d.U(2), y + h, d.C(UiToken.Ember, 0.85f));
        }
        var focusK = Cell(d, a, KeyDevice.Keyboard, key0, cy0, key1, cy0 + cellH, visible, first);
        var focusC = Cell(d, a, KeyDevice.Controller, ctrl0, cy0, ctrl1, cy0 + cellH, visible, false);
        if (!visible) return y + h;
        d.Rule(x0, x1, y + h - d.U(1), UiToken.Rule, 0.6f);
        float nx = x0 + d.U(10), nameRoom = key0 - d.U(12) - nx;
        var (_, nh) = d.Measure(a.Name, GameTextStyle.UiBody, 23);
        var cy = y + h / 2;
        var ink = a.Enabled ? UiToken.Ink : UiToken.Muted;
        var shown = d.Fit(a.Name, GameTextStyle.UiBody, 23, nameRoom);
        var ny = shared.Count > 0 ? cy - nh + d.U(2) : cy - nh / 2;
        d.Text(nx, ny, shown, GameTextStyle.UiBody, 23, ink);
        if (shared.Count > 0)
        {
            var sy = cy + d.U(4);
            var (_, sh) = d.Measure("A", GameTextStyle.UiSecondary, 16);
            DiamondOutline(d, x0 + d.U(17), sy + sh / 2, d.U(9), d.C(UiToken.Warn));
            d.Text(x0 + d.U(26), sy, KilnText.T("keyspage.shared"), GameTextStyle.UiSecondary, 16, UiToken.Warn);
        }
        // a name cut short shows whole while the pointer is on its row, or one of its cells has the focus
        if (shown != a.Name &&
            ((d.Ui.Pointer is { } pt && pt.X >= x0 && pt.X < key0 && pt.Y >= y && pt.Y < y + h) || ((focusK || focusC) && d.Ctx.NavVisible)))
            d.Tip(nx, ny, a.Name, x1);
        return y + h;
    }

    private static void DiamondOutline(SystemDraw d, float cx, float cy, float size, Color c)
    {
        d.Diamond(cx, cy, size, c);
        d.Diamond(cx, cy, size - d.U(3), d.C(UiToken.Panel));
    }

    // One binding cell (style.css .binding): the key cap or the controller glyph, "Unbound", or "Listening…" while it waits.
    private bool Cell(SystemDraw d, KeyAction a, KeyDevice device, float x0, float y0, float x1, float y1, bool visible, bool first)
    {
        var text = TextOf(a);
        var keyboard = device == KeyDevice.Keyboard;
        var key = keyboard ? text.CellK : text.CellC;
        var accepts = a.Accepts(device);
        var focusNow = _pendingFocus == key || d.Ctx.WantsFocus(key) || (_restoreCell && _captureCell == key) ||
                       (first && keyboard && d.Ctx.WantsDefaultFocus());
        if (_pendingFocus == key) _pendingFocus = null;
        if (_restoreCell && _captureCell == key && !Capture.Armed) _restoreCell = false;
        var (clicked, item) = d.Hit(keyboard ? text.HitK : text.HitC, x0, y0, x1, y1, focusNow, !accepts);
        if (item.Focused)
        {
            d.Ctx.Focused(key);
            if (_selected != a.Id)
            {
                _selected = a.Id;
                if (_confirmGroup is not null && GroupOf(a.Id)?.Name != _confirmGroup) _confirmGroup = null;
                UiGameLook.PlaySound(UiSound.Focus);
            }
        }
        var listening = Capture.Armed && Capture.Id == a.Id && Capture.Device == device;
        // a refused Enter, Space or A reaches ImGui's navigation too, which activates the listening cell: not the player's
        // click that stops listening (the capture keeps waiting for the other device's press, as the inspector says)
        if (clicked && accepts && !d.Ctx.ModalUp && !UiEngine.CaptureJustEnded(BoxId) && !(listening && Capture.RefusedJustNow))
        {
            _selected = a.Id;
            if (listening) StopCapture();
            else StartCapture(a, device);
        }
        if (!visible) return item.Focused;
        var hovered = item.Hovered && accepts;
        d.Rect(x0, y0, x1, y1, d.C(hovered ? UiToken.HoverControl : UiToken.Field));
        if (listening) DashedBox(d, x0, y0, x1, y1, d.C(UiToken.Gold));
        else d.Rect(x0, y0, x1, y1, d.C(UiToken.FieldEdge), d.U(1));
        if (item.Focused) d.Focus(x0, y0, x1, y1);
        var cx = (x0 + x1) / 2;
        var cy = (y0 + y1) / 2;
        if (listening)
        {
            var t = KilnText.T("keyspage.listening");
            var (_, th) = d.Measure(t, GameTextStyle.UiControl, 19);
            d.Text(cx, cy - th / 2, t, GameTextStyle.UiControl, 19, UiToken.Gold, TextAlign.Center);
            return item.Focused;
        }
        if (!accepts)
        {
            // the menu opens from the pause menu on a controller
            var t = KilnText.T("keyspage.pause_menu");
            var (_, th) = d.Measure(t, GameTextStyle.UiControl, 19);
            d.Text(cx, cy - th / 2, d.Fit(t, GameTextStyle.UiControl, 19, x1 - x0 - d.U(12)), GameTextStyle.UiControl, 19, UiToken.Muted, TextAlign.Center);
            return item.Focused;
        }
        var k = a.On(device);
        KeyFace(d, k, k.IsNone ? "" : text.Face, cx, cy, x1 - x0 - d.U(12));
        return item.Focused;
    }

    // The face of a key (its words: face): a key cap, a controller glyph, words for a combination, or "Unbound".
    private static void KeyFace(SystemDraw d, KeyChord k, string face, float cx, float cy, float room)
    {
        if (k.IsNone)
        {
            var t = KilnText.T("keyspage.unbound");
            var (_, th) = d.Measure(t, GameTextStyle.UiControl, 19);
            d.Text(cx, cy - th / 2, t, GameTextStyle.UiControl, 19, UiToken.Sub, TextAlign.Center);
            return;
        }
        if (k.IsPad)
        {
            if (KeysModel.Glyph(k) is { } g && PadGlyph(d, g, cx - d.U(GlyphUnits / 2), cy - d.U(GlyphUnits / 2), d.U(GlyphUnits))) return;
            var (_, th) = d.Measure(face, GameTextStyle.UiControl, 19);
            d.Text(cx, cy - th / 2, d.Fit(face, GameTextStyle.UiControl, 19, room), GameTextStyle.UiControl, 19, UiToken.Ink, TextAlign.Center);
            return;
        }
        Keycap(d, face, cx, cy, room);
    }

    /// <summary>A keyboard key cap centred on (cx, cy) (style.css kbd: the cream cap, its darker lower edge); answers its width.</summary>
    internal static float Keycap(SystemDraw d, string cap, float cx, float cy, float room)
    {
        var text = d.Fit(cap, GameTextStyle.UiKeycap, 0, Math.Max(d.U(20), room - d.U(12)));
        var (tw, th) = d.Measure(text, GameTextStyle.UiKeycap);
        var w = Math.Max(d.U(27), tw + d.U(12));
        float h = d.U(23), x = cx - w / 2, y = cy - h / 2, rad = d.T.Metric(UiMetric.KeycapRadius) * d.S;
        d.Ui.DrawRect(UiLayer.Window, x, y, x + w, y + h, d.C(UiToken.KeycapShade), rad);
        d.Ui.DrawRect(UiLayer.Window, x, y, x + w, y + h - d.U(2), d.C(UiToken.Keycap), rad);
        d.Text(x + (w - tw) / 2, y + (h - d.U(2) - th) / 2, text, GameTextStyle.UiKeycap);
        return w;
    }

    /// <summary>A controller button's glyph from the game's input art for the family in use; false when it is not there.</summary>
    internal static bool PadGlyph(SystemDraw d, UiHintAction a, float x, float y, float size)
    {
        var field = a switch
        {
            UiHintAction.Confirm => "faceBottom",
            UiHintAction.Back => "faceRight",
            UiHintAction.Alt => "faceLeft",
            UiHintAction.Search => "faceTop",
            UiHintAction.Previous => "shoulderLeftUpper",
            UiHintAction.Next => "shoulderRightUpper",
            UiHintAction.LeftTrigger => "shoulderLeftLower",
            UiHintAction.RightTrigger => "shoulderRightLower",
            _ => null,
        };
        return field is not null &&
               d.Icon("inputAssets.gamepadButtons." + KilnShell.GlyphField(UiWidgets.Input.Glyphs) + "." + field, x, y, size, Color.White);
    }

    private static void DashedBox(SystemDraw d, float x0, float y0, float x1, float y1, Color c)
    {
        var t = Math.Max(1, d.U(1));
        float dash = d.U(4), gap = d.U(3);
        for (var x = x0; x < x1; x += dash + gap)
        {
            var e = Math.Min(x + dash, x1);
            d.Rect(x, y0, e, y0 + t, c);
            d.Rect(x, y1 - t, e, y1, c);
        }
        for (var y = y0; y < y1; y += dash + gap)
        {
            var e = Math.Min(y + dash, y1);
            d.Rect(x0, y, x0 + t, e, c);
            d.Rect(x1 - t, y, x1, e, c);
        }
    }

    // ---- the inspector ----

    private void DrawInfo(SystemDraw d, PageRect r)
    {
        var ui = d.Ui;
        ui.PlaceNextWidget(r.X, r.Y, r.Right, r.Bottom);
        if (!ui.BeginGamePanel("##kiln.keys.info", UiPanelStyle.Framed)) return;
        try
        {
            InfoBody(d, r);
        }
        finally
        {
            ui.EndGamePanel();
        }
    }

    private void InfoBody(SystemDraw d, PageRect r)
    {
        float x0 = r.X + d.U(35), x1 = r.Right - d.U(35);
        var a = Find(_selected);
        var listening = Capture.Armed ? Find(Capture.Id) : null;
        string heading, text;
        if (listening is not null)
        {
            heading = KilnText.T("keyspage.info.rebind");
            text = KilnText.T(Capture.Device == KeyDevice.Keyboard ? "keyspage.info.press_key" : "keyspage.info.press_pad", ("action", listening.Name));
        }
        else if (a is not null)
        {
            heading = a.Name;
            var def = a.Default.IsNone ? KilnText.T("keyspage.unbound") : a.Default.IsPad ? KeysModel.PadWords(a.Default) : KeyLayout.Show(a.Default);
            text = KilnText.T(a.Menu ? "keyspage.info.menu_line" : "keyspage.info.line", ("owner", a.Group), ("default", def));
        }
        else
        {
            heading = KilnText.T("keyspage.info.shared");
            text = KilnText.T("keyspage.info.shared_text");
        }
        var y = d.InfoTop(r, "icons.genericIcons.edit", KilnText.T("keyspage.info.caption"), heading);
        // what the inspector says stays over its foot's buttons (a large Kiln size or text scale, a long translation): each
        // paragraph takes the lines that fit above them (cut with "…") and the room the raw ID's line needs when it is asked
        // for, the clashes only the room left
        var bottomRoom = d.FootBottom(r) - Buttons(a, listening is not null) * d.U(49 + 15);
        var rawId = _raw ? (listening ?? a)?.Id : null;
        var rawH = d.Measure("A", GameTextStyle.UiSecondary, 17).H;
        var reserve = rawId is null ? 0 : d.U(12 + SystemDraw.InfoSectionGap) + rawH;
        int FitLines(int most, GameTextStyle style, float size, float gap) => Math.Min(most, d.LinesIn(bottomRoom - reserve - y, style, size, gap));
        y += d.Paragraph(x0, y, x1 - x0, text, GameTextStyle.UiBody, 24, UiToken.Sub, maxLines: FitLines(4, GameTextStyle.UiBody, 24, 1.36f),
            lineGap: 1.36f) + d.U(12);
        // a binding has one key (keybinds.json): the other device's key it has now goes when this one is bound
        if (listening is not null && !listening.Key.IsNone && listening.Key.IsPad != (Capture.Device == KeyDevice.Controller))
            y += d.Paragraph(x0, y, x1 - x0, KilnText.T("keyspage.info.replaces", ("key", TextOf(listening).Face)), GameTextStyle.UiSecondary, 19,
                UiToken.Sub, maxLines: FitLines(2, GameTextStyle.UiSecondary, 19, 1.3f)) + d.U(8);
        if (listening is not null && Capture.Refusal is { } why)
        {
            y += d.Paragraph(x0, y, x1 - x0, KilnText.T(why), GameTextStyle.UiSecondary, 19, UiToken.Warn,
                maxLines: FitLines(2, GameTextStyle.UiSecondary, 19, 1.3f)) + d.U(8);
        }
        y += d.U(SystemDraw.InfoSectionGap);
        if (rawId is not null)
        {
            if (y + rawH <= bottomRoom) d.Text(x0, y, "# " + rawId, GameTextStyle.UiSecondary, 17, UiToken.Muted);
            y += rawH + d.U(8);
        }
        // the clashes: of the action shown, or all of them (their caption only where a line of them fits under it)
        if (y + d.U(16 + 10 + 42) + d.Line(GameTextStyle.UiCaption, 16) > bottomRoom)
        {
            DrawButtons(d, r, x0, a, listening);
            return;
        }
        y = d.Divider(x0, x1, y, KilnText.T("keyspage.info.conflict"));
        // the clash of the action shown, else every clash (both affected actions of each)
        var rows = (listening ?? a) is { } one && TextOf(one).Shared is { Count: > 0 } s
            ? (IReadOnlyList<KeyAction>)[one, .. s]
            : _clashes.Values.SelectMany(l => l).ToArray();
        if (rows.Count == 0)
        {
            var none = KilnText.T("keyspage.no_clash");
            d.Badge(x0 + d.BadgeWidth(none), y + d.U(22), none, UiTone.Ok);
        }
        foreach (var x in rows)
        {
            if (y + d.U(42) > bottomRoom) break;
            y = ClashLine(d, x0, x1, y, x);
        }
        DrawButtons(d, r, x0, a, listening);
    }

    private float ClashLine(SystemDraw d, float x0, float x1, float y, KeyAction a)
    {
        var h = d.U(42);
        var cy = y + h / 2;
        var right = x1;
        if (a.Key.IsPad)
        {
            if (KeysModel.Glyph(a.Key) is { } g && PadGlyph(d, g, right - d.U(30), cy - d.U(15), d.U(30))) right -= d.U(34);
            else
            {
                var w = KeysModel.PadWords(a.Key);
                var (ww, wh) = d.Measure(w, GameTextStyle.UiControl, 19);
                d.Text(right, cy - wh / 2, w, GameTextStyle.UiControl, 19, UiToken.Ink, TextAlign.Right);
                right -= ww + d.U(8);
            }
        }
        else if (!a.Key.IsNone)
        {
            var cap = KeyLayout.Show(a.Key);
            var (tw, _) = d.Measure(cap, GameTextStyle.UiKeycap);
            var cw = Math.Max(d.U(27), tw + d.U(12));
            Keycap(d, cap, right - cw / 2, cy, d.U(140));
            right -= cw + d.U(8);
        }
        var (_, nh) = d.Measure(a.Name, GameTextStyle.UiControl, 22);
        d.Text(x0, cy - nh / 2, d.Fit(a.Name, GameTextStyle.UiControl, 22, right - x0 - d.U(8)), GameTextStyle.UiControl, 22, UiToken.Sub);
        d.Rule(x0, x1, y + h - d.U(1), UiToken.Rule, 0.4f);
        return y + h;
    }

    // How many buttons the inspector's foot shows (for the room the list above them has).
    private int Buttons(KeyAction? a, bool listening)
    {
        if (listening) return Capture.Id is { } id && Find(id) is { Menu: false } ? 2 : 1;
        if (_confirmGroup is not null) return 2;
        if (a is null) return 0;
        var n = 1;  // the raw-ID view
        if (a.Changed) n++;
        if (!a.Menu && !a.Key.IsNone) n++;
        if (GroupOf(a.Id) is { AnyChanged: true }) n++;
        return n;
    }

    private void DrawButtons(SystemDraw d, PageRect r, float x0, KeyAction? a, KeyAction? listening)
    {
        var ui = d.Ui;
        var step = d.U(49 + 15);
        var list = new List<(string Label, UiButtonKind Kind, Action Do, bool Focus)>();
        if (listening is not null)
        {
            list.Add((KilnText.T("keyspage.cancel") + "##kiln.keys.cancel", UiButtonKind.Secondary, () =>
            {
                StopCapture();
                UiGameLook.PlaySound(UiSound.Cancel);
            }, false));
            if (!listening.Menu)
                list.Add((KilnText.T("keyspage.unbind") + "##kiln.keys.unbind", UiButtonKind.Secondary, () => Unbind(listening), false));
        }
        else if (_confirmGroup is { } group)
        {
            var (_, th) = d.Measure("A", GameTextStyle.UiBody, 22);
            var ask = KilnText.T("keyspage.reset_group_ask", ("owner", group));
            var lines = d.Wrap(ask, GameTextStyle.UiBody, 22, r.Right - d.U(35) - x0);
            var ty = d.FootBottom(r) - 2 * step - lines.Length * th * 1.3f;
            d.Paragraph(x0, ty, r.Right - d.U(35) - x0, ask, GameTextStyle.UiBody, 22, UiToken.Ink);
            var focus = _focusConfirm;
            _focusConfirm = false;
            list.Add((KilnText.T("keyspage.keep") + "##kiln.keys.keep", UiButtonKind.Secondary, () =>
            {
                _confirmGroup = null;
                _restoreCell = true;
            }, focus));
            list.Add((KilnText.T("keyspage.reset_group") + "##kiln.keys.resetgroup", UiButtonKind.Destructive, () => ResetGroup(group), false));
        }
        else if (a is not null)
        {
            if (a.Changed)
                list.Add((KilnText.T("keyspage.reset") + "##kiln.keys.reset", UiButtonKind.Secondary, () =>
                {
                    KeyBindings.ResetSoon(a.Id);
                    UiGameLook.PlaySound(UiSound.Confirm);
                }, false));
            if (!a.Menu && !a.Key.IsNone)
                list.Add((KilnText.T("keyspage.unbind") + "##kiln.keys.unbind", UiButtonKind.Secondary, () => Unbind(a), false));
            if (GroupOf(a.Id) is { AnyChanged: true } g)
                list.Add((TextFit.NoId(KilnText.T("keyspage.reset_owner", ("owner", g.Name))) + "##kiln.keys.resetowner", UiButtonKind.Secondary, () =>
                {
                    _confirmGroup = g.Name;
                    _focusConfirm = true;
                }, false));
            list.Add(((_raw ? KilnText.T("keyspage.hide_raw") : KilnText.T("keyspage.show_raw")) + "##kiln.keys.raw", UiButtonKind.Secondary,
                () => _raw = !_raw, false));
        }
        var y = d.FootBottom(r) - list.Count * step + d.U(15);
        foreach (var (label, kind, act, focus) in list)
        {
            d.At(x0, y);
            if (focus) ui.FocusKeyboardHere();  // the next control: the safe answer
            if (ui.ActionButton(label, kind, new UiWidgetOptions { DefaultFocus = focus })) act();
            y += step;
        }
    }

    private void Unbind(KeyAction a)
    {
        if (a.Menu) return;
        if (Capture.Armed) StopCapture();
        KeyBindings.RebindSoon(a.Id, KeyChord.None);
        UiGameLook.PlaySound(UiSound.Confirm);
    }

    private void ResetGroup(string group)
    {
        _confirmGroup = null;
        _restoreCell = true;
        if (_groups.FirstOrDefault(g => g.Name == group) is not { } g) return;
        foreach (var a in g.Actions)
            if (a.Changed) KeyBindings.ResetSoon(a.Id);
        UiGameLook.PlaySound(UiSound.Confirm);
        Hud.Toast(KilnText.T("keyspage.toast.reset", ("owner", group)), ToastKind.Success, 2.5);
    }
}
