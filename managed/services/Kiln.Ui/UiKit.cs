// SPDX-License-Identifier: MIT
// UiKit: the drawing kit Kiln's own pages are made of (0.2.0-dev.32.9, docs/kiln/modding/ui-kit.md), public so a mod's window
// can look exactly like them. The Kiln shell's Keys, Server, Conflicts, Tools and Commands pages draw through it
// (SystemDraw, SystemPages.cs, forwards every piece here), so Kiln's pages and a mod's cannot drift apart: the book and
// inspector split (style.css .system-split), the book's head, the inspector's motif, captions with the diamond-tipped rule,
// key and value pairs, wrapped and cut styled text in any colour token, the cut-name tip, the game's icons with Kiln's own
// emblem where the art is missing, a mod's icon, state badges at a place, the thin scroll rail, clickable hand-drawn areas
// with the game's hover and focus sounds, the boxed record tile, the game's item slot drawn only (kiln.ui.widgets'
// item_slot_look, the code ItemSlotTile draws with) for pages that handle drag and drop, the focus ring and fill rules, and
// the empty state.
// Sizes are UI units (1920x1080 = 1 unit a pixel) times the scale Begin takes; colours are the tokens in effect (a window's
// UiDraw.TokenOverride included). Where the game's art or font is not there (a build without it, the first frames) every
// piece draws Kiln's flat fallback. Render thread only, inside a draw callback.
using System.Diagnostics.CodeAnalysis;
using System.Globalization;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>
/// The drawing kit Kiln's own menu pages are made of, for a mod's window or screen that should look exactly like them: the
/// list "book" beside a framed inspector, the book's head, captions with the diamond-tipped rule, key and value pairs, wrapped
/// and cut text in the game's type styles, the game's icons (with Kiln's emblem where the art is missing), your mod's icon,
/// badges, the thin scroll rail, clickable rows drawn by hand (with the game's hover and focus sounds), boxed record tiles,
/// item slots drawn by hand (<see cref="ItemSlot"/>), the focus ring and the empty state. Kiln's Keys, Server, Conflicts,
/// Tools and Commands pages draw through this same
/// class. Keep one per window and start it every frame:
/// <code>
/// private readonly UiKit _kit = new();
/// void Draw(UiDraw ui)
/// {
///     var k = _kit.Begin(ui);
///     var (book, info) = k.Split(k.ContentArea);
///     var top = k.BookHead(book, "Altars", "3 of 6");
///     // ... rows (UiScrollList + ui.ListRow), then the inspector:
///     var y = k.InspectorTop(info, "icons.baseInfo.iconFlameAltar", "Altar", "Cinderwatch");
///     y = k.Divider(info.X + k.U(35), info.X + info.Width - k.U(35), y, "Where");
/// }
/// </code>
/// Sizes are UI units (pixels at 1920x1080) times <see cref="Scale"/>; positions are screen pixels. The game-look widgets
/// (<see cref="UiDraw.ActionButton"/>, <see cref="UiDraw.ListRow"/>, ...) and <see cref="UiScrollList"/> go with it.
/// </summary>
/// <remarks>Render thread, inside a draw callback, after <see cref="Begin(UiDraw)"/>. Without kiln.ui.theme (an older Kiln, a
/// server) the text and art calls draw nothing and the shapes still draw. Since 0.2.0-dev.32.9.</remarks>
[ClientOnly]
[RenderThread]
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed partial class UiKit
{
    private UiDraw? _ui;
    private (float X, float Y)? _pointerWas;
    private string? _hoverWas, _hoverNow, _focusWas, _focusNow;
    private ulong _frame;

    /// <summary>A kit; start it each frame with <see cref="Begin(UiDraw)"/>.</summary>
    public UiKit() { }

    /// <summary>Kiln's own pages: the shell already plays the sounds its pages want (SystemDraw clears this).</summary>
    internal bool PlaysSounds { get; set; } = true;

    // ---- the frame ----

    /// <summary>
    /// Starts a frame in a window or screen of your own: the window's game-look scale (<see cref="UiDraw.Scale"/>), the tokens
    /// in effect now, and whether keyboard or controller navigation shows (<see cref="NavVisible"/>, the rule Kiln's menu
    /// uses: a controller button or stick or a navigation key shows it, moving or clicking the mouse hides it). Answers the
    /// kit.
    /// </summary>
    public UiKit Begin(UiDraw ui)
    {
        ArgumentNullException.ThrowIfNull(ui);
        Start(ui, ui.Scale);
        var input = UiWidgets.Input;
        // the shell's facts (KilnShell.Observe): a controller button held or a stick pushed, a navigation key, the mouse
        NavVisible = NavCue.Next(NavVisible, NavCue.PadHeld(input) != 0, NavCue.NavKeys(ui), NavCue.PointerMoved(ui, input, ref _pointerWas));
        return this;
    }

    /// <summary>Starts a frame of your section in Kiln's menu (<see cref="Ui.AddMenuSection"/>): the shell's scale and its
    /// navigation state (<see cref="UiMenuPageContext.Scale"/>, <see cref="UiMenuPageContext.NavVisible"/>), so your page
    /// matches the pages around it. Answers the kit.</summary>
    public UiKit Begin(UiDraw ui, UiMenuPageContext page)
    {
        ArgumentNullException.ThrowIfNull(ui);
        ArgumentNullException.ThrowIfNull(page);
        Start(ui, page.Scale);
        NavVisible = page.NavVisible;
        return this;
    }

    /// <summary>Kiln's own pages (SystemDraw): the shell's scale and navigation state.</summary>
    internal UiKit BeginFor(UiDraw ui, float scale, bool navVisible)
    {
        Start(ui, scale);
        NavVisible = navVisible;
        return this;
    }

    private void Start(UiDraw ui, float scale)
    {
        _ui = ui;
        Scale = scale > 0 && float.IsFinite(scale) ? scale : 1;
        Tokens = UiGameLook.Tokens;
        // the areas hovered and focused last frame: once per overlay frame, so a page that begins the kit twice in one frame
        // (two panels, two windows on one kit) does not forget them and replay its hover sound every frame (0: no frame count)
        var frame = ui.FrameNumber;
        if (frame == 0 || frame != _frame) (_hoverWas, _hoverNow, _focusWas, _focusNow) = (_hoverNow, null, _focusNow, null);
        _frame = frame;
    }

    /// <summary>The draw callback's <see cref="UiDraw"/> of this frame (<see cref="Begin(UiDraw)"/>).</summary>
    /// <exception cref="InvalidOperationException">Before the first <see cref="Begin(UiDraw)"/>.</exception>
    public UiDraw Draw => _ui ?? throw new InvalidOperationException("Call UiKit.Begin(ui) first, in the draw callback.");

    /// <summary>Pixels per UI unit this frame.</summary>
    public float Scale { get; internal set; } = 1;

    /// <summary>The tokens in effect when the frame began (<see cref="UiGameLook.Tokens"/>).</summary>
    public UiTokens Tokens { get; internal set; } = UiGameLook.Tokens;

    /// <summary>Keyboard or controller navigation shows: a focused row draws the cream focus fill (<see cref="FillShown"/>)
    /// and <see cref="Focus"/> its outline. Kept by <see cref="Begin(UiDraw)"/>; set it to drive it yourself.</summary>
    public bool NavVisible { get; set; }

    /// <summary>How much the player's text scale grows rows that hold text: 1 at 100 % and below, 1.4 at 140 %. Kiln's
    /// settings and keys rows are their height in units times this.</summary>
    public float TextGrow => Math.Max(1f, Tokens.TextScale > 0 ? Tokens.TextScale : 1f);

    /// <summary>The space left in the current window or child region at the cursor, in screen pixels (where your page's
    /// layout goes).</summary>
    public UiRect ContentArea
    {
        get
        {
            var c = Draw.Cursor;
            return new UiRect(c.ScreenX, c.ScreenY, Math.Max(0, c.AvailWidth), Math.Max(0, c.AvailHeight));
        }
    }

    /// <summary><paramref name="units"/> UI units in pixels.</summary>
    public float U(float units) => units * Scale;

    /// <summary>A colour token's colour, its alpha times <paramref name="alpha"/> (0 to 1).</summary>
    public Color TokenColor(UiToken token, float alpha = 1)
    {
        var c = Tokens[token];
        return alpha >= 0.999f ? c : c.WithAlpha((byte)Math.Clamp(MathF.Round(c.A * alpha), 0, 255));
    }

    // ---- text ----

    // by the exact type token pushed, not the tokens' revision (it changes with the player's settings only): a mod's window
    // whose own override changes a style's size or face would otherwise hand that size to Kiln's pages, or theirs to it
    private static readonly Dictionary<(GameTextStyle, UiTypeToken), UiTokenOverride> Inks = [];

    /// <summary>Styled text in the game's type (<see cref="UiDraw.StyledText"/>) at (<paramref name="x"/>, <paramref
    /// name="y"/>) screen pixels, its top; <paramref name="size"/> in units (0: the style's); <paramref name="ink"/> another
    /// colour token than the style's (null: the style's). Nothing for null or empty text.</summary>
    public void Text(float x, float y, string? text, GameTextStyle style, float size = 0, UiToken? ink = null,
        TextAlign align = TextAlign.Left, UiLayer layer = UiLayer.Window)
    {
        if (string.IsNullOrEmpty(text)) return;
        var ui = Draw;
        var type = Tokens.TypeOf(style);
        if (ink is null || ink == type.Color)
        {
            ui.StyledText(x, y, text, style, size, align, layer);
            return;
        }
        using (ui.TokenOverride(InkOf(Tokens, style, ink.Value))) ui.StyledText(x, y, text, style, size, align, layer);
    }

    /// <summary>The override that draws <paramref name="style"/> in <paramref name="ink"/> under tokens <paramref name="t"/>
    /// (made once per style and type token). Render thread.</summary>
    internal static UiTokenOverride InkOf(UiTokens t, GameTextStyle style, UiToken ink)
    {
        var key = (style, t.TypeOf(style) with { Color = ink });
        if (Inks.TryGetValue(key, out var o)) return o;
        if (Inks.Count >= 512) Inks.Clear();  // a text-scale change makes new sizes: the old ones are never asked again
        return Inks[key] = new UiTokenOverride().SetType(style, key.Item2);
    }

    /// <summary>The size of styled text in pixels ((0, 0) for null or empty text).</summary>
    public (float Width, float Height) Measure(string? text, GameTextStyle style, float size = 0) =>
        string.IsNullOrEmpty(text) ? (0, 0) : Draw.MeasureStyledText(text, style, size);

    /// <summary>The face's line: 1.2 em, what the game's Harmonique measures at every size.</summary>
    internal const float LineEm = 1.2f;

    /// <summary>The height a line of <paramref name="style"/> at <paramref name="size"/> units (0: the style's) takes in a
    /// stack of rows, in pixels: the face's line (1.2 em), not the measured text, so rows keep Kiln's rhythm with any
    /// font.</summary>
    public float LineHeight(GameTextStyle style, float size = 0) => U((size > 0 ? size : Tokens.TypeOf(style).Size) * LineEm);

    /// <summary><paramref name="text"/>, or its start and "…" when it is wider than <paramref name="width"/> pixels.</summary>
    public string Fit(string text, GameTextStyle style, float size, float width)
    {
        ArgumentNullException.ThrowIfNull(text);
        return TextFit.Ellipsize(text, width, t => Measure(t, style, size).Width);
    }

    private readonly Dictionary<(string, GameTextStyle, float, int), string[]> _wrapped = [];
    private uint _wrappedRevision = uint.MaxValue;

    /// <summary>How many wrapped paragraphs the kit keeps before it starts over (512). A window that wraps more in one frame (Kiln's
    /// What's new: up to 10 versions of 30 notes for each mod that updated) asks for more, or every frame would wrap them all
    /// again.</summary>
    internal int WrapsKept { get; init; } = 512;

    /// <summary>A paragraph wrapped at <paramref name="width"/> pixels from (<paramref name="x"/>, <paramref name="y"/>);
    /// answers its height in pixels. <paramref name="maxLines"/> cuts it (the last line ends in "…"); <paramref
    /// name="lineGap"/> is the line advance as a multiple of the size. New lines in the text are kept.</summary>
    public float Paragraph(float x, float y, float width, string? text, GameTextStyle style, float size = 0, UiToken? ink = null,
        int maxLines = int.MaxValue, float lineGap = 1.3f)
    {
        if (string.IsNullOrEmpty(text) || width <= 0) return 0;
        var lines = Wrap(text, style, size, width);
        var h = LineHeight(style, size);
        // style.css line-height: the font size times lineGap (the measured height carries the face's own leading)
        var step = (size > 0 ? U(size) : h) * lineGap;
        var n = Math.Min(lines.Length, maxLines);
        for (var i = 0; i < n; i++)
        {
            var line = i == n - 1 && n < lines.Length ? Fit(lines[i] + " …", style, size, width) : lines[i];
            Text(x, y + i * step, line, style, size, ink);
        }
        return n == 0 ? 0 : (n - 1) * step + h;
    }

    /// <summary>How many lines of a <see cref="Paragraph"/> in <paramref name="style"/> at <paramref name="size"/> units fit
    /// in <paramref name="height"/> pixels (0 when not one): give it as <c>maxLines</c> to keep text over a foot.</summary>
    public int LinesIn(float height, GameTextStyle style, float size = 0, float lineGap = 1.3f)
    {
        var h = LineHeight(style, size);
        var step = (size > 0 ? U(size) : h) * lineGap;
        if (height < h || step <= 0) return 0;
        return (int)Math.Min(int.MaxValue - 1, MathF.Floor((height - h) / step)) + 1;
    }

    /// <summary>The lines of a wrapped paragraph (cached per text, style and width).</summary>
    internal string[] Wrap(string text, GameTextStyle style, float size, float width)
    {
        if (Tokens.Revision != _wrappedRevision || _wrapped.Count > WrapsKept)
        {
            _wrapped.Clear();
            _wrappedRevision = Tokens.Revision;
        }
        var key = (text, style, size, (int)width);
        if (!_wrapped.TryGetValue(key, out var lines))
            _wrapped[key] = lines = TextFit.Wrap(text, width, t => Measure(t, style, size).Width);
        return lines;
    }

    /// <summary>A tip with <paramref name="text"/> whole, over everything, its top left at (<paramref name="x"/>, <paramref
    /// name="y"/>) and kept left of <paramref name="right"/>: the name a row had to cut (<see cref="Fit"/>), shown while the
    /// pointer is on the row or it has the focus. For a tip over a widget use <see cref="UiDraw.InfoTip"/>.</summary>
    public void Tip(float x, float y, string text, float right)
    {
        ArgumentNullException.ThrowIfNull(text);
        var ui = Draw;
        var (tw, th) = Measure(text, GameTextStyle.UiControl, 21);
        float pad = U(10), w = tw + 2 * pad, h = th + U(12);
        x = Math.Max(U(4), Math.Min(x - pad, right - w));
        y -= U(6);
        ui.DrawRect(UiLayer.Foreground, x, y, x + w, y + h, TokenColor(UiToken.Tooltip));
        ui.DrawRect(UiLayer.Foreground, x, y, x + w, y + h, TokenColor(UiToken.TooltipEdge), 0, Math.Max(1, U(1)));
        using (ui.TokenOverride(InkOf(Tokens, GameTextStyle.UiControl, UiToken.Ink)))
            ui.StyledText(x + pad, y + U(6), text, GameTextStyle.UiControl, 21, TextAlign.Left, UiLayer.Foreground);
    }

    // ---- shapes and art ----

    /// <summary>A rectangle filled with <paramref name="color"/>, or its outline <paramref name="thickness"/> pixels wide.
    /// Square corners, as every surface of the design.</summary>
    public void Rect(float x0, float y0, float x1, float y1, Color color, float thickness = 0) =>
        Draw.DrawRect(UiLayer.Window, x0, y0, x1, y1, color, 0, thickness);

    /// <summary>A hairline (one unit, at least one pixel) across (<paramref name="x0"/>, <paramref name="x1"/>) at
    /// <paramref name="y"/>.</summary>
    public void Rule(float x0, float x1, float y, UiToken token = UiToken.Rule, float alpha = 1) =>
        Rect(x0, y, x1, y + Math.Max(1, U(1)), TokenColor(token, alpha));

    private static readonly UiNineSliceOptions Stretched = new() { Stretch = true };

    /// <summary>A white-mask icon of the game's UI art by its configuration's field path ("icons.genericIcons.settings",
    /// <see cref="UiGameLook.ArtAt"/>), <paramref name="size"/> pixels square, tinted. False when it is not ready (loading,
    /// or not in this game build).</summary>
    public bool Icon(string path, float x, float y, float size, Color tint)
    {
        ArgumentNullException.ThrowIfNull(path);
        var art = UiGameLook.ArtAt(path);
        return art is { State: UiArtState.Ready } && Draw.NineSlice(art, x, y, x + size, y + size, tint, UiLayer.Window, Stretched);
    }

    /// <summary><see cref="Icon"/>, or Kiln's own emblem in its place (a diamond in a diamond, tinted) when this game build
    /// has no such art or it is not read yet: never a blank.</summary>
    public void IconOr(string path, float x, float y, float size, Color tint)
    {
        if (Icon(path, x, y, size, tint)) return;
        Emblem(x, y, size, tint);
    }

    // Kiln's emblem in a size-pixel square: a diamond in a diamond, tinted (where a picture is missing: never a blank)
    private void Emblem(float x, float y, float size, Color tint)
    {
        float cx = x + size / 2, cy = y + size / 2;
        Diamond(cx, cy, size * 0.62f, tint);
        Diamond(cx, cy, size * 0.62f - U(4), TokenColor(UiToken.Panel));
        Diamond(cx, cy, size * 0.26f, tint);
    }

    /// <summary>
    /// A picture's art fitted in a <paramref name="size"/>-pixel square at (<paramref name="x"/>, <paramref name="y"/>)
    /// (<see cref="UiDraw.ImageTrimmed(UiImage, float, float)"/>: its transparent margin left out, its shape kept, centred;
    /// an item's icon shows its placeholder while it loads), or Kiln's emblem tinted <paramref name="tint"/> where there is
    /// none (null, an item's icon where item icons are not drawn, a freed picture). Moves the cursor.
    /// </summary>
    private void PictureOr(UiImage? picture, float x, float y, float size, Color tint)
    {
        var drawn = picture is not null && UiNative.HasGameUi && (picture.Item is not null ? Ui.ItemIconsAvailable : picture.Handle != 0);
        if (!drawn)
        {
            Emblem(x, y, size, tint);
            return;
        }
        At(x, y);
        Draw.ImageTrimmed(picture!, size, size);
    }

    /// <summary>The design's small diamond, <paramref name="size"/> pixels across (the game's art, or a square).</summary>
    public void Diamond(float cx, float cy, float size, Color fill)
    {
        var art = UiGameLook.Art(UiArt.Diamond);
        var h = size / 2;
        if (art is { State: UiArtState.Ready } && Draw.NineSlice(art, cx - h, cy - h, cx + h, cy + h, fill, UiLayer.Window, Stretched)) return;
        var q = h * 0.72f;
        Draw.DrawRect(UiLayer.Window, cx - q, cy - q, cx + q, cy + q, fill);
    }

    // each mod's picture, looked up once per kit: ModIcons.Of reads the mod's folder (its manifest, its icon file's size),
    // which must not happen on the render thread every frame
    private readonly Dictionary<string, ModIcon> _modIcons = new(StringComparer.Ordinal);

    /// <summary>The picture of Kiln mod <paramref name="modId"/> (<see cref="ModIcons.Of"/>: its icon, or the Kiln emblem),
    /// <paramref name="size"/> pixels square at (<paramref name="x"/>, <paramref name="y"/>), as Kiln's Mods and Settings
    /// pages show it. The kit looks the picture up once (a new kit, as your window after a reload, looks again). False
    /// without an overlay.</summary>
    public bool ModPicture(string modId, float x, float y, float size)
    {
        ArgumentNullException.ThrowIfNull(modId);
        if (!_modIcons.TryGetValue(modId, out var icon))
        {
            if (_modIcons.Count >= 64) _modIcons.Clear();
            _modIcons[modId] = icon = ModIcons.Of(modId);
        }
        return ModIcons.Image(icon) is { } img && Draw.NineSliceImage(img, x, y, x + size, y + size, Stretched);
    }

    // ---- placing widgets, hand-drawn controls ----

    /// <summary>The cursor at (<paramref name="x"/>, <paramref name="y"/>) screen pixels in the current window or child
    /// region (its scroll included): the next widget goes there.</summary>
    public void At(float x, float y)
    {
        var c = Draw.Cursor;
        Draw.SetCursor(x - c.WindowX, y - c.WindowY + c.ScrollY);
    }

    /// <summary>A state badge (<see cref="UiDraw.StateBadge"/>) whose right edge is at <paramref name="right"/>, centred on
    /// <paramref name="cy"/>, sized to its words at the player's text scale; answers its left edge (where the text before it
    /// must end). <paramref name="maxWidth"/> pixels at most (0: any width; since 0.2.0-dev.32.9): longer words are cut with
    /// "…".</summary>
    public float Badge(float right, float cy, string text, UiTone tone, float maxWidth = 0)
    {
        ArgumentNullException.ThrowIfNull(text);
        if (maxWidth > 0 && BadgeWidth(text) > maxWidth)
            text = Fit(text, GameTextStyle.UiSecondary, BadgeTextSize, Math.Max(0, maxWidth - U(BadgeChrome)));
        var (tw, th) = Measure(text, GameTextStyle.UiSecondary, BadgeTextSize);
        var w = U(BadgeChrome) + tw;
        var h = U(8) + Math.Max(th * 1.12f, U(11));
        Draw.PlaceNextWidget(right - w, cy - h / 2, right, cy + h / 2);
        Draw.StateBadge(text, tone);
        return right - w;
    }

    /// <summary>The width in pixels <see cref="Badge"/> gives a badge with <paramref name="text"/> (its glyph, padding and
    /// words at the player's text scale): to lay out what goes before it (a message cut to fit) before you draw it. Since
    /// 0.2.0-dev.32.9.</summary>
    public float BadgeWidth(string text)
    {
        ArgumentNullException.ThrowIfNull(text);
        return U(BadgeChrome) + Measure(text, GameTextStyle.UiSecondary, BadgeTextSize).Width;
    }

    // kiln.ui.widgets' badge (widgets_state.h): 9-unit padding twice, an 11-unit glyph and a 7-unit gap around the words at 17
    // units, which it draws at the player's text scale (an explicit size reaches the theme's text unscaled: the kit scales it)
    private const float BadgeChrome = 2 * 9 + 11 + 7;
    private float BadgeTextSize => 17 * (Tokens.TextScale > 0 ? Tokens.TextScale : 1);

    /// <summary>The thin scroll rail with the game's gold thumb at <paramref name="x"/> (its left) beside a region you scroll
    /// yourself, from <paramref name="y0"/> to <paramref name="y1"/>; nothing when <paramref name="scrollMax"/> is 0. A
    /// <see cref="UiScrollList"/> draws its own.</summary>
    public void ScrollRail(float x, float y0, float y1, float scroll, float scrollMax)
    {
        if (scrollMax <= 0.5f || y1 <= y0) return;
        var w = U(4);
        Rect(x, y0, x + w, y1, TokenColor(UiToken.Field));
        var view = y1 - y0;
        var thumb = Math.Max(U(36), view * view / (view + scrollMax));
        var t = y0 + (view - thumb) * Math.Clamp(scroll / scrollMax, 0, 1);
        var art = UiGameLook.Art(UiArt.ScrollThumb);
        if (!(art is { State: UiArtState.Ready } && Draw.NineSlice(art, x - U(2), t, x + w + U(2), t + thumb, TokenColor(UiToken.ScrollThumb))))
            Rect(x, t, x + w, t + thumb, TokenColor(UiToken.ScrollThumb));
    }

    /// <summary>
    /// A clickable area over (<paramref name="x0"/>, <paramref name="y0"/>)-(<paramref name="x1"/>, <paramref name="y1"/>)
    /// screen pixels that draws nothing itself (you draw the row, then <see cref="Focus"/>): mouse, keyboard and controller
    /// reach it like any widget. <paramref name="focusNow"/> gives it the keyboard and controller focus this frame. It plays
    /// the game's hover sound when the pointer arrives and its focus sound when navigation lands on it. Answers the click
    /// (also A / Enter) and its state (hover, focus).
    /// </summary>
    public (bool Clicked, UiItem Item) Hit(string id, float x0, float y0, float x1, float y1, bool focusNow = false, bool disabled = false)
    {
        ArgumentNullException.ThrowIfNull(id);
        var ui = Draw;
        At(x0, y0);
        var clear = Color.Black.WithAlpha(0);
        bool clicked;
        using (ui.PushColor(UiColorSlot.Header, clear))
        using (ui.PushColor(UiColorSlot.HeaderHovered, clear))
        using (ui.PushColor(UiColorSlot.HeaderActive, clear))
        using (ui.PushColor(UiColorSlot.NavCursor, clear))  // the page draws the focus outline (FocusRing)
        {
            if (focusNow) ui.FocusKeyboardHere();
            clicked = ui.Selectable(id, false, Math.Max(1, x1 - x0), Math.Max(1, y1 - y0),
                UiSelectableFlags.AllowOverlap | (disabled ? UiSelectableFlags.Disabled : 0));
        }
        var item = ui.LastItem;
        if (PlaysSounds) Sounds(id, item);
        return (clicked && !disabled, item);
    }

    // The game's hover sound when the pointer reaches a hand-drawn area, its focus sound when navigation lands on one (once
    // per arrival: the area hovered or focused in the frame before stays silent).
    private void Sounds(string id, in UiItem item)
    {
        if (item.Hovered)
        {
            if (_hoverNow is null && !string.Equals(id, _hoverWas, StringComparison.Ordinal)) UiGameLook.PlaySound(UiSound.Hover);
            _hoverNow ??= id;
        }
        if (item.Focused)
        {
            if (_focusNow is null && NavVisible && !string.Equals(id, _focusWas, StringComparison.Ordinal)) UiGameLook.PlaySound(UiSound.Focus);
            _focusNow ??= id;
        }
    }

    /// <summary>The focus outline (gold, outside the rectangle) around a hand-drawn control, only while keyboard or
    /// controller navigation shows (<see cref="NavVisible"/>).</summary>
    public void Focus(float x0, float y0, float x1, float y1)
    {
        if (!NavVisible) return;
        Draw.FocusRing(x0, y0, x1, y1);
    }

    /// <summary>The cream focus fill shows on this row (it has the focus and navigation shows): draw its text in
    /// <see cref="UiToken.FocusInk"/> and <see cref="UiToken.FocusSub"/> (<see cref="RowInk"/>). For content you draw over a
    /// <see cref="UiDraw.ListRow"/> or <see cref="UiDraw.Card"/> (pass <see cref="UiDraw.LastWidget"/>).</summary>
    public bool FillShown(in UiWidgetState row) => row.Focused && NavVisible;

    /// <summary>The colour token for text you draw over a row (<see cref="FillShown"/>): <paramref name="normal"/> on the
    /// plain row; on the cream focus fill <see cref="UiToken.FocusInk"/> for <see cref="UiToken.Ink"/> and
    /// <see cref="UiToken.FocusSub"/> for every other.</summary>
    public UiToken RowInk(in UiWidgetState row, UiToken normal = UiToken.Ink) =>
        !FillShown(row) ? normal : normal == UiToken.Ink ? UiToken.FocusInk : UiToken.FocusSub;

    /// <summary>
    /// A boxed record tile drawn by hand (Kiln's Conflicts and Server records): the panel ground, hover and selected grounds,
    /// the cream fill while it has the focus and navigation shows, its edge, the selected row's gold bar on the left and the
    /// focus outline. Give it a <see cref="Hit"/>'s state. Answers whether the cream fill shows (draw the text in
    /// <see cref="UiToken.FocusInk"/> then).
    /// </summary>
    public bool Tile(float x0, float y0, float x1, float y1, bool selected, in UiItem item)
    {
        var fill = item.Focused && NavVisible;
        Rect(x0, y0, x1, y1, TokenColor(fill ? UiToken.FocusFill : selected ? UiToken.Selected : item.Hovered ? UiToken.Hover : UiToken.Panel));
        Rect(x0, y0, x1, y1, TokenColor(UiToken.Edge), U(1));
        if (selected) Rect(x0, y0, x0 + U(3), y1, TokenColor(UiToken.SelectedBar));
        if (item.Focused) Focus(x0, y0, x1, y1);
        return fill;
    }

    /// <summary>
    /// The game's item slot over (<paramref name="x0"/>, <paramref name="y0"/>)-(<paramref name="x1"/>, <paramref
    /// name="y1"/>) screen pixels, drawn only: <see cref="UiDraw.ItemSlotTile"/>'s look, from the same code (the slot's shape
    /// and outline tinted by <paramref name="rarity"/>, <paramref name="icon"/> in it, the hover glow, the pressed look, a
    /// <paramref name="selected"/> slot's gold outline, the focus outline while <see cref="NavVisible"/>, dimmed when
    /// <paramref name="disabled"/>), with no input of its own: for slots whose clicks, drags and drops your page handles.
    /// Give it your area's state: a <see cref="Hit"/>'s, or <see cref="UiDraw.LastItem"/> after your own drag source
    /// (<c>item with { Hovered = true }</c> for the slot a drag is over). <paramref name="corner"/> is a count or a short
    /// word on a dark plate in the slot's bottom right corner (<see cref="CountText"/>; null: none). No sound: <see cref="Hit"/>
    /// plays them. False without kiln.ui.widgets (an older Kiln, a server). Since 0.2.0-dev.32.9.
    /// </summary>
    /// <example><code>
    /// var (clicked, item) = k.Hit("##bag" + i, x, y, x + side, y + side);
    /// k.ItemSlot(x, y, x + side, y + side, Ui.ItemImage(slot.Item), i == _chosen, item, corner: UiKit.CountText(slot.Count));
    /// </code></example>
    public bool ItemSlot(float x0, float y0, float x1, float y1, UiImage? icon, bool selected, in UiItem item, Color? rarity = null,
        string? corner = null, bool disabled = false) =>
        Draw.ItemSlotLook(x0, y0, x1, y1, icon, rarity, corner, SlotLookOf(selected, item, disabled, NavVisible));

    /// <summary>ItemSlot's states as kiln.ui.widgets' KILN_UI_SLOT_* bits: hovered, pressed (held while the pointer is on it),
    /// the focus outline only while navigation shows, selected, disabled.</summary>
    internal static uint SlotLookOf(bool selected, in UiItem item, bool disabled, bool navVisible) =>
        (item.Hovered ? WidgetsNative.SlotHovered : 0) | (item.Hovered && item.Active ? WidgetsNative.SlotPressed : 0) |
        (item.Focused && navVisible ? WidgetsNative.SlotFocused : 0) | (selected ? WidgetsNative.SlotSelected : 0) |
        (disabled ? WidgetsNative.SlotDisabled : 0);

    private static readonly (double Size, string Unit)[] CountUnits = [(1e3, "k"), (1e6, "M"), (1e9, "B"), (1e12, "T")];

    /// <summary>A count for a slot's corner (<see cref="ItemSlot"/>), short enough for a slot (five characters below 1,000
    /// trillion), in the player's culture: up to 9,999 as it is, then thousands, millions, billions and trillions, with one
    /// decimal below 100 (12.4k, 386k, 3.1M, 2B). A new string each call: keep it while the count stays the same.</summary>
    public static string CountText(long count)
    {
        var c = CultureInfo.CurrentCulture;
        if (count is > -10_000 and < 10_000) return count.ToString("N0", c);
        var sign = count < 0 ? c.NumberFormat.NegativeSign : "";
        var n = Math.Abs((double)count);
        for (var i = CountUnits.Length - 1; i >= 0; i--)
        {
            var (size, unit) = CountUnits[i];
            if (n < size) continue;
            var v = n / size;
            var digits = v < 99.95 ? 1 : 0;
            v = Math.Round(v, digits, MidpointRounding.AwayFromZero);
            if (v >= 1000 && i + 1 < CountUnits.Length) (v, unit, digits) = (Math.Round(n / CountUnits[i + 1].Size, 1, MidpointRounding.AwayFromZero), CountUnits[i + 1].Unit, 1);
            return sign + v.ToString(digits == 1 ? "0.#" : "0", c) + unit;
        }
        return count.ToString("N0", c);
    }

    // ---- the page's layout: a book and an inspector ----

    /// <summary>The book's share and the inspector's of <see cref="Split"/> (style.css .system-split: 1.46fr : 0.87fr) and
    /// the gap between them in units.</summary>
    internal const float BookShare = 1.46f, InfoShare = 0.87f, SplitGap = 22;

    /// <summary>The numbers behind <see cref="InspectorFootUnits"/> and <see cref="SectionGapUnits"/> (SystemDraw's constants).</summary>
    internal const float InspectorFoot = 34, SectionGap = 13;

    /// <summary>Units from the inspector's bottom edge to its foot buttons' bottom (<see cref="InspectorFootBottom"/>): more
    /// than the framed panel's padding, so the panel never scrolls. Read at run time (not a constant copied into your mod), so
    /// your page follows when Kiln's pages change it.</summary>
    public static float InspectorFootUnits => InspectorFoot;

    /// <summary>Units between an inspector's paragraph and its next <see cref="Divider"/>. Read at run time, as
    /// <see cref="InspectorFootUnits"/>.</summary>
    public static float SectionGapUnits => SectionGap;

    /// <summary>Kiln's split of a work area: the list book on the left and the framed inspector on the right (1.46 : 0.87 with
    /// a 22-unit gap, Kiln's Keys, Server, Conflicts, Tools and Commands pages). Draw each on a <see cref="UiDraw.BeginGamePanel"/>
    /// (<see cref="UiPanelStyle.Book"/>, <see cref="UiPanelStyle.Framed"/>) of its size (<c>rect.Width / kit.Scale</c>
    /// units).</summary>
    public (UiRect Book, UiRect Inspector) Split(UiRect area)
    {
        var (bx, by, bw, bh, ix, iw) = SplitOf(area.X, area.Y, area.Width, area.Height, Scale);
        return (new UiRect(bx, by, bw, bh), new UiRect(ix, by, iw, bh));
    }

    /// <summary>The split's numbers (SystemSplit and <see cref="Split"/>): the book's rectangle, the inspector's left and width.</summary>
    internal static (float X, float Y, float BookW, float H, float InfoX, float InfoW) SplitOf(float x, float y, float width, float height, float s)
    {
        var gap = SplitGap * s;
        var w = Math.Max(0, width - gap);
        var book = MathF.Round(w * BookShare / (BookShare + InfoShare));
        return (x, y, book, height, x + book + gap, w - book);
    }

    /// <summary>The book's head: the screen title in capitals (46 units) and a counter on its right (a plain warm caption, or
    /// a badge of <paramref name="counterTone"/>). Answers where the book's content starts (screen pixels).</summary>
    public float BookHead(UiRect book, string title, string? counter = null, UiTone? counterTone = null)
    {
        ArgumentNullException.ThrowIfNull(title);
        float x = book.X + U(33), y = book.Y + U(26), right = book.X + book.Width - U(33);
        var caps = title.ToUpper(CultureInfo.CurrentCulture);
        Text(x, y, caps, GameTextStyle.UiScreenTitle, 46);
        var th = LineHeight(GameTextStyle.UiScreenTitle, 46);
        if (!string.IsNullOrEmpty(counter))
        {
            var cy = y + th / 2 + U(4);
            // a badge never runs into the title (a large text scale, a long translation): cut with "…" where it would
            if (counterTone is { } tone) Badge(right, cy, counter, tone, Math.Max(U(60), right - x - Measure(caps, GameTextStyle.UiScreenTitle, 46).Width - U(24)));
            else
            {
                // style.css .counter: 19 units, #d3c7a9 (the warm caption's colour, not the frames' gold)
                var (_, ch) = Measure(counter, GameTextStyle.UiSecondary, 19);
                Text(right, cy - ch / 2, counter, GameTextStyle.UiSecondary, 19, UiToken.CaptionGold, TextAlign.Right);
            }
        }
        return y + th + U(30);
    }

    /// <summary>The book's numbers in units (the Mods and Commands pages: style.css .searchline, .listwindow, .listfoot).</summary>
    internal const float BookLineX = 30, BookSearchTop = 108, BookControlH = 47, BookListTop = 168, BookListLeft = 24, BookListRight = 21,
        BookFootH = 60, BookFootMid = 27, BookFootSize = 17;

    /// <summary>The parts of a book under its <see cref="BookHead"/>, as Kiln's Mods and Commands pages place them: the search
    /// line (a <see cref="UiDraw.SearchField"/> and maybe a <see cref="UiDraw.Dropdown"/> beside it: <see
    /// cref="UiDraw.PlaceNextWidget"/>), the list (a child region for a <see cref="UiScrollList"/> of <see
    /// cref="UiDraw.ListRow"/>s, or <see cref="EmptyState"/>) and the foot (<see cref="BookFoot"/>), in screen pixels.</summary>
    public (UiRect Search, UiRect List, UiRect Foot) BookLayout(UiRect book)
    {
        float right = book.X + book.Width, bottom = book.Y + book.Height;
        var search = new UiRect(book.X + U(BookLineX), book.Y + U(BookSearchTop), Math.Max(0, book.Width - U(2 * BookLineX)), U(BookControlH));
        var list = new UiRect(book.X + U(BookListLeft), book.Y + U(BookListTop), Math.Max(0, book.Width - U(BookListLeft + BookListRight)),
            Math.Max(0, book.Height - U(BookListTop + BookFootH)));
        var foot = new UiRect(book.X + U(BookLineX), bottom - U(BookFootH), Math.Max(0, right - U(BookLineX) - (book.X + U(BookLineX))), U(BookFootH));
        return (search, list, foot);
    }

    /// <summary>A book's foot (<see cref="BookLayout"/>): the hairline over it and <paramref name="counter"/> on its left in
    /// muted type ("12–19 of 46": <see cref="RangeText"/>; null: none). Answers the foot's middle line (screen pixels), for a
    /// compact button at its right end.</summary>
    public float BookFoot(UiRect foot, string? counter)
    {
        Rule(foot.X, foot.X + foot.Width, foot.Y);
        var mid = foot.Y + U(BookFootMid);  // .listfoot: 17 units over the text, 18 under
        if (!string.IsNullOrEmpty(counter))
        {
            var (_, rh) = Measure(counter, GameTextStyle.UiSecondary, BookFootSize);
            Text(foot.X, mid - rh / 2, counter, GameTextStyle.UiSecondary, BookFootSize, UiToken.Muted);
        }
        return mid;
    }

    /// <summary>The range counter of a list in the player's language, as Kiln's lists show it: "12–19 of 46" for the rows in
    /// view (after its <see cref="UiScrollList.End"/>), "0 of 46" when none is. A new string each
    /// call: keep it while the range stays the same.</summary>
    public string RangeText(UiScrollList list)
    {
        ArgumentNullException.ThrowIfNull(list);
        var v = list.Visible;
        return ModsRules.RangeText(v.First, v.Last, list.Count);
    }

    /// <summary>Where the inspector's foot buttons end (screen pixels): <see cref="InspectorFootUnits"/> over its bottom.</summary>
    public float InspectorFootBottom(UiRect inspector) => inspector.Y + inspector.Height - U(InspectorFoot);

    /// <summary>The inspector's head: the motif (the game icon at <paramref name="iconPath"/>, or Kiln's emblem, over a warm
    /// rule), a gold caption in capitals and the heading (43 units, up to two lines). Answers where its body starts. An item's
    /// icon or your mod's in the motif instead: <see cref="InspectorTop(UiRect, UiImage, string, string)"/>.</summary>
    public float InspectorTop(UiRect inspector, string iconPath, string caption, string heading)
    {
        ArgumentNullException.ThrowIfNull(iconPath);
        ArgumentNullException.ThrowIfNull(caption);
        ArgumentNullException.ThrowIfNull(heading);
        var (px, py, size) = MotifPicture(inspector);
        IconOr(iconPath, px, py, size, TokenColor(UiToken.Trim));
        return InspectorHead(inspector, caption, heading);
    }

    /// <summary>
    /// <see cref="InspectorTop(UiRect, string, string, string)"/> with a picture of yours in the motif instead of a game icon:
    /// an item's icon (<see cref="Ui.ItemImage"/>), your mod's (<see cref="ModIcons.Image"/>), the game's art
    /// (<see cref="UiGameArt.Image"/>) or a PNG of yours (<see cref="Ui.LoadImage(string)"/>), in full colour, its art fitted
    /// in the motif's 61-unit square (the transparent margin left out); Kiln's emblem where it is null or not drawn here.
    /// Answers where the body starts. Since 0.2.0-dev.32.9.
    /// </summary>
    /// <example><c>var y = k.InspectorTop(info, Ui.ItemImage(stack.Item), "Stored stack", Items.DisplayName(stack.Item));</c></example>
    public float InspectorTop(UiRect inspector, UiImage? picture, string caption, string heading)
    {
        ArgumentNullException.ThrowIfNull(caption);
        ArgumentNullException.ThrowIfNull(heading);
        var (px, py, size) = MotifPicture(inspector);
        PictureOr(picture, px, py, size, TokenColor(UiToken.Trim));
        return InspectorHead(inspector, caption, heading);
    }

    // The inspector motif's picture square: 61 units, 2 in from the text's left, in the middle of the 102-unit motif.
    private (float X, float Y, float Size) MotifPicture(UiRect inspector)
    {
        float x0 = inspector.X + U(35), y = inspector.Y + U(30), motif = U(102);
        return (x0 + U(2), y - U(4) + (motif - U(61)) / 2, U(61));
    }

    // The rest of InspectorTop after the motif's picture: the warm rule under the motif, the caption, the heading.
    private float InspectorHead(UiRect inspector, string caption, string heading)
    {
        float x0 = inspector.X + U(35), x1 = inspector.X + inspector.Width - U(35), y = inspector.Y + U(30);
        var motif = U(102);
        Rule(x0, x1, y - U(4) + motif, UiToken.Divider, 0.8f);
        y += motif + U(12);
        Text(x0, y, caption.ToUpper(CultureInfo.CurrentCulture), GameTextStyle.UiCaption, 16, UiToken.CaptionGold);
        y += LineHeight(GameTextStyle.UiCaption, 16) + U(9);
        y += Paragraph(x0, y, x1 - x0, heading, GameTextStyle.UiWindowTitle, 43, maxLines: 2, lineGap: 1.1f) + U(12);
        return y;
    }

    /// <summary>A gold caption in capitals with the diamond-tipped rule across (<paramref name="x0"/>, <paramref name="x1"/>)
    /// at <paramref name="y"/> and a muted note at its right end (style.css .divider); answers the bottom. At the cursor
    /// instead: <see cref="UiDraw.SectionDivider"/>.</summary>
    public float Divider(float x0, float x1, float y, string caption, string? trailing = null)
    {
        ArgumentNullException.ThrowIfNull(caption);
        y += U(16);
        var cap = caption.ToUpper(CultureInfo.CurrentCulture);
        var cw = Measure(cap, GameTextStyle.UiCaption, 16).Width;
        var ch = LineHeight(GameTextStyle.UiCaption, 16);
        Text(x0, y, cap, GameTextStyle.UiCaption, 16, UiToken.CaptionGold);
        var cy = y + ch / 2;
        var lx = x0 + cw + U(12);
        var rx = x1;
        if (!string.IsNullOrEmpty(trailing))
        {
            var (tw, th) = Measure(trailing, GameTextStyle.UiSecondary, 17);
            Text(x1, cy - th / 2, trailing, GameTextStyle.UiSecondary, 17, UiToken.Muted, TextAlign.Right);
            rx = x1 - tw - U(12);
        }
        if (rx - lx > U(8))
        {
            Rule(lx, rx, cy, UiToken.Divider, 0.6f);
            Diamond(lx + U(2), cy, U(5), TokenColor(UiToken.Trim, 0.8f));
        }
        return y + ch + U(10);
    }

    /// <summary>A key on the left (secondary colour) and a value on the right over a hairline, <paramref name="height"/>
    /// units tall (style.css .pair); both cut with "…" to fit. Answers the bottom. At the cursor instead:
    /// <see cref="UiDraw.ValueRow"/>.</summary>
    public float Pair(float x0, float x1, float y, string key, string value, UiToken valueInk = UiToken.Ink, float height = 42)
    {
        ArgumentNullException.ThrowIfNull(key);
        ArgumentNullException.ThrowIfNull(value);
        var h = U(height);
        var (_, kh) = Measure(key, GameTextStyle.UiControl, 21);
        var (vw, _) = Measure(value, GameTextStyle.UiControl, 21);
        var cy = y + h / 2;
        var keyRoom = Math.Max(U(40), x1 - x0 - vw - U(18));
        Text(x0, cy - kh / 2, Fit(key, GameTextStyle.UiControl, 21, keyRoom), GameTextStyle.UiControl, 21, UiToken.Sub);
        Text(x1, cy - kh / 2, Fit(value, GameTextStyle.UiControl, 21, x1 - x0 - U(60)), GameTextStyle.UiControl, 21, valueInk, TextAlign.Right);
        Rule(x0, x1, y + h - U(1), UiToken.Rule, 0.4f);
        return y + h;
    }

    /// <summary>
    /// The empty state of a list (Kiln's Mods and Commands pages): <paramref name="title"/> in the subsection style, a hint
    /// under it (null: none) and, when <paramref name="action"/> is given, a main button under them ("Clear filters"; Dear
    /// ImGui's id rules apply, "Retry##mylist"). Placed at the list's padding inside <paramref name="area"/>. True on the
    /// frame the button is activated; <see cref="UiDraw.LastWidget"/> is the button after it.
    /// </summary>
    public bool EmptyState(UiRect area, string title, string? hint = null, string? action = null, UiWidgetOptions actionOptions = default)
    {
        ArgumentNullException.ThrowIfNull(title);
        var x = area.X + U(5 + 34);
        var y = area.Y + U(2 + 34);
        var w = area.Width - U(76);
        y += Paragraph(x, y, w, title, GameTextStyle.UiSubsection, 0, UiToken.Ink, lineGap: 1.25f);
        if (!string.IsNullOrEmpty(hint)) y += U(12) + Paragraph(x, y + U(12), w, hint, GameTextStyle.UiBody, 21, UiToken.Sub);
        if (string.IsNullOrEmpty(action)) return false;
        At(x, y + U(24));
        return Draw.ActionButton(action, UiButtonKind.Primary, actionOptions);
    }
}

