// SPDX-License-Identifier: MIT
// GitHub #44 phase 4, slice S4.2 (lane chat-scrollback, owner go 12-06; out/chat-design/DESIGN.md 5): the chat log panel, the
// scrollback of the game's chat. It opens while the game's chat field has typing focus (the HUD chat or the Social tab's)
// on a Kiln key binding, kiln.chat.log (default PageUp; the Keys page rebinds it to any key or a controller button), sits
// on the field (its left edge, at least its width, rising over the game's own log, up to 60% of the screen) and pages
// through kiln.ui's chat log (ChatLogNative: the last 200-10000 lines of this game's process, memory only):
//  - typing goes to its search (case-insensitive, over the line as shown, the newest match selected first), never to the
//    field behind it, whose draft stays as it was;
//  - filters: All, Players (lines players spoke), Server and mods (everything else: notices, Kiln's and mods' lines),
//    Mine (the player's own lines); Tab / Shift+Tab or a click on a chip;
//  - Up/Down choose a line, PageUp/PageDown page, the wheel scrolls; Enter puts the chosen line's text in the field (and
//    closes the panel), Ctrl+C copies the line as shown, Esc clears the search, then closes the panel (a second Esc closes
//    the chat as ever), the binding again closes it unless it is one of these keys (the default PageUp then pages
//    further back); Clear empties the log;
//  - a Kiln rich line is drawn from its RichLine (ChatLinesCodec) with its exact colours, bold, underline and strike, each
//    word with its own hover text and its own click action (ChatLineActions.Activate: the same rules as a click in the
//    game's chat), while the line's actions are still kept for this server link.
// The keys come from kiln.ui's chat key router (native/services/ui/chat_keys.h, Log* actions on a queue of their own,
// chat_completion ops 6-9: the binding, the panel's keys and the field's snapshot, closing, putting a line in the field).
// Client only: no protocol, works the same on vanilla, EMF and Kiln servers and offline. No chat text is logged or saved.
#pragma warning disable KILNX033 // UiWidgetInput / StyledText tokens: Kiln's own experimental surface
using System.Globalization;
using System.Text;

namespace Kiln;

/// <summary>The panel's filter chips.</summary>
internal enum ChatLogFilter
{
    All = 0,
    Players = 1,
    ServerAndMods = 2,
    Mine = 3,
}

/// <summary>A log line as the panel shows it: <see cref="Plain"/> the line as shown (what search and Ctrl+C use),
/// <see cref="Message"/> what Enter puts in the field (a player's line without the speaker), <see cref="Rich"/> its
/// decoded RichLine (null: none or not decodable), <see cref="Actions"/> the RichLine's click actions (wire order),
/// <see cref="Session"/> the count of server or world changes before it.</summary>
internal sealed class ChatLogEntry
{
    private ChatLogEntry(ChatLogRecord record, string plain, string message, ChatRichLine? rich, ClickAction[] actions, int session)
    {
        Record = record;
        Plain = plain;
        Message = message;
        Rich = rich;
        Actions = actions;
        Session = session;
    }

    internal ChatLogRecord Record { get; }
    internal string Plain { get; }
    internal string Message { get; }
    internal ChatRichLine? Rich { get; }
    internal ClickAction[] Actions { get; }
    internal int Session { get; }
    internal bool Separator => Record.Separator;

    internal static ChatLogEntry Of(ChatLogRecord r, int session)
    {
        if (r.Separator) return new ChatLogEntry(r, "", "", null, [], session);
        ChatRichLine? rich = null;
        ClickAction[] actions = [];
        if (r.Rich.Length > 0)
        {
            try { rich = ChatLinesCodec.Read(r.Rich, out actions); }
            catch (Exception e) when (e is NetFormatException or ArgumentException or FormatException) { actions = []; }
        }
        string plain, message;
        if (rich is not null) plain = message = ChatLogRules.OneLine(rich.Root.Plain);
        else if (r.HasDrawn) plain = message = ChatLogRules.OneLine(r.Drawn);
        else if (r.Spoken && r.HasName)
        {
            message = ChatLogRules.OneLine(r.Text);
            plain = ChatLogRules.OneLine(r.Name) + ChatLogRules.NameGap(r.Type) + message;
        }
        else plain = message = ChatLogRules.OneLine(r.Text);
        return new ChatLogEntry(r, plain, message, rich, actions, session);
    }
}

/// <summary>Pure rules of the panel (Kiln.Ui.Tests).</summary>
internal static class ChatLogRules
{
    /// <summary>The field takes at most this many UTF-8 bytes (kiln.ui's edit ops).</summary>
    internal const int FieldBytes = 256;

    /// <summary>A line's text on one line: control characters (line breaks, tabs) become spaces.</summary>
    internal static string OneLine(string s)
    {
        if (s.All(c => !char.IsControl(c))) return s;
        var b = new StringBuilder(s.Length);
        foreach (var c in s) b.Append(char.IsControl(c) ? ' ' : c);
        return b.ToString();
    }

    /// <summary>Between a speaker's name and the text: "Name: text" for a said line (type 0), "Name text" for an emote,
    /// a death or a ping.</summary>
    internal static string NameGap(byte type) => type == 0 ? ": " : " ";

    /// <summary>What Enter puts in the field: the text on one line, cut at <see cref="FieldBytes"/> UTF-8 bytes on a
    /// character's boundary, trailing spaces dropped; empty: nothing to put.</summary>
    internal static string FieldText(string message)
    {
        var s = OneLine(message).TrimEnd();
        if (Encoding.UTF8.GetByteCount(s) <= FieldBytes) return s;
        var n = 0;
        var e = StringInfo.GetTextElementEnumerator(s);
        var end = 0;
        while (e.MoveNext())
        {
            var part = (string)e.Current;
            var bytes = Encoding.UTF8.GetByteCount(part);
            if (n + bytes > FieldBytes) break;
            n += bytes;
            end = e.ElementIndex + part.Length;
        }
        return s[..end].TrimEnd();
    }

    /// <summary>Does <paramref name="e"/> pass <paramref name="filter"/> (a separator passes every filter).</summary>
    internal static bool Passes(ChatLogEntry e, ChatLogFilter filter) => e.Separator || filter switch
    {
        ChatLogFilter.Players => e.Record.Spoken,
        ChatLogFilter.ServerAndMods => !e.Record.Spoken,
        ChatLogFilter.Mine => e.Record.IsOwn,
        _ => true,
    };

    /// <summary>Does <paramref name="e"/> match the search <paramref name="query"/> (case-insensitive, over the line as shown;
    /// an empty query matches all, separators never match a query).</summary>
    internal static bool Matches(ChatLogEntry e, string query) =>
        query.Length == 0 || (!e.Separator && e.Plain.Contains(query, StringComparison.OrdinalIgnoreCase));
}

/// <summary>The panel's model: the log's lines, the search, the filter and the chosen line (Kiln.Ui.Tests drives it over
/// fake pages). Render thread.</summary>
internal sealed class ChatLogView
{
    internal const int MaxQueryChars = 128;

    private readonly List<ChatLogEntry> _entries = [];
    private readonly List<int> _shown = [];
    private int _sessions;

