// SPDX-License-Identifier: MIT
// The pad letter board (0.2.0-dev.32.2, the game-look UI's controller lane): text entry with a controller for a search or a
// short text (a server greeting, a name), where no keyboard is at hand. The approved design's board (DESIGN.md "Controller
// and feedback"): the text, 40 keys in 8 columns (A-Z, 0-9, . , ! ?), then Shift, Space, Delete, Clear and the caller's
// main action. A key adds its character at once (the game's textEnter sound), Delete takes the last one (textDelete).
// Controller shortcuts as on the platforms' own keyboards: X / Square deletes, Y / Triangle adds a space, LT switches
// capitals, Start / Options submits, B / Circle cancels. A keyboard can type into the text directly; Enter there submits.
// Experimental (KILNX033) while the redesign lands.
using System.Diagnostics.CodeAnalysis;
using System.Globalization;
using System.Text;

#pragma warning disable KILNX033 // this file defines experimental surface and uses the game-look sounds and keys

namespace Kiln;

/// <summary>What <see cref="UiLetterBoard.Draw"/> saw this frame.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiLetterBoardResult
{
    /// <summary>Nothing happened.</summary>
    None = 0,
    /// <summary>The text changed: a key, Space, Delete, Clear, or typing on a keyboard.</summary>
    Changed = 1,
    /// <summary>The main action: its button, Start / Options, or Enter in the text. <see cref="UiLetterBoard.Text"/> is the
    /// result; close the board.</summary>
    Submitted = 2,
    /// <summary>B / Circle or Escape: close the board and keep the text you had before it opened.</summary>
    Cancelled = 3,
}