/// <summary>Whether keyboard or controller navigation shows (the focus outline, the cream focus fill): the rule of Kiln's
/// menu (KilnShell) and of <see cref="UiKit"/>. A controller button or stick or a navigation key shows it; moving the mouse
/// or holding a mouse button hides it; a frame with neither keeps it.</summary>
internal static class NavCue
{
    /// <summary>The next state from this frame's facts.</summary>
    internal static bool Next(bool visible, bool pad, bool keys, bool mouse) => pad || keys || (!mouse && visible);

    /// <summary>A navigation key went down (or repeated) this frame: the arrows, Tab, Enter. Nothing is claimed.</summary>
    internal static bool NavKeys(UiDraw ui) =>
        ui.KeyPressed(UiKey.Up, true) || ui.KeyPressed(UiKey.Down, true) || ui.KeyPressed(UiKey.Left, true) ||
        ui.KeyPressed(UiKey.Right, true) || ui.KeyPressed(UiKey.Tab) || ui.KeyPressed(UiKey.Enter);

    /// <summary>The mouse moved (kiln.ui's live input, or more than 3 pixels since <paramref name="was"/>) or a mouse button is
    /// held this frame.</summary>
    internal static bool PointerMoved(UiDraw ui, in UiWidgetInput input, ref (float X, float Y)? was)
    {
        var mouse = input.Live && input.PointerMoved;
        if (ui.Pointer is { } p)
        {
            if (was is { } w && (MathF.Abs(p.X - w.X) > 3 || MathF.Abs(p.Y - w.Y) > 3)) mouse = true;
            was = (p.X, p.Y);
        }
        return mouse || ui.ButtonHeld(UiMouseButton.Left) || ui.ButtonHeld(UiMouseButton.Right);
    }

    /// <summary>The controller buttons held now, a stick pushed past half way as one more (bit 31): kiln.ui's input snapshot
    /// when it is live (its right stick), else the game's last poll of every controller (either stick). Not 0: a controller
    /// shows navigation. KilnShell reads its B press from these too.</summary>
    internal static uint PadHeld(in UiWidgetInput input)
    {
        if (input.Live) return (uint)input.PadHeld | (input.RightStick.Length() > 0.5f ? 1u << 31 : 0);
        if (!PadInput.Available) return 0;
        uint held = 0;
        for (var i = 0; i < PadInput.Controllers; i++)
        {
            var st = PadInput.Read(i);
            if (!st.Connected) continue;
            held |= (uint)st.Buttons | (st.LeftStick.Length() > 0.5f || st.RightStick.Length() > 0.5f ? 1u << 31 : 0);
        }
        return held;
    }
}