    /// <summary>The log's generation the lines came from (it moves when the log is cleared).</summary>
    internal uint Generation { get; private set; }
    /// <summary>The sequence number of the next line to read.</summary>
    internal uint Next { get; private set; }
    internal string Query { get; private set; } = "";
    internal ChatLogFilter Filter { get; private set; }
    /// <summary>The chosen line: an index into the shown lines, -1 for none.</summary>
    internal int Selected { get; private set; } = -1;
    /// <summary>Lines one page moves (the view sets it from what fits).</summary>
    internal int PageRows { get; set; } = 10;
    /// <summary>The current server link's session (lines of an earlier one keep no clickable actions).</summary>
    internal int CurrentSession => _sessions;
    internal int ShownCount => _shown.Count;
    internal ChatLogEntry ShownAt(int i) => _entries[_shown[i]];
    internal IEnumerable<ChatLogEntry> Shown => _shown.Select(i => _entries[i]);
    internal int Lines => _entries.Count(e => !e.Separator);
    internal int MatchCount => _shown.Count(i => !_entries[i].Separator);
    internal ChatLogEntry? SelectedEntry => Selected >= 0 && Selected < _shown.Count ? _entries[_shown[Selected]] : null;
    internal bool Searching => Query.Length > 0;

    /// <summary>Every line of <paramref name="page"/> (the whole log); the newest line chosen. <paramref name="fresh"/>: the
    /// search and the filter start over too (the panel opened).</summary>
    internal void Load(ChatLogPage page, bool fresh = false)
    {
        _entries.Clear();
        _sessions = 0;
        Generation = page.Generation;
        Next = NextAfter(page, 0);
        if (fresh)
        {
            Query = "";
            Filter = ChatLogFilter.All;
        }
        foreach (var r in page.Records) Add(r);
        Refilter(newest: true);
    }

    // where reading goes on: after the last line read (a page holds as many lines as its buffer does), else the log's next
    private static uint NextAfter(ChatLogPage page, uint next) =>
        page.Records.Count > 0 ? Math.Max(next, page.Records[^1].Seq + 1) : Math.Max(next, page.Next);

    /// <summary>The lines read from <see cref="Next"/> on: added; lines the log no longer keeps dropped. A chosen newest line
    /// follows the new ones. False: the log was cleared since (another generation): load it again.</summary>
    internal bool Append(ChatLogPage page)
    {
        if (page.Generation != Generation) return false;
        var newest = Selected >= 0 && Selected == LastSelectable();
        var kept = SelectedEntry?.Record.Seq;
        _entries.RemoveAll(e => e.Record.Seq < page.First);
        foreach (var r in page.Records)
            if (r.Seq >= Next) Add(r);
        Next = NextAfter(page, Next);
        Refilter(newest || kept is null, kept);
        return true;
    }

    private void Add(ChatLogRecord r)
    {
        if (r.Separator && _entries.Count > 0) _sessions++;
        _entries.Add(ChatLogEntry.Of(r, _sessions));
    }

    internal void Type(string text)
    {
        if (text.Length == 0 || Query.Length + text.Length > MaxQueryChars) return;
        Query += ChatLogRules.OneLine(text);
        Refilter(newest: true);
    }

    internal void Backspace()
    {
        if (Query.Length == 0) return;
        var elements = StringInfo.ParseCombiningCharacters(Query);
        Query = Query[..elements[^1]];
        Refilter(newest: true);
    }

    /// <summary>Esc: an open search clears (false); without one the panel closes (true).</summary>
    internal bool Back()
    {
        if (Query.Length == 0) return true;
        var kept = SelectedEntry?.Record.Seq;
        Query = "";
        Refilter(kept is null, kept);
        return false;
    }

    internal void CycleFilter(int by)
    {
        const int count = 4;
        SetFilter((ChatLogFilter)((((int)Filter + by) % count + count) % count));
    }

    internal void SetFilter(ChatLogFilter filter)
    {
        if (filter == Filter) return;
        var kept = SelectedEntry?.Record.Seq;
        Filter = filter;
        Refilter(kept is null, kept);
    }

    /// <summary>Up (-1, older) or Down (+1, newer) by <paramref name="by"/> lines, over separators, held at the ends.</summary>
    internal void Move(int by)
    {
        if (_shown.Count == 0) return;
        if (Selected < 0)
        {
            Selected = LastSelectable();
            return;
        }
        var step = Math.Sign(by);
        var at = Selected;
        for (var left = Math.Abs(by); left > 0; left--)
        {
            var next = at + step;
            while (next >= 0 && next < _shown.Count && _entries[_shown[next]].Separator) next += step;
            if (next < 0 || next >= _shown.Count) break;
            at = next;
        }
        Selected = at;
    }

    /// <summary>PageUp (-1) or PageDown (+1): a page less one line, so the line at the edge stays in sight.</summary>
    internal void Page(int direction) => Move(direction * Math.Max(1, PageRows - 1));

    /// <summary>A click on shown line <paramref name="index"/> (a separator is never chosen).</summary>
    internal void Select(int index)
    {
        if (index >= 0 && index < _shown.Count && !_entries[_shown[index]].Separator) Selected = index;
    }

    private int LastSelectable()
    {
        for (var i = _shown.Count - 1; i >= 0; i--)
            if (!_entries[_shown[i]].Separator) return i;
        return -1;
    }

    private void Refilter(bool newest, uint? keep = null)
    {
        _shown.Clear();
        for (var i = 0; i < _entries.Count; i++)
        {
            var e = _entries[i];
            if (ChatLogRules.Passes(e, Filter) && ChatLogRules.Matches(e, Query)) _shown.Add(i);
        }
        Selected = -1;
        if (!newest && keep is { } seq)
            for (var i = 0; i < _shown.Count; i++)
                if (_entries[_shown[i]].Record.Seq == seq && !_entries[_shown[i]].Separator)
                {
                    Selected = i;
                    break;
                }
        if (Selected < 0) Selected = LastSelectable();
    }
}

/// <summary>A piece of a line with one look: its text, colour (RGB, -1: the line's default), style, click action (an
/// index into the line's actions, -1: none) and hover text (null: none).</summary>
internal readonly record struct ChatLogRun(string Text, int Rgb, bool Bold, bool Italic, bool Underline, bool Strike, int Action, string? Hover);

/// <summary>A piece placed in a line: <see cref="X"/>, <see cref="Line"/> (0 the first) and its width.</summary>
internal readonly record struct ChatLogPiece(ChatLogRun Run, string Text, float X, int Line, float Width);

/// <summary>A rich line's pieces (exact colours, styles, per-piece click and hover) and their placing; pure.</summary>
internal static class ChatLogRuns
{
    /// <summary>The pieces of <paramref name="root"/> in reading order, each with the style, click and hover it has or takes
    /// from its parents (a child's own wins). <paramref name="actions"/> is the line's action list (ChatLinesCodec's), the
    /// index a click names; <paramref name="keyLabel"/> shows a key binding's id as the reader's key.</summary>
    internal static List<ChatLogRun> Of(ChatText root, IReadOnlyList<ClickAction> actions, Func<string, string> keyLabel)
    {
        var runs = new List<ChatLogRun>();
        Walk(root, default, null, null, actions, keyLabel, runs);
        return runs;
    }

