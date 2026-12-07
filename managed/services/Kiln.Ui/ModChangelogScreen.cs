// SPDX-License-Identifier: MIT
// The "What's new" window (ModChangelog.cs opens it): one Kiln-owned screen in the game's look, 900 x 720 at UI scale 1, that
// lists every mod that updated since the player last looked, each with its icon, its name, "1.1.0 → 1.4.0" and its new
// entries newest first (a caption "1.4.0 · 2026-12-07", then each note as a bullet), a check box "Don't show this mod's updates
// again" and a hairline between mods; "Got it" at the foot (focused first, so a controller's A closes it) beside a line saying
// where to turn the window off for every mod. The body scrolls on the kit's thin rail. Notes are plain text: one leading "- ",
// "* " or "• " an author typed is left off the bullet when drawn (never in the data), line breaks start new lines in the same
// bullet, and nothing else is read as markup. The window takes the mouse and keyboard while open, so the main menu cannot start a
// world under it. Closing it (Got it, the X, Escape, the controller's back) is what counts as reading it (ModChangelogNotice).
// Drawn on the render thread; the layout is the UiKit's (docs/kiln/modding/ui-kit.md "The inspector's body and its buttons").

#pragma warning disable KILNX033 // Kiln's own use of the experimental UiKit and game-look widgets

namespace Kiln;

internal sealed class ModChangelogScreen : IChangelogWindow
{
    private const float ScreenWidth = 900, ScreenHeight = 720;

    private readonly IReadOnlyList<ModChangelogShow> _show;
    private readonly UiScreen _screen;
    private readonly UiKit _kit = new();
    private readonly object _lock = new();
    private readonly Dictionary<string, bool> _boxes = new(StringComparer.Ordinal);

    private ModChangelogScreen(IReadOnlyList<ModChangelogShow> show)
    {
        _show = show;
        var outer = ModContext.CurrentMod;
        ModContext.CurrentMod = null;  // Kiln's own screen, not the mod whose tick happened to start it
        try
        {
            _screen = Ui.Screen(KilnText.T("changelog.title") + "###kiln.changelog", Draw, new UiScreenOptions { Width = ScreenWidth, Height = ScreenHeight });
        }
        finally
        {
            ModContext.CurrentMod = outer;
        }
        _screen.Closed += () => Closed?.Invoke();
    }

    internal static ModChangelogScreen Create(IReadOnlyList<ModChangelogShow> show) => new(show);

    public bool IsOpen => _screen.IsOpen;

    public event Action? Closed;

    public void Open() => _screen.Open();

    public void Close() => _screen.Close();

    public void Dispose() => _screen.Dispose();

    public IReadOnlyDictionary<string, bool> Muted
    {
        get
        {
            lock (_lock) return new Dictionary<string, bool>(_boxes, StringComparer.Ordinal);
        }
    }

    /// <summary>A note as its bullet draws it: one leading "- ", "* " or "• " the author typed is left off (pure: tests); a note that
    /// is nothing but that mark is drawn as typed.</summary>
    internal static string BulletText(string note)
    {
        foreach (var mark in new[] { "- ", "* ", "• " })
            if (note.StartsWith(mark, StringComparison.Ordinal) && note.AsSpan(mark.Length).Trim().Length > 0) return note[mark.Length..].TrimStart();
        return note;
    }

    /// <summary>An entry's caption: "1.4.0 · 2026-12-07", or the version alone when it has no day (pure: tests).</summary>
    internal static string Caption(ModChangelogEntry e) => string.IsNullOrEmpty(e.Date) ? e.Version : e.Version + " · " + e.Date;

