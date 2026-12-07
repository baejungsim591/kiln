// SPDX-License-Identifier: MIT
// The "What's new" window (ModChangelog.cs opens it): one Kiln-owned screen in the game's look, 900 x 720 at UI scale 1, whose
// title bar says "What's new" (with the X) and whose head is the count ("2 mods updated"), that
// lists every mod that updated since the player last looked, each with its icon, its name, "1.1.0 → 1.4.0" and its new
// entries newest first (a caption "1.4.0 · 2026-12-07", then each note as a bullet), a check box "Don't show this mod's updates
// again" and a hairline between mods; "Got it" at the foot (focused first, so a controller's A closes it) beside a line saying
// where to turn the window off for every mod. The body scrolls on the kit's thin rail. Notes are plain text: one leading "- ",
// "* " or "• " an author typed is left off the bullet when drawn (never in the data), line breaks start new lines in the same
// bullet, and nothing else is read as markup. The window takes the mouse and keyboard while open, so the main menu cannot start a
// world under it. Closing it (Got it, the X, Escape, the controller's back) is what counts as reading it (ModChangelogNotice).
// Drawn on the render thread; the layout is the UiKit's (docs/kiln/modding/ui-kit.md "The inspector's body and its buttons").
// Its texts are made once (the window's words when it is made, an entry's caption and bullets at its first frame), and its kit
// keeps every paragraph it wraps, so no frame makes or wraps them again.

#pragma warning disable KILNX033 // Kiln's own use of the experimental UiKit and game-look widgets

using System.Runtime.CompilerServices;

namespace Kiln;

internal sealed class ModChangelogScreen : IChangelogWindow
{
    private const float ScreenWidth = 900, ScreenHeight = 720;

    private readonly IReadOnlyList<ModChangelogShow> _show;
    private readonly UiScreen _screen;
    private readonly UiKit _kit;
    private readonly object _lock = new();
    private readonly Dictionary<string, bool> _boxes = new(StringComparer.Ordinal);
    // the window's words, made once: the count, Got it, where to turn it off, and each mod's "from → to", older versions and box
    private readonly string _count, _close, _where;
    private readonly string[] _fromTo, _older, _mute;

    private ModChangelogScreen(IReadOnlyList<ModChangelogShow> show)
    {
        _show = show;
        _kit = new UiKit { WrapsKept = WrapsFor(show) };
        _count = KilnText.Plural("changelog.count", show.Count);
        _close = KilnText.T("changelog.close") + "##kiln.changelog.close";
        _where = KilnText.T("changelog.where");
        _fromTo = [.. show.Select(s => KilnText.T("changelog.from_to", ("from", s.From), ("to", s.To)))];
        _older = [.. show.Select(s => s.Older > 0 ? KilnText.Plural("changelog.more_older", s.Older) : "")];
        _mute = [.. show.Select(s => KilnText.T("changelog.mute") + "##kiln.changelog.mute." + s.Id)];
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

    private static readonly string[] Marks = ["- ", "* ", "• "];

    /// <summary>A note as its bullet draws it: one leading "- ", "* " or "• " the author typed is left off (pure: tests); a note that
    /// is nothing but that mark is drawn as typed. A Windows line break (CR LF, or a lone CR) is one line break.</summary>
    internal static string BulletText(string note)
    {
        if (note.Contains('\r')) note = note.Replace("\r\n", "\n").Replace('\r', '\n');
        foreach (var mark in Marks)
            if (note.StartsWith(mark, StringComparison.Ordinal) && note.AsSpan(mark.Length).Trim().Length > 0) return note[mark.Length..].TrimStart();
        return note;
    }

    /// <summary>An entry's caption: "1.4.0 · 2026-12-07", or the version alone when it has no day (pure: tests).</summary>
    internal static string Caption(ModChangelogEntry e) => string.IsNullOrEmpty(e.Date) ? e.Version : e.Version + " · " + e.Date;

    /// <summary>An entry as the window and the Mods page draw it: its caption and each note's bullet text.</summary>
    internal sealed record DrawnEntry(string Caption, string[] Bullets);

    private static readonly ConditionalWeakTable<ModChangelogEntry, DrawnEntry> DrawnEntries = new();

    /// <summary>The entry as it is drawn, made once per entry (both draw every frame; nothing is made again for that).</summary>
    internal static DrawnEntry Drawn(ModChangelogEntry e) =>
        DrawnEntries.GetValue(e, static x => new DrawnEntry(Caption(x), [.. x.Notes.Select(BulletText)]));

    /// <summary>How many paragraphs the window's kit keeps: every one a frame wraps (each mod's name, "from → to", notes and older
    /// versions' line, and the foot's line), twice over for a resize, so its cache never starts over in the middle of a frame
    /// (pure: tests).</summary>
    internal static int WrapsFor(IReadOnlyList<ModChangelogShow> show)
    {
        var n = 1;
        foreach (var s in show)
        {
            n += 3;
            foreach (var e in s.Entries) n += e.Notes.Count;
        }
        return Math.Max(512, 2 * n);
    }

    private void Draw(UiDraw ui)
    {
        var k = _kit.Begin(ui);
        var area = k.ContentArea;
        float x0 = area.X + k.U(33), x1 = area.X + area.Width - k.U(33);
        // the title is the frame's own ("What's new" in its title bar, beside the X): under it the count alone, in the book head's
        // warm counter caption (a BookHead here said the title a second time, in capitals)
        var countY = area.Y + k.U(12);
        k.Text(x0, countY, _count, GameTextStyle.UiSecondary, 19, UiToken.CaptionGold);
        var top = countY + k.LineHeight(GameTextStyle.UiSecondary, 19) + k.U(14);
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
            y = DrawMod(ui, k, body, y, i);
        }
        k.EndBody(y);

        // the foot: Got it, focused first, and where to turn this off
        k.Rule(x0, x1, footTop, UiToken.Divider, 0.6f);
        var (bw, bh) = k.ButtonSize(_close);
        var by = footTop + (footH - bh) / 2;
        if (k.ButtonAt(x1 - bw, by, _close, UiButtonKind.Primary, new UiWidgetOptions { DefaultFocus = true })) ui.CloseScreen();
        var where = _where;
        var room = Math.Max(k.U(40), x1 - bw - k.U(24) - x0);
        var lh = k.LineHeight(GameTextStyle.UiSecondary, 17);
        var one = k.Measure(where, GameTextStyle.UiSecondary, 17).Width <= room;
        k.Paragraph(x0, one ? by + (bh - lh) / 2 : footTop + k.U(12), room, where, GameTextStyle.UiSecondary, 17, UiToken.Muted, maxLines: 3);
    }