    private static void Walk(ChatText t, ChatTextStyle parent, ClickAction? click, ChatText? hover, IReadOnlyList<ClickAction> actions,
                             Func<string, string> keyLabel, List<ChatLogRun> runs)
    {
        var s = t.Style;
        var style = new ChatTextStyle(s.Color.IsInherit ? parent.Color : s.Color, s.Bold || parent.Bold, s.Italic || parent.Italic,
                                      s.Underline || parent.Underline, s.Strikethrough || parent.Strikethrough);
        click = t.Click ?? click;
        hover = t.Hover ?? hover;
        var text = t.Kind switch
        {
            TextKind.Key => "[" + keyLabel(t.Content) + "]",
            TextKind.Image => "",
            _ => t.Content,
        };
        if (text.Length > 0)
        {
            var index = -1;
            if (click is not null)
                for (var i = 0; i < actions.Count; i++)
                    if (ReferenceEquals(actions[i], click)) { index = i; break; }
            runs.Add(new ChatLogRun(ChatLogRules.OneLine(text), style.Color.Rgb, style.Bold, style.Italic, style.Underline,
                                    style.Strikethrough, index, hover is null ? null : ChatLogRules.OneLine(hover.Plain)));
        }
        foreach (var c in t.Children) Walk(c, style, click, hover, actions, keyLabel, runs);
    }

    /// <summary>Places <paramref name="runs"/> word by word in lines <paramref name="maxWidth"/> wide (<paramref name="width"/>
    /// measures a text). Wrapping: a word that does not fit starts a new line (a word wider than a line is cut). Not wrapping:
    /// one line, the piece that reaches the edge cut with "...". <paramref name="lines"/>: the lines used.</summary>
    internal static List<ChatLogPiece> Place(IReadOnlyList<ChatLogRun> runs, Func<string, float> width, float maxWidth, bool wrap,
                                             out int lines)
    {
        var pieces = new List<ChatLogPiece>();
        var x = 0f;
        var line = 0;
        foreach (var run in runs)
            foreach (var word in Words(run.Text))
            {
                var w = width(word);
                if (x + w <= maxWidth || (wrap && x == 0 && w <= maxWidth))
                {
                    pieces.Add(new ChatLogPiece(run, word, x, line, w));
                    x += w;
                    continue;
                }
                if (wrap)
                {
                    var trimmed = word.TrimEnd();
                    var tw = width(trimmed);
                    if (x + tw <= maxWidth)
                    {
                        pieces.Add(new ChatLogPiece(run, trimmed, x, line, tw));
                        x = maxWidth;
                        continue;
                    }
                    if (x > 0)
                    {
                        line++;
                        x = 0;
                    }
                    if (w <= maxWidth)
                    {
                        pieces.Add(new ChatLogPiece(run, word, 0, line, w));
                        x = w;
                        continue;
                    }
                    var cut = Cut(word, width, maxWidth, "");
                    pieces.Add(new ChatLogPiece(run, cut, 0, line, width(cut)));
                    x = maxWidth;
                    continue;
                }
                var end = Cut(word, width, maxWidth - x, "...");
                if (end.Length > 0) pieces.Add(new ChatLogPiece(run, end, x, line, width(end)));
                lines = 1;
                return pieces;
            }
        lines = line + 1;
        return pieces;
    }

    // the words of a text, each with the spaces after it
    internal static IEnumerable<string> Words(string text)
    {
        var start = 0;
        for (var i = 0; i < text.Length; i++)
        {
            if (text[i] != ' ') continue;
            while (i + 1 < text.Length && text[i + 1] == ' ') i++;
            yield return text[start..(i + 1)];
            start = i + 1;
        }
        if (start < text.Length) yield return text[start..];
    }

    // the longest start of `word` that fits in `room` with `tail` after it (whole text elements)
    private static string Cut(string word, Func<string, float> width, float room, string tail)
    {
        var ends = new List<int>();
        var e = StringInfo.GetTextElementEnumerator(word);
        while (e.MoveNext()) ends.Add(e.ElementIndex + ((string)e.Current).Length);
        int lo = 0, hi = ends.Count;  // how many elements fit
        while (lo < hi)
        {
            var mid = (lo + hi + 1) / 2;
            if (width(word[..ends[mid - 1]] + tail) <= room) lo = mid;
            else hi = mid - 1;
        }
        return lo == 0 ? (width(tail) <= room ? tail : "") : word[..ends[lo - 1]] + tail;
    }
}

/// <summary>The panel's key binding: kiln.chat.log, default PageUp, rebindable on the Keys page and in keybinds.json.</summary>
internal static class ChatLogKey
{
    internal const string Id = "kiln.chat.log";
    internal const string Default = "PageUp";

    /// <summary>Kiln's own binding (UiEngine's start). It does nothing in play: kiln.ui's chat key router takes it only while
    /// the chat field has typing focus, so the game keeps the key everywhere else (it never consumes it).</summary>
    internal static KeyBinding Register()
    {
        var b = KeyBindings.Find(Id) ?? KeyBindings.Register(Id, Default, null, KilnText.T("chat.log.key"));
        b.Consume = false;
        KilnText.Changed += () => b.Description = KilnText.T("chat.log.key");  // the Keys page in Kiln's language
        return b;
    }

    /// <summary>The binding's code and modifiers as kiln.ui's router takes them (chat_keys.h Router::log_key): a key's code
    /// (a punctuation key's place, else its virtual key) or a pad code, with its modifiers; (0, 0) for none, and for the mouse
    /// (the chat field gets no mouse buttons, the wheel scrolls the panel).</summary>
    internal static (uint Code, uint Mods) Code(KeyChord chord) =>
        chord.IsNone || MouseKeys.IsWheel(chord.VirtualKey) || MouseKeys.IsButton(chord.VirtualKey) ? (0u, 0u) : (chord.VirtualKey, (uint)chord.Mods);

    /// <summary>A chord the binding cannot take (KeyBindings.Rebind and the Keys page refuse it): the mouse.</summary>
    internal static bool Refused(KeyChord chord) => MouseKeys.IsWheel(chord.VirtualKey) || MouseKeys.IsButton(chord.VirtualKey);
}

/// <summary>The panel: kiln.ui's keys for it, the model, and its drawing (UiEngine's frame, before the other chat panels).
/// Render thread.</summary>
internal static class ChatLogPanel
{
    // chat_keys.h Action: the panel's queue
    internal const uint LogOpen = 16, LogClose = 17, LogOlder = 18, LogNewer = 19, LogPageOlder = 20, LogPageNewer = 21,
                        LogAccept = 22, LogBack = 23, LogCopy = 24, LogFilterNext = 25, LogFilterPrevious = 26,
                        LogBackspace = 27, LogCharacter = 28;
    private const long RefreshMs = 250, KeyRetryMs = 2000, AvailableRetryMs = 5000, CopiedMs = 1500;
    private const long Never = long.MinValue / 4;  // a time long past (no overflow when subtracted from now)
    private static readonly ChatLogFilter[] Filters = [ChatLogFilter.All, ChatLogFilter.Players, ChatLogFilter.ServerAndMods, ChatLogFilter.Mine];
    private const float RowFont = 24f, HeadFont = 20f, Pad = 10f, Gap = 6f;

