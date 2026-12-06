// SPDX-License-Identifier: MIT
// Issue #44 phase 1b: a passive suggestion list over Enshrouded's original
// chat edit. Only value snapshots cross from the native UI thread to this
// overlay render thread; EditSetText always happens on the native UI thread.
using System.Text;

namespace Kiln;

// Pure rules shared with the regression tests. An already completed command
// should not display a self-suggestion, whether typed, recalled from history
// or accepted through Tab.
internal static class ChatCompletionDisplayRules
{
    internal static bool AlreadyComplete(string text, string prefix, string[] suggestions) =>
        suggestions.Any(choice => string.Equals(prefix + choice, text, StringComparison.OrdinalIgnoreCase));

    // First Tab selects the first result; subsequent Tab/Down or Shift+Tab/Up
    // cycle while the candidate list stays active. Count is bounded by the
    // completion protocol, so modulo is safe after the explicit guard.
    internal static int Next(int count, int selected, bool active, bool backwards)
    {
        if (count <= 0) return -1;
        if (!active) return backwards ? count - 1 : 0;
        return (selected + count + (backwards ? -1 : 1)) % count;
    }

    // Layout of the native-chat popups (completion, history search), in pixels at the look's scale. The popups push
    // their own window padding and item spacing (these constants), so a look's large or zero WindowPadding/ItemSpacing
    // never breaks the math; text heights are measured at the popup's font sizes, so a theme's text scale is included.
    // Before 32.12 the rows child ignored its own padding and the gaps between rows (one match was cut in half under a
    // scrollbar) and the window ignored the look's padding.
    internal const int MaxVisible = 10;
    internal const float PadX = 12f, PadY = 10f, Gap = 4f, RowsPadX = 8f, RowsPadY = 4f, MinRowHeight = 40f;

    // A candidate row: 40 px, or the measured text and a small margin when a look's text is larger.
    internal static float RowHeight(float scale, float textHeight) =>
        MathF.Ceiling(MathF.Max(MinRowHeight * scale, textHeight + 8f * scale));

    // Header text lines over the rows, with the item spacing between them.
    internal static float HeaderHeight(float scale, float lineHeight, int lines)
    {
        lines = Math.Max(1, lines);
        return lines * lineHeight + (lines - 1) * Gap * scale;
    }

    // The rows child: up to ten rows, the gaps between them and the child's own padding above and below; one pixel of
    // slack absorbs ImGui's rounding so no scrollbar appears for ten or fewer rows. More matches scroll.
    internal static float RowsHeight(float scale, float rowHeight, int visible)
    {
        var n = Math.Clamp(visible, 1, MaxVisible);
        return MathF.Ceiling(n * rowHeight + (n - 1) * Gap * scale + 2f * RowsPadY * scale) + 1f;
    }

    // The window: its padding above and below, the header, the gap and the rows child.
    internal static float PopupHeight(float scale, float headerHeight, float rowsHeight) =>
        MathF.Ceiling(2f * PadY * scale + headerHeight + Gap * scale + rowsHeight);

    internal static (float X, float Y, float Width, float Height) PopupRect(
        UiDraw ui, float fieldX, float fieldY, float fieldWidth, float fieldHeight, float height) =>
        PopupRect(ui.Width, ui.Height, ui.Scale, fieldX, fieldY, fieldWidth, fieldHeight, height);

    // Native-chat overlays all use the same field rect and edge clamping.
    internal static (float X, float Y, float Width, float Height) PopupRect(
        float screenWidth, float screenHeight, float scale, float fieldX, float fieldY, float fieldWidth, float fieldHeight,
        float height)
    {
        var width = MathF.Min(MathF.Max(fieldWidth, 320 * scale), MathF.Min(620 * scale, screenWidth - 8));
        var x = Math.Clamp(fieldX, 4, Math.Max(4, screenWidth - width - 4));
        // Prefer above, then below. If neither side fits (large UI scale/small display), use the larger side and
        // shrink the rows child with the popup, rather than letting the list leave the screen or cover the editor.
        var available = Math.Max(1, screenHeight - 8);
        var above = Math.Clamp(fieldY - 5 - 4, 0, available);
        var below = Math.Clamp(screenHeight - 4 - (fieldY + fieldHeight + 5), 0, available);
        var useAbove = height <= above || (height > below && above >= below);
        height = Math.Min(height, Math.Max(1, useAbove ? above : below));
        var y = useAbove ? fieldY - height - 5 : fieldY + fieldHeight + 5;
        return (x, Math.Clamp(y, 4, Math.Max(4, screenHeight - height - 4)), width, height);
    }
}