    private void Draw(UiDraw ui)
    {
        var k = _kit.Begin(ui);
        var area = k.ContentArea;
        var top = k.BookHead(new UiRect(area.X, area.Y, area.Width, area.Height), KilnText.T("changelog.title"),
            KilnText.Plural("changelog.count", _show.Count));
        float x0 = area.X + k.U(33), x1 = area.X + area.Width - k.U(33);
        var footH = k.U(86);
        var footTop = area.Y + area.Height - footH;

        // the body: every mod that updated, on the kit's scrolling region with its thin rail (14 units right of the text)
        var body = k.BeginBody("##kiln.changelog.body", x0, x1 - k.U(14), top, footTop - k.U(8));
        var y = body.Top;
        for (var i = 0; i < _show.Count; i++)
        {
            if (i > 0)
            {
                y += k.U(4);
                k.Rule(body.X0, body.X1, y, UiToken.Divider, 0.6f);
                y += k.U(20);
            }
            y = DrawMod(ui, k, body, y, _show[i]);
        }
        k.EndBody(y);

        // the foot: Got it, focused first, and where to turn this off
        k.Rule(x0, x1, footTop, UiToken.Divider, 0.6f);
        var label = KilnText.T("changelog.close") + "##kiln.changelog.close";
        var (bw, bh) = k.ButtonSize(label);
        var by = footTop + (footH - bh) / 2;
        if (k.ButtonAt(x1 - bw, by, label, UiButtonKind.Primary, new UiWidgetOptions { DefaultFocus = true })) ui.CloseScreen();
        var where = KilnText.T("changelog.where");
        var room = Math.Max(k.U(40), x1 - bw - k.U(24) - x0);
        var lh = k.LineHeight(GameTextStyle.UiSecondary, 17);
        var one = k.Measure(where, GameTextStyle.UiSecondary, 17).Width <= room;
        k.Paragraph(x0, one ? by + (bh - lh) / 2 : footTop + k.U(12), room, where, GameTextStyle.UiSecondary, 17, UiToken.Muted, maxLines: 3);
    }

    // One mod: its icon, name and "from → to", the new entries, the older ones left out, and its check box. Answers the bottom.
    private float DrawMod(UiDraw ui, UiKit k, UiBody body, float y, ModChangelogShow s)
    {
        var pic = k.U(48);
        k.ModPicture(s.Id, body.X0, y, pic);
        var tx = body.X0 + pic + k.U(16);
        var tw = Math.Max(k.U(40), body.X1 - tx);
        var nameH = k.Paragraph(tx, y, tw, s.Name, GameTextStyle.UiSubsection, 0, UiToken.Ink, maxLines: 2);
        var subTop = y + nameH + k.U(3);
        var subH = k.Paragraph(tx, subTop, tw, KilnText.T("changelog.from_to", ("from", s.From), ("to", s.To)), GameTextStyle.UiSecondary, 18, UiToken.Muted);
        y = Math.Max(y + pic, subTop + subH) + k.U(16);

        foreach (var e in s.Entries)
        {
            k.Text(body.X0, y, k.Fit(Caption(e), GameTextStyle.UiCaption, 16, body.Width), GameTextStyle.UiCaption, 16, UiToken.CaptionGold);
            y += k.LineHeight(GameTextStyle.UiCaption, 16) + k.U(8);
            foreach (var note in e.Notes) y += Bullet(k, body, y, note) + k.U(6);
            y += k.U(10);
        }
        if (s.Older > 0)
            y += k.Paragraph(body.X0, y, body.Width, KilnText.Plural("changelog.more_older", s.Older), GameTextStyle.UiSecondary, 17, UiToken.Muted) + k.U(12);

        k.At(body.X0, y);
        bool on;
        lock (_lock) on = _boxes.TryGetValue(s.Id, out var v) && v;
        if (ui.CheckOption(KilnText.T("changelog.mute") + "##kiln.changelog.mute." + s.Id, ref on))
            lock (_lock) _boxes[s.Id] = on;
        var box = ui.LastWidget;
        return Math.Max(y + k.U(34), box.MaxY) + k.U(12);
    }

    // A note: a bullet and the words hung from it. Answers its height.
    private static float Bullet(UiKit k, UiBody body, float y, string note)
    {
        var indent = k.U(24);
        k.Text(body.X0 + k.U(6), y, "•", GameTextStyle.UiBody, 20, UiToken.CaptionGold);
        return k.Paragraph(body.X0 + indent, y, Math.Max(k.U(40), body.Width - indent), BulletText(note), GameTextStyle.UiBody, 20, UiToken.Ink);
    }
}