    internal static readonly ChatLogView View = new();
    private static bool _open;
    private static uint _linkGeneration;
    private static (uint Code, uint Mods)? _sentKey;
    private static long _keyTriedAt = Never, _availableAt = Never, _refreshedAt, _copiedAt = Never;
    private static bool _available;
    private static int _drawnSelected = -1;
    private static uint _drawnGeneration;
    private static readonly Dictionary<(uint Seq, bool Wrap), (List<ChatLogPiece> Pieces, int Lines)> Layouts = [];
    private static (float Width, float Scale) _layoutKey;

    // ---- seams (tests replace them) ----
    internal static Func<long> Now = static () => Environment.TickCount64;
    internal static Func<ChatLogPage?> ReadAll = static () => ChatLogNative.ReadAll();
    internal static Func<uint, ChatLogPage?> ReadFrom = ChatLogNative.Read;
    internal static Func<bool> ClearLog = ChatLogNative.Clear;
    internal static Func<bool> LogAvailable = ChatLogNative.Available;
    internal static Func<string, bool> CopyText = ClipboardText.Set;
    internal static Func<UiNative.ChatCompletion, string, bool> PutText = static (field, text) =>
        UiNative.ChatPut(field, UiNative.ChatText(field), text);
    internal static Func<bool> CloseKeys = UiNative.ChatLogClose;
    internal static Func<uint, uint, bool> SendKey = UiNative.ChatLogKey;
    internal static Func<UiNative.ChatCompletion?> ReadKeys = UiNative.ChatLogRead;
    internal static Func<KeyChord?> BoundKey = static () => KeyBindings.Find(ChatLogKey.Id) is { Enabled: true } b ? b.Key : null;
    internal static Func<(bool On, int Lines)?> HistoryState = ChatHistoryNative.State;
    internal static Func<bool> ClearHistory = ChatHistoryNative.Clear;

    // #44 leftovers (0.2.0-dev.32.24): "Clear Up/Down history" beside Clear, shown while the chat history is on; it asks first
    // (the question takes the chips' row: Forget / Keep; Esc or B keeps)
    private const long HistoryStateMs = 1000;
    private static bool _historyOn, _askHistory;
    private static long _historyReadAt = Never, _historyClearedAt = Never;

    /// <summary>The panel asks whether to forget the chat history (its question shows in the chips' row).</summary>
    internal static bool AskingHistory => _askHistory;

    /// <summary>The chat history was just cleared (the header says so for a moment).</summary>
    internal static bool HistoryClearedLately => Now() - _historyClearedAt < CopiedMs;

    /// <summary>The chat history is on (kiln.json ui.chatHistory): the panel offers to clear it. Read at most once a second.</summary>
    internal static bool HistoryOn
    {
        get
        {
            var now = Now();
            if (now - _historyReadAt >= HistoryStateMs)
            {
                _historyReadAt = now;
                _historyOn = HistoryState() is { On: true };
            }
            return _historyOn;
        }
    }

    /// <summary>"Clear Up/Down history" was clicked: the question shows (only while the history is on).</summary>
    internal static void AskClearHistory()
    {
        if (IsOpen && HistoryOn) _askHistory = true;
    }

    /// <summary>The question's answer: true forgets every line of the chat history (not the chat log), false keeps it.</summary>
    internal static void AnswerClearHistory(bool forget)
    {
        if (!_askHistory) return;
        _askHistory = false;
        if (forget && ClearHistory()) _historyClearedAt = Now();
    }

    /// <summary>Open: the panel has the field's keys (the completion list and the line overlay stand aside).</summary>
    internal static bool IsOpen => Volatile.Read(ref _open);

    /// <summary>The panel was just put up: copied a line (the header says so for a moment).</summary>
    internal static bool CopiedLately => Now() - _copiedAt < CopiedMs;

    /// <summary>kiln.ui's keys for the panel this frame: the binding handed over, every queued action handled. Returns the
    /// field's snapshot (Focused 0: no field has typing focus), or null without kiln.ui's chat keys.</summary>
    internal static UiNative.ChatCompletion? Frame()
    {
        if (IsOpen && _linkGeneration != ChatLineActions.Generation) Close(tellNative: true);
        SyncKey();
        UiNative.ChatCompletion? last = null;
        for (var i = 0; i < 64; i++)
        {
            if (ReadKeys() is not { } io)
            {
                if (IsOpen) Close(tellNative: false);
                return null;
            }
            last = io;
            if (io.Action == 0) break;
            Handle(io.Action, io.Suggestions, io);
        }
        if (last is not { } field) return null;
        if (field.ListOpen == 0 && IsOpen) Close(tellNative: false);  // kiln.ui closed it: the chat lost focus, an IME
        else if (field.ListOpen != 0 && !IsOpen) Open();             // opened, its event dropped (a full queue)
        if (IsOpen && Now() - _refreshedAt >= RefreshMs) Refresh();
        return field;
    }

    /// <summary>One action of kiln.ui's router for the panel (chat_keys.h Log*), with the field's snapshot.</summary>
    internal static void Handle(uint action, uint character, in UiNative.ChatCompletion field)
    {
        if (action == LogOpen)
        {
            Open();
            return;
        }
        if (action == LogClose)
        {
            Close(tellNative: false);
            return;
        }
        if (!IsOpen) return;
        switch (action)
        {
            case LogOlder: View.Move(-1); break;
            case LogNewer: View.Move(1); break;
            case LogPageOlder: View.Page(-1); break;
            case LogPageNewer: View.Page(1); break;
            case LogFilterNext: View.CycleFilter(1); break;
            case LogFilterPrevious: View.CycleFilter(-1); break;
            case LogBackspace: View.Backspace(); break;
            case LogCharacter:
                // UTF-16 units (a pair's halves come one by one and join in the query) or a whole code point (WM_UNICHAR)
                if (character is >= 0x20 and <= 0x10FFFF and not 0x7F)
                    View.Type(character > 0xFFFF ? char.ConvertFromUtf32((int)character) : ((char)character).ToString());
                break;
            case LogCopy:
                if (View.SelectedEntry is { } copied && copied.Plain.Length > 0 && CopyText(copied.Plain)) _copiedAt = Now();
                break;
            case LogBack:
                if (_askHistory) AnswerClearHistory(false);  // Esc / B answers the question first: keep
                else if (View.Back()) Close(tellNative: true);
                break;
            case LogAccept:
                if (!_askHistory) Accept(field);  // never a line into the field while the question is up
                break;
        }
    }

    // Enter: the chosen line's text into the field (replacing the draft), and the panel closes either way.
    private static void Accept(in UiNative.ChatCompletion field)
    {
        var text = View.SelectedEntry is { } e ? ChatLogRules.FieldText(e.Message) : "";
        if (text.Length > 0 && field.Focused != 0) PutText(field, text);
        Close(tellNative: true);
    }