// The measured font metrics and the rows child the native-chat popups share.
internal static class ChatPopupMetrics
{
    internal const float HintFont = 20f, RowFont = 26f;

    // The hint and a candidate row's text height in the look's font at the popup's sizes (a theme's text scale
    // included); the nominal scaled size when kiln.ui cannot measure.
    internal static (float Hint, float Row) Measure(UiDraw ui, string hint)
    {
        float h, r;
        using (ui.FontSize(HintFont)) h = ui.MeasureText(hint.Length == 0 ? "Ag" : hint).Height;
        using (ui.FontSize(RowFont)) r = ui.MeasureText("Ag").Height;
        return (h > 0 ? h : HintFont * ui.Scale, r > 0 ? r : RowFont * ui.Scale);
    }

    // The rows child with the popup's own padding (Padding: the same whether or not the look draws a child border),
    // so RowsHeight's padding is the one ImGui uses. Call EndChild always.
    internal static bool BeginRows(UiDraw ui, string id, float height)
    {
        using var pad = ui.PushVar(UiStyleVar.WindowPadding,
            ChatCompletionDisplayRules.RowsPadX * ui.Scale, ChatCompletionDisplayRules.RowsPadY * ui.Scale);
        return ui.BeginChild(id, 0, height, UiChildFlags.Border | UiChildFlags.Padding);
    }
}

internal static unsafe class ChatCompletionPanel
{
    internal delegate bool ReplaceEditor(in UiNative.ChatCompletion input, string expected, string replacement);
    internal static ReplaceEditor Replace = UiNative.ChatReplace;

    internal static bool TryUse(in UiNative.ChatCompletion input, string text, long now, bool searching = false)
    {
        if (input.Focused == 0 || input.Width <= 0 || input.Height <= 0) return false;
        // A focused draft consumes the action even when its cursor is in the middle of the line.
        if (CommandBrowser.Pending.Take(now, true, true, searching, text) is not { } prepared) return false;
        Reset();
        if (ValidCursor(text, input.Cursor)) Replace(input, text, prepared);
        return true;
    }

    private const int MaxVisible = ChatCompletionDisplayRules.MaxVisible;
    private const long DebounceMs = 90;
    private static string _line = "";
    private static string _requestText = "", _prefix = "";
    private static string? _expectedEdit;
    private static string[] _suggestions = [];
    private static string[]? _drawnSuggestions;
    private static int _drawnSelected = -1;
    private static (float Row, float Child) _drawnLayout;
    private static uint _requestId;
    private static int _selected;
    private static long _changedAt, _lastAttempt;
    private static bool _active, _dismissed, _askedForLine;
    private static uint _field;
    private static int _hoveredRow = -1;  // the match the pointer was over last frame (its usage hint shows)

    /// <summary>The usage hint of a match (#44 leftovers): the usage line and description from the server's command list
    /// (<see cref="ChatCompletionHint"/>); tests replace it.</summary>
    internal static Func<string, (string Usage, string Description)?> HintFor =
        static line => ChatCompletionHint.For(CommandBrowser.Model.Reply, line);

    /// <summary>Which match's hint shows: the one pointed at, else the chosen one while Tab cycles, else the first.</summary>
    internal static int HintIndex(int count, int hovered, bool active, int selected) =>
        count <= 0 ? -1 : hovered >= 0 && hovered < count ? hovered : active && selected >= 0 && selected < count ? selected : 0;

    private static void Reset() => Clear(true);