    // One mod: its icon, name and "from → to", the new entries, the older ones left out, and its check box. Answers the bottom.
    private float DrawMod(UiDraw ui, UiKit k, UiBody body, float y, int i)
    {
        var s = _show[i];
        var pic = k.U(48);
        k.ModPicture(s.Id, body.X0, y, pic);
        var tx = body.X0 + pic + k.U(16);
        var tw = Math.Max(k.U(40), body.X1 - tx);
        var nameH = k.Paragraph(tx, y, tw, s.Name, GameTextStyle.UiSubsection, 0, UiToken.Ink, maxLines: 2);
        var subTop = y + nameH + k.U(3);
        var subH = k.Paragraph(tx, subTop, tw, _fromTo[i], GameTextStyle.UiSecondary, 18, UiToken.Muted);
        y = Math.Max(y + pic, subTop + subH) + k.U(16);

        for (var e = 0; e < s.Entries.Count; e++)
        {
            var drawn = Drawn(s.Entries[e]);
            k.Text(body.X0, y, k.Fit(drawn.Caption, GameTextStyle.UiCaption, 16, body.Width), GameTextStyle.UiCaption, 16, UiToken.CaptionGold);
            y += k.LineHeight(GameTextStyle.UiCaption, 16) + k.U(8);
            foreach (var bullet in drawn.Bullets) y += Bullet(k, body, y, bullet) + k.U(6);
            y += k.U(10);
        }
        if (s.Older > 0)
            y += k.Paragraph(body.X0, y, body.Width, _older[i], GameTextStyle.UiSecondary, 17, UiToken.Muted) + k.U(12);

        k.At(body.X0, y);
        bool on;
        lock (_lock) on = _boxes.TryGetValue(s.Id, out var v) && v;
        if (ui.CheckOption(_mute[i], ref on))
            lock (_lock) _boxes[s.Id] = on;
        var box = ui.LastWidget;
        return Math.Max(y + k.U(34), box.MaxY) + k.U(12);
    }

    // A note (its bullet text, Drawn): a bullet and the words hung from it. Answers its height.
    private static float Bullet(UiKit k, UiBody body, float y, string text)
    {
        var indent = k.U(24);
        k.Text(body.X0 + k.U(6), y, "•", GameTextStyle.UiBody, 20, UiToken.CaptionGold);
        return k.Paragraph(body.X0 + indent, y, Math.Max(k.U(40), body.Width - indent), text, GameTextStyle.UiBody, 20, UiToken.Ink);
    }
}