    internal static void Open()
    {
        _linkGeneration = ChatLineActions.Generation;
        if (ReadAll() is not { } page)
        {
            CloseKeys();  // no chat log (off, or lost): the field keeps its keys
            Volatile.Write(ref _open, false);
            return;
        }
        View.Load(page, fresh: true);
        Layouts.Clear();
        _refreshedAt = Now();
        _drawnSelected = -1;
        _askHistory = false;
        _historyReadAt = Never;  // the history's switch as it is now
        ChatActionPopup.Close();  // a line's list from the game's chat: the panel covers that chat now
        Volatile.Write(ref _open, true);
    }

    internal static void Close(bool tellNative)
    {
        if (tellNative) CloseKeys();
        Volatile.Write(ref _open, false);
        _askHistory = false;
        Layouts.Clear();
        _drawnSelected = -1;
    }

    private static void Refresh()
    {
        _refreshedAt = Now();
        for (var i = 0; i < 16; i++)
        {
            var next = View.Next;
            if (ReadFrom(next) is not { } page)
            {
                Close(tellNative: true);  // the log went away
                return;
            }
            if (!View.Append(page))
            {
                if (ReadAll() is { } all) View.Load(all);  // cleared since: from the start
                Layouts.Clear();
                return;
            }
            if (View.Next == next || View.Next >= page.Next) return;  // caught up
        }
    }

    // The binding to kiln.ui: on a change, and again after a refusal (no Tab completion in this game: no field snapshot).
    private static void SyncKey()
    {
        var now = Now();
        if (!_available && now - _availableAt >= AvailableRetryMs)
        {
            _availableAt = now;
            _available = LogAvailable();
        }
        var key = _available && BoundKey() is { } k ? ChatLogKey.Code(k) : (0u, 0u);
        if (_sentKey == key || now - _keyTriedAt < KeyRetryMs && _sentKey is null) return;
        _keyTriedAt = now;
        _sentKey = SendKey(key.Item1, key.Item2) ? key : null;
    }

    internal static void ResetForTests()
    {
        Volatile.Write(ref _open, false);
        _sentKey = null;
        _keyTriedAt = _availableAt = _copiedAt = _historyReadAt = _historyClearedAt = Never;
        _historyOn = _askHistory = false;
        HistoryState = ChatHistoryNative.State;
        ClearHistory = ChatHistoryNative.Clear;
        _refreshedAt = 0;
        _available = false;
        _drawnSelected = -1;
        Layouts.Clear();
        View.Load(new ChatLogPage(0, 0, 0, 0, []), fresh: true);
        View.PageRows = 10;
        Now = static () => Environment.TickCount64;
        ReadAll = static () => ChatLogNative.ReadAll();
        ReadFrom = ChatLogNative.Read;
        ClearLog = ChatLogNative.Clear;
        LogAvailable = ChatLogNative.Available;
        CopyText = ClipboardText.Set;
        PutText = static (field, text) => UiNative.ChatPut(field, UiNative.ChatText(field), text);
        CloseKeys = UiNative.ChatLogClose;
        SendKey = UiNative.ChatLogKey;
        ReadKeys = UiNative.ChatLogRead;
        BoundKey = static () => KeyBindings.Find(ChatLogKey.Id) is { Enabled: true } b ? b.Key : null;
    }

    /// <summary>The Clear button: the log emptied, the panel shows what comes next.</summary>
    internal static void ClearAll()
    {
        if (!ClearLog()) return;
        if (ReadAll() is { } page) View.Load(page);
        Layouts.Clear();
    }

    // ---- drawing ----

    /// <summary>UiEngine's frame: the panel's keys, then the panel over the focused chat field while it is open.</summary>
    internal static void Draw(UiDraw ui)
    {
        var field = Frame();
        if (!IsOpen || field is not { Focused: not 0 } f || !(f.Width > 0) || !(f.Height > 0)) return;
        Render(ui, f);
    }

    private static Color Ink(UiToken token, uint fallback) => ChatChoiceLook.Or(UiGameLook.Tokens[token], fallback);