    // native: hand kiln.ui's Tab/arrow keys back (not while a chat line's choices list holds them)
    private static void Clear(bool native)
    {
        _line = _requestText = _prefix = "";
        _expectedEdit = null;
        _suggestions = [];
        _drawnSuggestions = null;
        _drawnSelected = -1;
        _requestId = 0;
        _selected = 0;
        _active = _dismissed = _askedForLine = false;
        _field = 0;
        _hoveredRow = -1;
        if (native) UiNative.ChatCandidates(false, false);
    }

    private static void Changed(string text, uint field, long now)
    {
        _line = text;
        _field = field;
        _requestText = _prefix = "";
        _expectedEdit = null;
        _requestId = 0;
        _suggestions = [];
        _selected = 0;
        _active = _dismissed = _askedForLine = false;
        _changedAt = now;
        UiNative.ChatCandidates(false, false);
    }

    private static bool ValidCursor(string text, uint cursor)
    {
        uint count = 0;
        foreach (var rune in text.EnumerateRunes()) count++;
        return cursor == count;
    }

    private static bool TryPrefix(ChatCompletionReply reply, out string prefix)
    {
        prefix = "";
        if (!ChatCompletionRules.Matches(reply, reply.Id, reply.Text)) return false;
        var bytes = Encoding.UTF8.GetBytes(reply.Text);
        var n = (int)reply.Start;
        if (n > bytes.Length || (n < bytes.Length && n > 0 && (bytes[n] & 0xC0) == 0x80))
            return false;
        prefix = Encoding.UTF8.GetString(bytes, 0, n);
        return true;
    }

    private static bool Accept(in UiNative.ChatCompletion input, string text, int index, bool keyboard)
    {
        if (index < 0 || index >= _suggestions.Length) return false;
        var replacement = _prefix + _suggestions[index];
        if (Encoding.UTF8.GetByteCount(replacement) > 256 || replacement == text) return false;
        if (!Replace(input, text, replacement)) return false;
        _expectedEdit = replacement;
        _selected = index;
        // An unambiguous result or a mouse click finishes completion. With
        // several keyboard candidates keep the list active, retaining its
        // *original prefix* for subsequent Tab/Up/Down cycling.
        _active = keyboard && _suggestions.Length > 1;
        _dismissed = !_active;
        if (_dismissed) UiNative.ChatCandidates(false, false);
        return true;
    }