/// <summary>Text entry with a controller: the design's letter board for a search or a short text, drawn into the current
/// window (a dialog of your own: open it when a controller player activates your text field, and draw it each frame until
/// <see cref="Draw"/> answers <see cref="UiLetterBoardResult.Submitted"/> or <see cref="UiLetterBoardResult.Cancelled"/>).
/// <code>
/// if (activatedWithPad) { board.Open(search); showBoard = true; }
/// if (showBoard)
///     switch (board.Draw(ui, "Show results"))
///     {
///         case UiLetterBoardResult.Submitted: search = board.Text; showBoard = false; break;
///         case UiLetterBoardResult.Cancelled: showBoard = false; break;
///     }
/// </code>
/// The board keeps its own copy of the text: nothing changes yours until you take <see cref="Text"/>.
/// <para>B / Circle and Escape close the board first, never the window around it (since 0.2.0-dev.32.23): while a board
/// is open (<see cref="IsOpen"/>), <see cref="UiDraw.KeyPressed(UiKey, bool, bool)"/> answers false for
/// <see cref="UiKey.Escape"/> and <see cref="UiKey.GamepadB"/> everywhere else, in the frame the board cancels too, Escape
/// does not close the <see cref="UiScreen"/> it is on, and Kiln's menu takes no Back for that press. The next press is the
/// window's again.</para></summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class UiLetterBoard
{
    private const string Keys = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?";
    private string _text = "";
    private bool _focusFirst = true;

    /// <summary>A board for texts of at most <paramref name="maxBytes"/> UTF-8 bytes (1 to 65536; the design's search takes
    /// 100, its greeting 80).</summary>
    public UiLetterBoard(int maxBytes = 100)
    {
        ArgumentOutOfRangeException.ThrowIfLessThan(maxBytes, 1);
        ArgumentOutOfRangeException.ThrowIfGreaterThan(maxBytes, 1 << 16);
        MaxBytes = maxBytes;
    }

    /// <summary>The board's keys in order, row by row (<see cref="Columns"/> to a row): A to Z, 0 to 9, then . , ! ?.</summary>
    public static string Letters => Keys;

    /// <summary>Keys to a row.</summary>
    public const int Columns = 8;

    /// <summary>The longest text in UTF-8 bytes.</summary>
    public int MaxBytes { get; }

    /// <summary>The text. A longer one is cut to <see cref="MaxBytes"/> at a character's end.</summary>
    public string Text
    {
        get => _text;
        set => _text = Fit(value ?? "", MaxBytes);
    }

    /// <summary>The letter keys type capitals (the default; Shift or LT switches).</summary>
    public bool Capitals { get; set; } = true;

    /// <summary>Starts with <paramref name="text"/>; the next <see cref="Draw"/> puts the focus on the first key.</summary>
    public void Open(string text = "")
    {
        Text = text;
        _focusFirst = true;
        IsOpen = true;
        Interlocked.CompareExchange(ref _escapeFor, null, this);  // an Escape for its last showing is not for this one
    }

    private volatile bool _isOpen;

    /// <summary>The board is showing: <see cref="Open"/> was called or it was drawn, and it has not answered
    /// <see cref="UiLetterBoardResult.Submitted"/> or <see cref="UiLetterBoardResult.Cancelled"/> (or been
    /// <see cref="Close"/>d) since. While it is open and drawn each frame, it has Escape and B (see the class). Since
    /// 0.2.0-dev.32.23.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool IsOpen
    {
        get => _isOpen;
        private set => _isOpen = value;
    }

    /// <summary>Closes the board without an answer (your window closed it another way): Escape and B are the window's
    /// again from the next press. Since 0.2.0-dev.32.23.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void Close()
    {
        IsOpen = false;
        if (ReferenceEquals(_live, this)) Volatile.Write(ref _liveTick, 0);
    }

    // ---- Back: the board's before the window's (0.2.0-dev.32.23) ----
    // The board drawn last (render thread), the overlay frame and the time it was drawn in, and the frame a board took Back in.
    private static UiLetterBoard? _live;
    private static ulong _liveFrame, _backFrame = ulong.MaxValue;
    private static long _liveTick;

    // how long a board not drawn any more still keeps Escape from the window thread (a mod that stopped drawing it unanswered)
    private const long LiveMs = 500;

    /// <summary>A board has this frame's Escape and B (render thread): one open board was drawn in this overlay frame or
    /// the one before, or one cancelled in this frame. <see cref="UiDraw.KeyPressed(UiKey, bool, bool)"/> then answers false
    /// for them to everyone but the board.</summary>
    internal static bool HoldsBack(ulong frame) =>
        _backFrame == frame || (_live is { IsOpen: true } && frame >= _liveFrame && frame - _liveFrame <= 1 && Volatile.Read(ref _liveTick) != 0);

    /// <summary>Escape on the window thread (UiEngine.Key, before it closes the top screen): true when an open board was
    /// drawn in the last half second, so the press is the board's (kiln.ui still hands it to Dear ImGui, where the board
    /// reads it and cancels).</summary>
    internal static bool KeyBack()
    {
        var tick = Volatile.Read(ref _liveTick);
        if (tick == 0 || Volatile.Read(ref _live) is not { IsOpen: true } board || Environment.TickCount64 - tick >= LiveMs) return false;
        Volatile.Write(ref _escapeFor, board);  // also taken by its next Draw, should Dear ImGui not have the press
        return true;
    }

    // the board an Escape on the window thread was for (KeyBack), until its Draw takes it
    private static UiLetterBoard? _escapeFor;

    /// <summary>Forgets every board (tests).</summary>
    internal static void ResetForTests()
    {
        Volatile.Write(ref _live, null);
        Volatile.Write(ref _escapeFor, null);
        Volatile.Write(ref _liveTick, 0);
        (_liveFrame, _backFrame) = (0, ulong.MaxValue);
    }

    /// <summary>One of the board's keys (a letter types in the board's case, see <see cref="Capitals"/>) or a space.
    /// True: the text changed; false: not a key of the board, or no room left.</summary>
    public bool Press(char key)
    {
        // ASCII only: a dotless i or a long s upper-cases to a board letter but is neither one key nor one byte
        if (key != ' ' && (!char.IsAscii(key) || Keys.IndexOf(char.ToUpperInvariant(key)) < 0)) return false;
        if (char.IsAsciiLetter(key)) key = Capitals ? char.ToUpperInvariant(key) : char.ToLowerInvariant(key);
        if (Encoding.UTF8.GetByteCount(_text) + 1 > MaxBytes) return false;
        _text += key;
        return true;
    }

    /// <summary>Takes the last character off (a whole one: an accented letter or an emoji typed on a keyboard too). True:
    /// the text changed.</summary>
    public bool Backspace()
    {
        if (_text.Length == 0) return false;
        var starts = StringInfo.ParseCombiningCharacters(_text);
        _text = _text[..starts[^1]];
        return true;
    }

    /// <summary>Empties the text. True: it had any.</summary>
    public bool Clear()
    {
        if (_text.Length == 0) return false;
        _text = "";
        return true;
    }

    /// <summary>Draws the board into the current window at the cursor: the text, the keys and the actions, with
    /// <paramref name="submitLabel"/> on the main action ("Show results", "Use greeting"). Frame callbacks only.</summary>
    public UiLetterBoardResult Draw(UiDraw ui, string submitLabel)
    {
        ArgumentNullException.ThrowIfNull(ui);
        var result = UiLetterBoardResult.None;
        bool typed = false, deleted = false, toggled = false;
        var frame = ui.FrameNumber;
        IsOpen = true;
        _liveFrame = frame;
        Volatile.Write(ref _live, this);
        Volatile.Write(ref _liveTick, Math.Max(1, Environment.TickCount64));
        UiWidgets.Note(frame, WidgetsNative.Active);  // the Kiln menu's Back waits while the board is up (UiWidgets.HeldBack)
        using var scope = ui.Id("kiln.letterboard");

        // the text: a keyboard types straight into it, and Enter there submits
        var text = _text;
        ui.NextItemWidth(-1);
        if (ui.InputText(FieldLabel, ref text, MaxBytes) && text != _text)
        {
            _text = Fit(text, MaxBytes);
            result = UiLetterBoardResult.Changed;
        }
        var field = ui.LastItem;
        var submitted = (field.Active || field.Focused) && ui.KeyPressed(UiKey.Enter);

        var scale = ui.Scale > 0 ? ui.Scale : 1;
        var gap = 5 * scale;
        var width = MathF.Max(24 * scale, (ui.Cursor.AvailWidth - gap * (Columns - 1)) / Columns);
        for (var i = 0; i < Keys.Length; i++)
        {
            if (i % Columns != 0) ui.SameLine(0, gap);
            if (_focusFirst && i == 0)
            {
                ui.FocusKeyboardHere();
                _focusFirst = false;
            }
            var key = Keys[i];
            var shown = char.IsAsciiLetter(key) && !Capitals ? char.ToLowerInvariant(key) : key;
            if (ui.Button(shown + KeyId + i.ToString(CultureInfo.InvariantCulture), width) && Press(key)) typed = true;
        }

        if (ui.Button(KilnText.T("letterboard.capitals") + "##kiln.letterboard.capitals"))
        {
            Capitals = !Capitals;
            toggled = true;
        }
        ui.SameLine(0, gap);
        if (ui.Button(KilnText.T("letterboard.space") + "##kiln.letterboard.space") && Press(' ')) typed = true;
        ui.SameLine(0, gap);
        if (ui.Button(KilnText.T("letterboard.delete") + "##kiln.letterboard.delete") && Backspace()) deleted = true;
        ui.SameLine(0, gap);
        if (ui.Button(KilnText.T("letterboard.clear") + "##kiln.letterboard.clear") && Clear()) deleted = true;
        ui.SameLine(0, gap);
        if (ui.Button((submitLabel ?? "") + "##kiln.letterboard.submit")) submitted = true;

        // the controller's shortcuts, taken from ImGui's own navigation while the board is drawn
        if (ui.KeyPressed(UiKey.GamepadX, repeat: true, claim: true) && Backspace()) deleted = true;
        if (ui.KeyPressed(UiKey.GamepadY, repeat: true, claim: true) && Press(' ')) typed = true;
        if (ui.KeyPressed(UiKey.GamepadLT, claim: true))
        {
            Capitals = !Capitals;
            toggled = true;
        }
        if (ui.KeyPressed(UiKey.GamepadStart, claim: true)) submitted = true;
        var cancelled = ui.BoardKeyPressed(UiKey.GamepadB, claim: true) | ui.BoardKeyPressed(UiKey.Escape, claim: false) |
                        ReferenceEquals(Interlocked.CompareExchange(ref _escapeFor, null, this), this);

        if (typed) UiGameLook.PlaySound(UiSound.TextEnter);
        if (deleted) UiGameLook.PlaySound(UiSound.TextDelete);
        if (toggled) UiGameLook.PlaySound(UiSound.Toggle);
        if (typed || deleted) result = UiLetterBoardResult.Changed;
        if (submitted) result = UiLetterBoardResult.Submitted;
        if (cancelled) result = UiLetterBoardResult.Cancelled;  // never a submit the player tried to back out of
        if (cancelled)
        {
            _backFrame = frame;  // this press is the board's: nobody else sees it this frame
            UiWidgets.Note(frame, WidgetsNative.Cancelled);
        }
        if (result is UiLetterBoardResult.Submitted or UiLetterBoardResult.Cancelled) Close();
        return result;
    }

    internal const string FieldLabel = "##kiln.letterboard.text";
    internal const string KeyId = "##kiln.letterboard.key";

    /// <summary><paramref name="s"/> cut to at most <paramref name="maxBytes"/> UTF-8 bytes at a character's end.</summary>
    internal static string Fit(string s, int maxBytes)
    {
        if (Encoding.UTF8.GetByteCount(s) <= maxBytes) return s;
        var starts = StringInfo.ParseCombiningCharacters(s);
        int end = 0, bytes = 0;  // one pass: a character's bytes added to the ones before it (never the prefix again)
        for (var i = 0; i < starts.Length; i++)
        {
            var next = i + 1 < starts.Length ? starts[i + 1] : s.Length;
            bytes += Encoding.UTF8.GetByteCount(s.AsSpan(starts[i], next - starts[i]));
            if (bytes > maxBytes) break;
            end = next;
        }
        return s[..end];
    }
}

public sealed unsafe partial class UiDraw
{
    /// <summary><see cref="KeyPressed(UiKey, bool, bool)"/> for the letter board itself: Escape and B while it holds them.</summary>
    internal bool BoardKeyPressed(UiKey key, bool claim)
    {
        var t = T3;
        return t != null && t->KeyPressed((uint)key, claim ? 2u : 0u) != 0;
    }
}