    private static void Render(UiDraw ui, UiNative.ChatCompletion field)
    {
        const uint flags = ImGuiFlags.NoTitleBar | ImGuiFlags.NoResize | ImGuiFlags.NoMove | ImGuiFlags.NoScrollbar |
                           ImGuiFlags.NoScrollWithMouse | ImGuiFlags.NoSavedSettings | ImGuiFlags.NoFocusOnAppearing |
                           ImGuiFlags.NoBringToFrontOnFocus | ImGuiFlags.NoNav;
        var hovered = false;
        ChatLogFilter? chip = null;
        var clear = false;
        var askHistory = false;
        bool? historyAnswer = null;
        ui.PushStyleRaw(UiStyle.Player);  // first: the sizes below are at the look's scale
        try
        {
            var s = ui.Scale > 0 ? ui.Scale : 1f;
            var hair = MathF.Max(1f, MathF.Round(s));
            var (x, y, width, height) = PanelRect(ui.Width, ui.Height, field.X, field.Y, field.Width, s);
            if (height < 120f * s) return;
            if (ui.Pointer is { } p && p.X >= x && p.Y >= y && p.X < x + width && p.Y < y + height) hovered = true;
            using var pad = ui.PushVar(UiStyleVar.WindowPadding, 0, 0);
            using var gap = ui.PushVar(UiStyleVar.ItemSpacing, 0, 0);
            using var border = ui.PushVar(UiStyleVar.WindowBorderSize, 0);
            using var c1 = ui.PushColor(UiColorSlot.Header, ChatChoiceLook.Clear);
            using var c2 = ui.PushColor(UiColorSlot.HeaderHovered, ChatChoiceLook.Clear);
            using var c3 = ui.PushColor(UiColorSlot.HeaderActive, ChatChoiceLook.Clear);
            ui.NextWindowPos(x, y, 1);
            ui.NextWindowSize(width, height, 1);
            var visible = ui.BeginWindowNoClose("###kiln.chat.log", flags);
            try
            {
                if (!visible) return;
                ui.DrawRect(UiLayer.Window, x, y, x + width, y + height, Ink(UiToken.PanelDark, 0x161a24ffu).WithAlpha(238));
                ui.DrawRect(UiLayer.Window, x, y, x + width, y + height, Ink(UiToken.FieldEdge, 0x636575ffu), 0, hair);
                var inner = width - 2 * Pad * s;
                var top = y + Pad * s;
                // header: title and count, the search
                float lineH;
                using (ui.FontSize(HeadFont))
                {
                    lineH = MathF.Max(ui.MeasureText("Ag", 0, 0).Height, HeadFont * s * 0.8f);
                    var title = KilnText.T("chat.log.title");
                    ui.DrawText(UiLayer.Window, x + Pad * s, top, title, Ink(UiToken.CaptionGold, 0xd9bc8affu));
                    var count = HistoryClearedLately ? KilnText.T("chat.log.history.cleared")
                        : CopiedLately ? KilnText.T("chat.log.copied")
                        : View.Searching ? KilnText.Plural("chat.log.matches", View.MatchCount)
                        : KilnText.Plural("chat.log.lines", View.Lines);
                    var cw = ui.MeasureText(count, 0, 0).Width;
                    ui.DrawText(UiLayer.Window, x + width - Pad * s - cw, top, count, Ink(UiToken.Muted, 0xa8b2c2ffu));
                    top += lineH + Gap * s;
                    // the search: what was typed, with a caret; a hint while empty
                    var fieldH = lineH + 8f * s;
                    ui.DrawRect(UiLayer.Window, x + Pad * s, top, x + Pad * s + inner, top + fieldH, Ink(UiToken.Field, 0x202431ffu));
                    ui.DrawRect(UiLayer.Window, x + Pad * s, top, x + Pad * s + inner, top + fieldH, Ink(UiToken.FieldEdge, 0x636575ffu), 0, hair);
                    var label = KilnText.T("chat.log.search") + ": ";
                    var lw = ui.MeasureText(label, 0, 0).Width;
                    ui.DrawText(UiLayer.Window, x + Pad * s + 6f * s, top + 4f * s, label, Ink(UiToken.Muted, 0xa8b2c2ffu));
                    var qx = x + Pad * s + 6f * s + lw;
                    if (View.Query.Length == 0)
                        ui.DrawText(UiLayer.Window, qx, top + 4f * s, KilnText.T("chat.log.search_hint"), Ink(UiToken.Muted, 0xa8b2c2ffu).WithAlpha(150));
                    else
                    {
                        ui.DrawText(UiLayer.Window, qx, top + 4f * s, View.Query, Ink(UiToken.Ink, 0xfffbecffu));
                        qx += ui.MeasureText(View.Query, 0, 0).Width;
                    }
                    if ((Now() / 530) % 2 == 0)
                        ui.DrawRect(UiLayer.Window, qx + 1, top + 5f * s, qx + 1 + hair, top + fieldH - 5f * s, Ink(UiToken.Ink, 0xfffbecffu));
                    top += fieldH + Gap * s;
                    // the filter chips, and Clear at the right (with Clear Up/Down history before it); or the history's question
                    var cx = x + Pad * s;
                    var chipH = lineH + 8f * s;
                    ui.SetCursor(Pad * s, top - y);
                    if (_askHistory) historyAnswer = HistoryQuestion(ui, x, y, width, top, chipH, s);
                    foreach (var f in _askHistory ? Array.Empty<ChatLogFilter>() : Filters)
                    {
                        var text = FilterText(f);
                        var tw = ui.MeasureText(text, 0, 0).Width + 16f * s;
                        if (ui.Selectable("##kiln.chat.log.chip." + (int)f, false, tw, chipH)) chip = f;
                        var over = ui.ItemHovered;
                        var on = View.Filter == f;
                        ui.DrawRect(UiLayer.Window, cx, top, cx + tw, top + chipH,
                            on ? Ink(UiToken.Selected, 0x424454ffu) : over ? Ink(UiToken.Hover, 0x393e50ffu) : Ink(UiToken.Field, 0x202431ffu), 3f * s);
                        if (on) ui.DrawRect(UiLayer.Window, cx, top + chipH - 2f * s, cx + tw, top + chipH, Ink(UiToken.SelectedBar, 0xcfb481ffu));
                        ui.DrawText(UiLayer.Window, cx + 8f * s, top + 4f * s, text, on ? Ink(UiToken.CaptionGold, 0xd9bc8affu) : Ink(UiToken.Ink, 0xfffbecffu));
                        cx += tw + Gap * s;
                        ui.SetCursor(cx - x, top - y);
                    }
                    var clearText = KilnText.T("chat.log.clear");
                    var clw = ui.MeasureText(clearText, 0, 0).Width + 16f * s;
                    var clx = x + width - Pad * s - clw;
                    if (!_askHistory && HistoryOn)
                    {
                        var hText = KilnText.T("chat.log.history.clear");
                        var hw = ui.MeasureText(hText, 0, 0).Width + 16f * s;
                        var hx = clx - Gap * s - hw;
                        if (hx > cx)
                        {
                            ui.SetCursor(hx - x, top - y);
                            if (ui.Selectable("##kiln.chat.log.history.clear", false, hw, chipH)) askHistory = true;
                            var over = ui.ItemHovered;
                            ui.DrawRect(UiLayer.Window, hx, top, hx + hw, top + chipH, over ? Ink(UiToken.Hover, 0x393e50ffu) : Ink(UiToken.Field, 0x202431ffu), 3f * s);
                            ui.DrawText(UiLayer.Window, hx + 8f * s, top + 4f * s, hText, Ink(UiToken.Bad, 0xe0786cffu));
                        }
                    }
                    if (!_askHistory && clx > cx)
                    {
                        ui.SetCursor(clx - x, top - y);
                        if (ui.Selectable("##kiln.chat.log.clear", false, clw, chipH)) clear = true;
                        var over = ui.ItemHovered;
                        ui.DrawRect(UiLayer.Window, clx, top, clx + clw, top + chipH, over ? Ink(UiToken.Hover, 0x393e50ffu) : Ink(UiToken.Field, 0x202431ffu), 3f * s);
                        ui.DrawText(UiLayer.Window, clx + 8f * s, top + 4f * s, clearText, Ink(UiToken.Bad, 0xe0786cffu));
                    }
                    top += chipH + Gap * s;
                }
                // footer: the keys
                var hint = ChatPadHints.Log(UiWidgets.Input);
                float hintH;
                using (ui.FontSize(HeadFont)) hintH = ui.MeasureText(hint, 0, inner).Height;
                var bottom = y + height - Pad * s - hintH;
                using (ui.FontSize(HeadFont))
                    ui.DrawText(UiLayer.Window, x + Pad * s, bottom, hint, Ink(UiToken.Muted, 0xa8b2c2ffu), 0, inner);
                var rowsH = bottom - Gap * s - top;
                if (rowsH > 20f * s)
                {
                    ui.SetCursor(Pad * s, top - y);
                    var rowsVisible = ui.BeginChild("##kiln.chat.log.rows", inner, rowsH, UiChildFlags.None);
                    try { if (rowsVisible) Rows(ui, inner, rowsH, s); }
                    finally { ui.EndChild(); }
                }
            }
            finally { ui.EndWindow(); }
        }
        finally
        {
            if (hovered) UiNative.ChatHover(true);
            ui.PopStyleRaw();
        }
        if (chip is { } c) View.SetFilter(c);
        if (clear) ClearAll();
        if (askHistory) AskClearHistory();
        if (historyAnswer is { } answer) AnswerClearHistory(answer);
    }