    internal static void Draw(UiDraw ui)
    {
        // A chat line's open choices list (ChatActionPopup, 0.2.0-dev.32.13) has the field's keys and reads their actions
        // from the field's snapshot itself: completion stands aside (reading the snapshot would take the list's key) and
        // leaves kiln.ui's key state to the list.
        // The chat log panel (ChatLogPanel, #44 S4.2) has the field's keys while it is open: completion stands aside too.
        if (ChatActionPopup.IsOpen || ChatLogPanel.IsOpen)
        {
            if (_line.Length != 0 || _suggestions.Length != 0) Clear(false);
            return;
        }
        // Ctrl+R takes exclusive ownership of chat query keys; no stale
        // server replies or Tab list may re-arm while search is open, or
        // until the user edits an accepted history result.
        if (UiNative.ChatSearchInput() is { } searching &&
            (searching.Active != 0 || searching.Suppressed != 0)) {
            if (_line.Length != 0 || _suggestions.Length != 0) Reset();
            return;
        }
        // A completely unsupported ABI or a closed/nonfocused game chat
        // leaves the original native chat and PR #63 history untouched.
        var result = UiNative.ChatInput();
        if (result is not { } input)
        {
            if (_line.Length != 0 || _suggestions.Length != 0) Reset();
            return;
        }

        var text = UiNative.ChatText(input);
        if (TryUse(input, text, Environment.TickCount64)) return;
        if (text.Length < 2 || text[0] != '/' || !ValidCursor(text, input.Cursor) ||
            input.Width <= 0 || input.Height <= 0)
        {
            Reset();
            return;
        }

        var now = Environment.TickCount64;
        if (_field != input.Field || text != _line)
        {
            if (_field == input.Field && _expectedEdit == text)
            {
                _line = text;
                _expectedEdit = null;
                // We generated this edit, so retain the candidates only for
                // multi-match keyboard cycling. A complete command recalled
                // by history takes the Changed path below, not this path.
                if (!_active || _dismissed)
                {
                    _suggestions = [];
                    _dismissed = true;
                    UiNative.ChatCandidates(false, false);
                }
            }
            else Changed(text, input.Field, now);
        }

        ChatCompletionNetwork.Start();
        if (!_active && !_askedForLine && _suggestions.Length == 0 && _requestId == 0 &&
            now - _changedAt >= DebounceMs && now - _lastAttempt >= DebounceMs &&
            ChatCompletionRules.RequestText(text))
        {
            _lastAttempt = now;
            _requestId = ChatCompletionNetwork.Ask(text);
            if (_requestId != 0)
            {
                _requestText = text;
                _askedForLine = true; // no repeated identical requests without an edit
            }
        }

        if (ChatCompletionNetwork.TakeReply(out var reply) &&
            _requestId != 0 &&
            ChatCompletionRules.Matches(reply, _requestId, _requestText) &&
            reply.Text == _line &&
            TryPrefix(reply, out var prefix))
        {
            _prefix = prefix;
            _suggestions = ChatCompletionDisplayRules.AlreadyComplete(text, prefix, reply.Suggestions)
                ? [] : reply.Suggestions;
            _selected = 0;
            _requestId = 0;
            _active = false;
        }

        // These actions were captured from the game's input before reaching
        // this render frame. No key is acted on without live suggestions.
        if (input.Action == 7)
        {
            _active = false;
            _dismissed = true;
        }
        else if (_suggestions.Length > 0 && !_dismissed)
        {
            switch (input.Action)
            {
                case 3: // Tab: accept first, then cycle to next match
                case 4: // Shift+Tab: reverse (unless Steam captures it)
                case 5: // Up: previous match when list is active
                case 6: // Down: next match when list is active
                    if (_expectedEdit == null && (input.Action is 3 or 4 || _active))
                    {
                        var backwards = input.Action is 4 or 5;
                        var next = ChatCompletionDisplayRules.Next(
                            _suggestions.Length, _selected, _active, backwards);
                        if (next >= 0) Accept(input, text, next, keyboard: true);
                    }
                    break;
            }
        }

        UiNative.ChatCandidates(_suggestions.Length > 0 && !_dismissed, _active && !_dismissed, input.Field, input.Revision);
        if (_suggestions.Length == 0 || _dismissed) return;

        // Use the player's current Kiln look, including game-style themes.
        // NoFocusOnAppearing | NoNavInputs | NoNavFocus leaves the game's chat
        // widget in control of keyboard typing and Enter/Escape.
        // Explicitly sized anchored popup; AlwaysAutoResize (1<<6) fought
        // SetNextWindowSize and clipped its first row at the top of chat.
        const uint flags = ImGuiFlags.NoTitleBar | ImGuiFlags.NoResize | ImGuiFlags.NoMove | ImGuiFlags.NoScrollbar |
                           ImGuiFlags.NoSavedSettings | ImGuiFlags.NoFocusOnAppearing | ImGuiFlags.NoNav;
        var count = Math.Min(MaxVisible, _suggestions.Length);
        var hovered = false;
        var hoveredRow = -1;
        // the usage hint under the list: the chosen (or pointed at, else first) match's command, its usage and description
        var tipAt = HintIndex(_suggestions.Length, _hoveredRow, _active, _selected);
        var tip = tipAt >= 0 ? HintFor(_prefix + _suggestions[tipAt]) : null;
        var tipLines = tip is { } shown ? (shown.Description.Length > 0 ? 2 : 1) : 0;
        ui.PushStyleRaw(UiStyle.Player);  // first: the sizes below are at the look's scale, as its text (Ui.Scale is the look's)
        try
        {
            var s = ui.Scale;
            // The controller's buttons when it was used last (lane chat-pad: RB completes, B closes).
            var hint = ChatPadHints.Completion(UiWidgets.Input);
            var (hintHeight, rowText) = ChatPopupMetrics.Measure(ui, hint);
            var rowHeight = ChatCompletionDisplayRules.RowHeight(s, rowText);
            var rowsHeight = ChatCompletionDisplayRules.RowsHeight(s, rowHeight, count);
            var height = ChatCompletionDisplayRules.PopupHeight(
                s, ChatCompletionDisplayRules.HeaderHeight(s, hintHeight, 1), rowsHeight);
            if (tipLines > 0) height += MathF.Ceiling(ChatCompletionDisplayRules.Gap * s + ChatCompletionDisplayRules.HeaderHeight(s, hintHeight, tipLines));
            var (x, y, width, popupHeight) = ChatCompletionDisplayRules.PopupRect(
                ui, input.X, input.Y, input.Width, input.Height, height);
            rowsHeight = Math.Max(4f, rowsHeight - (height - popupHeight));
            // The popup's own padding and spacing: the rows math above holds for every look (the player look's large
            // WindowPadding inset the list ~40 px and pushed the only match under a scrollbar).
            using var pad = ui.PushVar(UiStyleVar.WindowPadding, ChatCompletionDisplayRules.PadX * s, ChatCompletionDisplayRules.PadY * s);
            using var gap = ui.PushVar(UiStyleVar.ItemSpacing, 8f * s, ChatCompletionDisplayRules.Gap * s);
            ui.NextWindowPos(x, y, 1);
            ui.NextWindowSize(width, popupHeight, 1);
            var visible = ui.BeginWindowNoClose(KilnText.T("chat.completion.title") + "###kiln.chat.complete", flags);
            try
            {
                if (!visible) return;
                // Use the same game font through Kiln's v3 font-size API.
                // Keep the hint fully legible and candidates comparable to
                // the original native chat edit, instead of tiny defaults.
                using (ui.FontSize(ChatPopupMetrics.HintFont))
                    ui.Text(hint);

                // Show at most ten rows, with enough height for the larger
                // game font; additional candidates remain scrollable.
                var rowsVisible = ChatPopupMetrics.BeginRows(ui, "##kiln.chat.completion.rows", rowsHeight);
                try
                {
                    if (!rowsVisible) return;
                    // Scroll only when the selection/reply changes, not every frame: mouse-wheel scrolling stays free.
                    var layout = (rowHeight, rowsHeight);
                    var scrollSelection = _drawnSuggestions != _suggestions || _drawnSelected != _selected ||
                                          _drawnLayout != layout;
                    using (ui.FontSize(ChatPopupMetrics.RowFont))
                    {
                        for (var i = 0; i < _suggestions.Length; ++i)
                        {
                            if (ui.Selectable(_suggestions[i] + "##chat-candidate-" + i,
                                              _active && i == _selected, 0, rowHeight))
                            {
                                _active = true;
                                Accept(input, text, i, keyboard: false);
                            }
                            if (scrollSelection && i == _selected) ui.ScrollHere();
                            if (ui.ItemHovered) (hovered, hoveredRow) = (true, i);
                        }
                    }
                    _drawnSuggestions = _suggestions;
                    _drawnSelected = _selected;
                    _drawnLayout = layout;
                }
                finally { ui.EndChild(); }
                if (tip is { } t)
                {
                    var room = Math.Max(1f, width - 2f * ChatCompletionDisplayRules.PadX * s);
                    using (ui.FontSize(ChatPopupMetrics.HintFont))
                    {
                        float Measure(string m) => ui.MeasureText(m).Width;
                        ui.Text(TextFit.Ellipsize(t.Usage, room, Measure));
                        if (t.Description.Length > 0) ui.TextDisabled(TextFit.Ellipsize(t.Description, room, Measure));
                    }
                }
            }
            finally { ui.EndWindow(); }
        }
        finally { _hoveredRow = hoveredRow; UiNative.ChatHover(hovered); ui.PopStyleRaw(); }
    }
}