    // The history's question in the chips' row: the words, then Forget (red) and Keep at the right. Returns the answer clicked.
    private static bool? HistoryQuestion(UiDraw ui, float x, float y, float width, float top, float chipH, float s)
    {
        bool? answer = null;
        var yes = KilnText.T("chat.log.history.forget");
        var no = KilnText.T("chat.log.history.keep");
        var yw = ui.MeasureText(yes, 0, 0).Width + 16f * s;
        var nw = ui.MeasureText(no, 0, 0).Width + 16f * s;
        var nx = x + width - Pad * s - nw;
        var yx = nx - Gap * s - yw;
        var room = MathF.Max(0f, yx - Gap * s - (x + Pad * s));
        var ask = TextFit.Ellipsize(KilnText.T("chat.log.history.ask"), room, t => ui.MeasureText(t, 0, 0).Width);
        ui.DrawText(UiLayer.Window, x + Pad * s, top + 4f * s, ask, Ink(UiToken.Ink, 0xfffbecffu));
        foreach (var (text, bx, bw, forget) in new[] { (yes, yx, yw, true), (no, nx, nw, false) })
        {
            ui.SetCursor(bx - x, top - y);
            if (ui.Selectable("##kiln.chat.log.history." + (forget ? "forget" : "keep"), false, bw, chipH)) answer = forget;
            var over = ui.ItemHovered;
            ui.DrawRect(UiLayer.Window, bx, top, bx + bw, top + chipH, over ? Ink(UiToken.Hover, 0x393e50ffu) : Ink(UiToken.Field, 0x202431ffu), 3f * s);
            ui.DrawText(UiLayer.Window, bx + 8f * s, top + 4f * s, text, forget ? Ink(UiToken.Bad, 0xe0786cffu) : Ink(UiToken.Ink, 0xfffbecffu));
        }
        return answer;
    }

    /// <summary>Where the panel goes (pure; Kiln.Ui.Tests): on the field's left edge, at least its width (and 520 units),
    /// inside the screen, its bottom just above the field, up to 60% of the screen high.</summary>
    internal static (float X, float Y, float Width, float Height) PanelRect(float screenW, float screenH, float fieldX, float fieldY,
                                                                            float fieldW, float scale)
    {
        const float edge = 4f;
        var width = MathF.Min(MathF.Max(fieldW, 520f * scale), MathF.Max(1f, screenW - 2 * edge));
        var x = Math.Clamp(fieldX, edge, MathF.Max(edge, screenW - width - edge));
        var bottom = MathF.Min(fieldY - 4f * scale, screenH - edge);
        var height = MathF.Max(0f, MathF.Min(screenH * 0.6f, bottom - edge));
        return (x, bottom - height, width, height);
    }

    internal static string FilterText(ChatLogFilter f) => f switch
    {
        ChatLogFilter.Players => KilnText.T("chat.log.filter.players"),
        ChatLogFilter.ServerAndMods => KilnText.T("chat.log.filter.server"),
        ChatLogFilter.Mine => KilnText.T("chat.log.filter.mine"),
        _ => KilnText.T("chat.log.filter.all"),
    };

    // The lines: one row each, cut at the panel's edge; the chosen line wrapped whole. Only the rows in sight are laid out
    // and drawn (the rest is space), so a log of 10000 lines costs what one screen of it costs.
    private static void Rows(UiDraw ui, float width, float viewH, float s)
    {
        using var font = ui.FontSize(RowFont);
        var lineH = MathF.Max(ui.MeasureText("Ag", 0, 0).Height, RowFont * s * 0.8f);
        var rowH = MathF.Ceiling(lineH + 6f * s);
        var textW = width - 14f * s;
        if (_layoutKey != (textW, s))
        {
            Layouts.Clear();
            _layoutKey = (textW, s);
        }
        var n = View.ShownCount;
        View.PageRows = Math.Max(1, (int)(viewH / rowH));
        if (n == 0)
        {
            ui.Text(View.Searching || View.Filter != ChatLogFilter.All ? KilnText.T("chat.log.no_match") : KilnText.T("chat.log.none"));
            return;
        }
        var sel = View.Selected;
        var selH = rowH;
        if (sel >= 0) selH = MathF.Max(rowH, Layout(ui, View.ShownAt(sel), true, textW).Lines * lineH + 6f * s);
        float Offset(int k) => k * rowH + (sel >= 0 && k > sel ? selH - rowH : 0);
        var total = Offset(n);
        var scroll = ui.Cursor.ScrollY;
        var first = Math.Clamp((int)(scroll / rowH), 0, n - 1);
        while (first > 0 && Offset(first) > scroll) first--;
        while (first < n - 1 && Offset(first + 1) <= scroll) first++;
        var last = first;
        while (last < n - 1 && Offset(last + 1) < scroll + viewH) last++;
        var scrollTo = _drawnSelected != sel || _drawnGeneration != View.Generation;
        var rows = new SortedSet<int>(Enumerable.Range(first, last - first + 1));
        if (sel >= 0 && scrollTo) rows.Add(sel);  // a newly chosen line is laid out where it is, to scroll to it
        var at = 0f;
        var pointer = ui.Pointer;
        string? tooltip = null;
        (ChatLogEntry Entry, int Action)? clicked = null;
        var clickedRow = -1;
        foreach (var k in rows)
        {
            if (Offset(k) > at) ui.Space(width, Offset(k) - at);
            var e = View.ShownAt(k);
            var h = k == sel ? selH : rowH;
            if (k == sel && scrollTo && Offset(k) < scroll) ui.ScrollHere(0f);  // above the view: its top at the top
            var pressed = ui.Selectable("##kiln.chat.log.row." + e.Record.Seq + (e.Separator ? "s" : ""), false, width, h);
            var r = ui.LastItem;
            if (k == sel && scrollTo && Offset(k) + h > scroll + viewH) ui.ScrollHere(1f);  // below: its bottom at the bottom
            at = Offset(k) + h;
            var over = pointer is { } q && q.X >= r.MinX && q.X < r.MaxX && q.Y >= r.MinY && q.Y < r.MaxY && ui.ItemHovered;
            var hit = DrawRow(ui, e, k == sel, over, r.MinX, r.MinY, r.MaxX, h, lineH, textW, s, pointer, ref tooltip);
            if (pressed)
            {
                clickedRow = k;
                if (hit >= 0) clicked = (e, hit);
            }
        }
        if (total > at) ui.Space(width, total - at);
        _drawnSelected = sel;
        _drawnGeneration = View.Generation;
        if (tooltip is not null && pointer is { } tp) Tooltip(ui, tp.X, tp.Y, tooltip, s);
        if (clicked is { } c) Activate(c.Entry, c.Action);
        else if (clickedRow >= 0) View.Select(clickedRow);
    }

    private static (List<ChatLogPiece> Pieces, int Lines) Layout(UiDraw ui, ChatLogEntry e, bool wrap, float width)
    {
        if (Layouts.TryGetValue((e.Record.Seq, wrap), out var cached)) return cached;
        var runs = RunsOf(e);
        var pieces = ChatLogRuns.Place(runs, t => ui.MeasureText(t, 0, 0).Width, width, wrap, out var lines);
        if (Layouts.Count > 512) Layouts.Clear();
        return Layouts[(e.Record.Seq, wrap)] = (pieces, lines);
    }

    // the line's pieces: a rich line's own; a player's line the name in gold and the text; anything else one piece
    internal static List<ChatLogRun> RunsOf(ChatLogEntry e)
    {
        if (e.Separator) return [];
        if (e.Rich is { } rich) return ChatLogRuns.Of(rich.Root, e.Actions, KeyLabel);
        var r = e.Record;
        if (!r.HasDrawn && r.Spoken && r.HasName)
            return [new ChatLogRun(ChatLogRules.OneLine(r.Name) + ChatLogRules.NameGap(r.Type), NameInk, false, false, false, false, -1, null),
                    new ChatLogRun(e.Message, -1, false, false, false, false, -1, null)];
        return [new ChatLogRun(e.Plain, r.Spoken ? -1 : NoticeInk, false, false, false, false, -1, null)];
    }

    // stand-ins for "the look's gold" and "the look's secondary ink" in a run's colour (resolved when drawn)
    private const int NameInk = -2, NoticeInk = -3;

    // a key binding's id as the reader's key (as kiln.ui's native chat shows it: ChatKeyLabels)
    private static string KeyLabel(string id)
    {
        KeyChord? chord = id == KeyBindings.MenuId ? KeyBindings.MenuKey : KeyBindings.Find(id)?.Key;
        if (chord is not { } c) return ChatText.KeyFallback(id);
        return c.IsNone ? KilnText.T("keyspage.unbound") : c.IsPad ? KeysModel.PadWords(c) : KeyLayout.Show(c);
    }

    // one row; returns the index of the click action under the pointer (-1: none) and sets the tooltip of a hovered piece
    private static int DrawRow(UiDraw ui, ChatLogEntry e, bool selected, bool over, float x0, float y0, float x1, float h, float lineH,
                               float textW, float s, System.Numerics.Vector2? pointer, ref string? tooltip)
    {
        var hair = MathF.Max(1f, MathF.Round(s));
        if (e.Separator)
        {
            var my = y0 + h / 2;
            var label = KilnText.T("chat.log.separator");
            var lw = ui.MeasureText(label, 0, 0).Width;
            var mid = (x0 + x1) / 2;
            var rule = Ink(UiToken.Rule, 0x5c5d6affu);
            ui.DrawRect(UiLayer.Window, x0 + 4f * s, my, mid - lw / 2 - 8f * s, my + hair, rule);
            ui.DrawRect(UiLayer.Window, mid + lw / 2 + 8f * s, my, x1 - 4f * s, my + hair, rule);
            ui.DrawText(UiLayer.Window, mid - lw / 2, y0 + (h - lineH) / 2, label, Ink(UiToken.Muted, 0xa8b2c2ffu));
            return -1;
        }
        if (selected)
        {
            ui.DrawRect(UiLayer.Window, x0, y0, x1, y0 + h, Ink(UiToken.Selected, 0x424454ffu));
            ui.DrawRect(UiLayer.Window, x0, y0, x0 + 3f * s, y0 + h, Ink(UiToken.SelectedBar, 0xcfb481ffu));
        }
        else if (over) ui.DrawRect(UiLayer.Window, x0, y0, x1, y0 + h, Ink(UiToken.Hover, 0x393e50ffu).WithAlpha(120));
        var (pieces, _) = Layout(ui, e, selected, textW);
        var live = selected || over ? LiveActions(e) : null;
        var tx = x0 + 8f * s;
        var ty = y0 + 3f * s;
        var hit = -1;
        var ink = Ink(UiToken.Ink, 0xfffbecffu);
        foreach (var p in pieces)
        {
            var color = p.Run.Rgb switch
            {
                NameInk => Ink(UiToken.Gold, 0xf5c558ffu),
                NoticeInk => Ink(UiToken.Sub, 0xc0cdd5ffu),
                < 0 => ink,
                var rgb => Color.FromRgba(((uint)rgb << 8) | 0xFFu),
            };
            var px = tx + p.X;
            var py = ty + p.Line * lineH;
            var clickable = p.Run.Action >= 0 && live is not null && live.Contains(p.Run.Action);
            var under = over && pointer is { } q && q.X >= px && q.X < px + p.Width && q.Y >= py && q.Y < py + lineH;
            ui.DrawText(UiLayer.Window, px, py, p.Text, color);
            if (p.Run.Bold) ui.DrawText(UiLayer.Window, px + hair, py, p.Text, color);  // the overlay's font has no bold face
            var visible = p.Text.TrimEnd();
            var vw = visible.Length == p.Text.Length ? p.Width : ui.MeasureText(visible, 0, 0).Width;
            if (p.Run.Underline || (clickable && under))
                ui.DrawRect(UiLayer.Window, px, py + lineH - hair, px + vw, py + lineH,
                    clickable && under ? Ink(UiToken.Gold, 0xf5c558ffu) : color);
            if (p.Run.Strike) ui.DrawRect(UiLayer.Window, px, py + lineH / 2, px + vw, py + lineH / 2 + hair, color);
            if (!under) continue;
            if (clickable) hit = p.Run.Action;
            tooltip = p.Run.Hover is { Length: > 0 } hover ? hover
                : clickable ? ChatLineActions.For(e.Record.Tag2)?.FirstOrDefault(a => a.Index == p.Run.Action)?.Hint : tooltip;
        }
        return hit;
    }

    // The line's actions a click may run now: kept by ChatLineActions for this server link (the line's tag2 names the same
    // action there), and the line of the current session (an earlier server's ids mean nothing here).
    private static HashSet<int>? LiveActions(ChatLogEntry e)
    {
        if (e.Actions.Length == 0 || e.Session != View.CurrentSession || _linkGeneration != ChatLineActions.Generation) return null;
        if (ChatLineActions.For(e.Record.Tag2) is not { } kept) return null;
        var live = new HashSet<int>();
        foreach (var a in kept)
            if (a.Index < e.Actions.Length && e.Actions[a.Index].WireKind == a.Kind && e.Actions[a.Index].Value == a.Value)
                live.Add(a.Index);
        return live;
    }

    // a word's own action: the same path and rules as a click on the line in the game's chat
    private static void Activate(ChatLogEntry e, int action)
    {
        if (LiveActions(e) is not { } live || !live.Contains(action)) return;
        // a "suggest" put its text in the field: the panel steps aside so the player can edit and send it
        if (ChatLineActions.Activate(e.Record.Tag2, action, _linkGeneration, e.Actions[action]) && e.Actions[action].WireKind == ChatLineActions.Suggest)
            Close(tellNative: true);
    }

    // a piece's hover text, in the look's tooltip colours, by the pointer, over everything
    private static void Tooltip(UiDraw ui, float px, float py, string text, float s)
    {
        var max = MathF.Min(520f * s, ui.Width - 16f * s);
        var (w, h) = ui.MeasureText(text, 0, max);
        var x = Math.Clamp(px + 16f * s, 4f, MathF.Max(4f, ui.Width - w - 16f * s - 4f));
        var y = Math.Clamp(py - h - 18f * s, 4f, MathF.Max(4f, ui.Height - h - 12f * s - 4f));
        ui.DrawRect(UiLayer.Foreground, x, y, x + w + 16f * s, y + h + 12f * s, Ink(UiToken.Field, 0x202431ffu));
        ui.DrawRect(UiLayer.Foreground, x, y, x + w + 16f * s, y + h + 12f * s, Ink(UiToken.FieldEdge, 0x636575ffu), 0, MathF.Max(1f, MathF.Round(s)));
        ui.DrawText(UiLayer.Foreground, x + 8f * s, y + 6f * s, text, Ink(UiToken.Ink, 0xfffbecffu), 0, max);
    }
}
