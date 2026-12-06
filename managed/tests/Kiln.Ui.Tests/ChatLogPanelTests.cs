// SPDX-License-Identifier: MIT
// GitHub #44 S4.2 (lane chat-scrollback): the chat log panel over fake pages of kiln.ui's chat log (ChatLogNative's records):
// what a line shows, search (case-insensitive, the newest match first), the filter chips, paging, new lines arriving, a
// cleared log; the panel's keys from kiln.ui's router (Log* actions: Enter puts the line in the field, Ctrl+C copies, Esc
// steps back, the binding's close); rich lines' pieces (exact colours, styles, each piece's own click and hover) and their
// placing; and the key binding (kiln.chat.log, default PageUp: what kiln.ui's router is handed, the mouse refused).
#pragma warning disable KILNX033 // UiWidgetInput / UiGlyphFamily: Kiln's own experimental surface
using System.Reflection;
using Kiln.FakeUi;
using Xunit;

namespace Kiln.ChatLogPanelTests;

[Collection(UiSerial.Name)]
public sealed class ChatLogPanelTests : IDisposable
{
    private readonly List<string> _put = [];
    private readonly List<string> _copied = [];
    private readonly List<(uint Code, uint Mods)> _sent = [];
    private readonly Queue<UiNative.ChatCompletion> _keys = new();
    private int _closes;
    private long _now = 1_000_000;
    private List<ChatLogRecord> _log = [];
    private uint _generation = 1;
    private bool _available = true;
    private KeyChord? _bound = new(0x21, KeyMods.None);

    public ChatLogPanelTests()
    {
        ChatLogPanel.ResetForTests();
        ChatLineActions.ResetForTests();
        ChatLogPanel.Now = () => _now;
        ChatLogPanel.ReadAll = () => Page(0);
        ChatLogPanel.ReadFrom = Page;
        ChatLogPanel.ClearLog = () =>
        {
            _log = [];
            _generation++;
            return true;
        };
        ChatLogPanel.LogAvailable = () => _available;
        ChatLogPanel.CopyText = t =>
        {
            _copied.Add(t);
            return true;
        };
        ChatLogPanel.PutText = (_, t) =>
        {
            _put.Add(t);
            return true;
        };
        ChatLogPanel.CloseKeys = () =>
        {
            _closes++;
            return true;
        };
        ChatLogPanel.SendKey = (code, mods) =>
        {
            _sent.Add((code, mods));
            return true;
        };
        ChatLogPanel.ReadKeys = () => _keys.Count > 0 ? _keys.Dequeue() : Field(0, open: ChatLogPanel.IsOpen);
        ChatLogPanel.BoundKey = () => _bound;
    }

    public void Dispose()
    {
        ChatLogPanel.ResetForTests();
        ChatLineActions.ResetForTests();
    }

    // ---- fakes ----

    private ChatLogPage? Page(uint from)
    {
        var records = _log.Where(r => r.Seq >= from).ToList();
        var next = _log.Count > 0 ? _log[^1].Seq + 1 : 1;
        return new ChatLogPage(_log.Count > 0 ? _log[0].Seq : 1, next, _generation, 2000, records);
    }

    private static UiNative.ChatCompletion Field(uint action, uint character = 0, bool open = true, bool focused = true) =>
        new()
        {
            Focused = focused ? 1u : 0u, Field = 1, Revision = 7, Action = action, Suggestions = character, ListOpen = open ? 1u : 0u,
            X = 100, Y = 900, Width = 600, Height = 40,
        };

    private static ChatLogRecord Line(uint seq, string text, byte type = 0, string name = "", bool own = false, string drawn = "",
                                      byte[]? rich = null, uint tag2 = 0) =>
        new(seq, false, type, (byte)((own ? ChatLogRecord.Own : 0) | (name.Length > 0 ? ChatLogRecord.Named : 0) |
                                     (drawn.Length > 0 ? ChatLogRecord.DrawnFlag : 0) | (rich is null ? 0 : ChatLogRecord.RichFlag)),
            0, tag2, DateTimeOffset.FromUnixTimeMilliseconds(1_700_000_000_000 + seq), text, name, drawn, rich ?? []);

    private static ChatLogRecord Separator(uint seq) =>
        new(seq, true, 0, 0, 0, 0, DateTimeOffset.FromUnixTimeMilliseconds(1_700_000_000_000 + seq), "", "", "", []);

    private static byte[] Rich(uint id, ChatText root) => ChatLinesCodec.Write(new ChatRichLine(id, ChatLineCategory.Mod, "test", root));

    private List<ChatLogRecord> Sample() =>
    [
        Line(1, "hello there", name: "Ana"),
        Line(2, "Server restarts in 5 minutes", type: 4),
        Line(3, "waves", type: 1, name: "Bo"),
        Separator(4),
        Line(5, "HELLO again", name: "Me", own: true),
        Line(6, "", type: 4, drawn: "Cy joined the game"),
        Line(7, "hello from Bo", name: "Bo"),
    ];

    private void Key(uint action, uint character = 0) => ChatLogPanel.Handle(action, character, Field(action, character));

    private static string Selected => ChatLogPanel.View.SelectedEntry?.Plain ?? "";

    // ---- what a line shows ----

    [Fact]
    public void A_line_shows_its_speaker_its_drawn_text_or_its_rich_text_and_puts_only_the_message()
    {
        var said = ChatLogEntry.Of(Line(1, "hi", name: "Ana"), 0);
        Assert.Equal("Ana: hi", said.Plain);
        Assert.Equal("hi", said.Message);
        var emote = ChatLogEntry.Of(Line(2, "waves", type: 1, name: "Bo"), 0);
        Assert.Equal("Bo waves", emote.Plain);
        var notice = ChatLogEntry.Of(Line(3, "loca-tag", type: 4, drawn: "Cy joined the game"), 0);
        Assert.Equal("Cy joined the game", notice.Plain);
        var unnamed = ChatLogEntry.Of(Line(4, "line\nbreak\ttab", type: 4), 0);
        Assert.Equal("line break tab", unnamed.Plain);
        var rich = ChatLogEntry.Of(Line(5, "plain fallback", type: 4, rich: Rich(0x80000005, ChatText.Of("Hello ").Append(ChatText.Of("world").Color(TextColor.Red)))), 0);
        Assert.Equal("Hello world", rich.Plain);
        Assert.NotNull(rich.Rich);
        var broken = ChatLogEntry.Of(Line(6, "fallback", type: 4, rich: [1, 2, 3]), 0);
        Assert.Null(broken.Rich);
        Assert.Equal("fallback", broken.Plain);
    }

    [Fact]
    public void Enter_text_is_one_line_cut_on_a_character_boundary_at_256_bytes()
    {
        Assert.Equal("a b", ChatLogRules.FieldText("a\nb  "));
        var text = new string('x', 255) + "é" + "tail";  // é is 2 bytes: 257 > 256, cut before it
        Assert.Equal(new string('x', 255), ChatLogRules.FieldText(text));
        Assert.Equal(256, System.Text.Encoding.UTF8.GetByteCount(ChatLogRules.FieldText(new string('y', 300))));
        Assert.Equal("", ChatLogRules.FieldText("   "));
    }

    // ---- the model ----

    [Fact]
    public void Opening_loads_the_log_with_the_newest_line_chosen_and_separators_starting_sessions()
    {
        var v = new ChatLogView();
        v.Load(new ChatLogPage(1, 8, 3, 2000, Sample()));
        Assert.Equal(7, v.ShownCount);
        Assert.Equal(6, v.Lines);
        Assert.Equal("Bo: hello from Bo", v.SelectedEntry!.Plain);
        Assert.Equal(1, v.CurrentSession);
        Assert.Equal(0, v.ShownAt(0).Session);
        Assert.Equal(1, v.ShownAt(6).Session);
        Assert.Equal(8u, v.Next);
        Assert.Equal(3u, v.Generation);
    }

    [Fact]
    public void Search_is_case_insensitive_over_the_shown_line_newest_match_first_and_hides_separators()
    {
        var v = new ChatLogView();
        v.Load(new ChatLogPage(1, 8, 1, 2000, Sample()));
        foreach (var c in "hello") v.Type(c.ToString());
        Assert.Equal(["Ana: hello there", "Me: HELLO again", "Bo: hello from Bo"], v.Shown.Select(e => e.Plain));
        Assert.Equal(3, v.MatchCount);
        Assert.Equal("Bo: hello from Bo", v.SelectedEntry!.Plain);  // the newest match
        v.Move(-1);
        Assert.Equal("Me: HELLO again", v.SelectedEntry!.Plain);  // Up: older
        v.Move(-5);
        Assert.Equal("Ana: hello there", v.SelectedEntry!.Plain);  // held at the oldest
        v.Type("x");
        Assert.Equal(0, v.MatchCount);
        Assert.Null(v.SelectedEntry);
        v.Backspace();
        Assert.Equal(3, v.MatchCount);
        while (v.Query.Length > 0) v.Backspace();
        foreach (var c in "FROM bo") v.Type(c.ToString());
        Assert.Equal(["Bo: hello from Bo"], v.Shown.Select(e => e.Plain));
        v.Back();
        foreach (var c in "bo") v.Type(c.ToString());  // the speaker's name is searched too
        Assert.Equal(["Bo waves", "Bo: hello from Bo"], v.Shown.Select(e => e.Plain));
    }

    [Fact]
    public void Backspace_takes_a_whole_character_and_Esc_clears_the_search_before_closing()
    {
        var v = new ChatLogView();
        v.Load(new ChatLogPage(1, 8, 1, 2000, Sample()));
        v.Type("a");
        v.Type("😀");  // a surrogate pair
        v.Backspace();
        Assert.Equal("a", v.Query);
        Assert.False(v.Back());  // the search clears
        Assert.Equal("", v.Query);
        Assert.Equal(7, v.ShownCount);
        Assert.True(v.Back());  // then the panel closes
    }

    [Fact]
    public void Filters_pick_players_server_and_mods_or_mine_and_Tab_cycles_round()
    {
        var v = new ChatLogView();
        v.Load(new ChatLogPage(1, 8, 1, 2000, Sample()));
        v.SetFilter(ChatLogFilter.Players);
        Assert.Equal(["Ana: hello there", "Bo waves", "", "Me: HELLO again", "Bo: hello from Bo"], v.Shown.Select(e => e.Plain));
        v.SetFilter(ChatLogFilter.ServerAndMods);
        Assert.Equal(["Server restarts in 5 minutes", "", "Cy joined the game"], v.Shown.Select(e => e.Plain));
        v.SetFilter(ChatLogFilter.Mine);
        Assert.Equal("Me: HELLO again", Assert.Single(v.Shown, e => !e.Separator).Plain);
        Assert.Equal("Me: HELLO again", v.SelectedEntry!.Plain);  // never a separator
        v.CycleFilter(1);
        Assert.Equal(ChatLogFilter.All, v.Filter);
        v.CycleFilter(-1);
        Assert.Equal(ChatLogFilter.Mine, v.Filter);
        Assert.True(ChatLogRules.Passes(ChatLogEntry.Of(Separator(9), 0), ChatLogFilter.Mine));
    }

    [Fact]
    public void Paging_moves_a_page_less_one_line_over_separators_and_stops_at_the_ends()
    {
        var v = new ChatLogView { PageRows = 3 };
        var lines = Enumerable.Range(1, 20).Select(i => i == 10 ? Separator((uint)i) : Line((uint)i, "line " + i, type: 4)).ToList();
        v.Load(new ChatLogPage(1, 21, 1, 2000, lines));
        Assert.Equal("line 20", Selected(v));
        v.Page(-1);
        Assert.Equal("line 18", Selected(v));
        v.Move(-7);
        Assert.Equal("line 11", Selected(v));
        v.Move(-1);
        Assert.Equal("line 9", Selected(v));  // over the separator
        v.Page(-1);
        v.Page(-1);
        v.Page(-1);
        v.Page(-1);
        v.Page(-1);
        Assert.Equal("line 1", Selected(v));
        v.Page(1);
        Assert.Equal("line 3", Selected(v));
        v.Select(9);  // the separator's row: not chosen
        Assert.Equal("line 3", Selected(v));
        v.Select(0);
        Assert.Equal("line 1", Selected(v));

        static string Selected(ChatLogView v) => v.SelectedEntry!.Plain;
    }

    [Fact]
    public void New_lines_follow_a_chosen_newest_line_keep_an_older_choice_and_a_cleared_log_reloads()
    {
        var v = new ChatLogView();
        v.Load(new ChatLogPage(1, 4, 1, 2000, [Line(1, "a", type: 4), Line(2, "b", type: 4), Line(3, "c", type: 4)]));
        Assert.True(v.Append(new ChatLogPage(1, 5, 1, 2000, [Line(4, "d", type: 4)])));
        Assert.Equal("d", v.SelectedEntry!.Plain);  // following the newest
        v.Move(-2);
        Assert.True(v.Append(new ChatLogPage(1, 6, 1, 2000, [Line(5, "e", type: 4)])));
        Assert.Equal("b", v.SelectedEntry!.Plain);  // kept
        Assert.True(v.Append(new ChatLogPage(3, 6, 1, 2000, [])));  // the ring dropped lines 1 and 2
        Assert.Equal(["c", "d", "e"], v.Shown.Select(e => e.Plain));
        Assert.Equal("e", v.SelectedEntry!.Plain);  // its line went: the newest
        // a page cut by its buffer: reading goes on after its last line, not at the log's next
        Assert.True(v.Append(new ChatLogPage(3, 9, 1, 2000, [Line(6, "f", type: 4)])));
        Assert.Equal(7u, v.Next);
        Assert.False(v.Append(new ChatLogPage(1, 1, 2, 2000, [])));  // cleared since
    }

    // ---- the panel's keys ----

    [Fact]
    public void The_binding_is_handed_to_kiln_ui_once_and_none_when_there_is_no_chat_log()
    {
        ChatLogPanel.Frame();
        ChatLogPanel.Frame();
        Assert.Equal([(0x21u, 0u)], _sent);  // PageUp, sent once
        _bound = KeyChord.Parse("Pad:LB+X");
        ChatLogPanel.Frame();
        Assert.Equal((0x20Eu, (uint)KeyMods.PadLB), _sent[^1]);
        _bound = KeyChord.None;
        ChatLogPanel.Frame();
        Assert.Equal((0u, 0u), _sent[^1]);

        ChatLogPanel.ResetForTests();
        _sent.Clear();
        ChatLogPanel.SendKey = (code, mods) =>
        {
            _sent.Add((code, mods));
            return true;
        };
        ChatLogPanel.LogAvailable = () => false;
        ChatLogPanel.BoundKey = () => new KeyChord(0x21, KeyMods.None);
        ChatLogPanel.ReadKeys = () => Field(0, open: false);
        ChatLogPanel.Frame();
        Assert.Equal([(0u, 0u)], _sent);  // chat log off: the panel never opens
    }

    [Fact]
    public void Open_types_into_its_search_and_Enter_puts_the_chosen_line_in_the_field_and_closes()
    {
        _log = Sample();
        Key(ChatLogPanel.LogOpen);
        Assert.True(ChatLogPanel.IsOpen);
        Assert.Equal("Bo: hello from Bo", Selected);
        foreach (var c in "HELLO") Key(ChatLogPanel.LogCharacter, c);
        Key(ChatLogPanel.LogCharacter, 0x01);  // a control character: nothing
        Assert.Equal("HELLO", ChatLogPanel.View.Query);
        Key(ChatLogPanel.LogOlder);
        Assert.Equal("Me: HELLO again", Selected);
        Key(ChatLogPanel.LogAccept);
        Assert.Equal(["HELLO again"], _put);  // the message, not the speaker
        Assert.Equal(1, _closes);
        Assert.False(ChatLogPanel.IsOpen);
        // opened again: a fresh search and filter
        Key(ChatLogPanel.LogOpen);
        Assert.Equal("", ChatLogPanel.View.Query);
        Assert.Equal(ChatLogFilter.All, ChatLogPanel.View.Filter);
    }

    [Fact]
    public void Ctrl_C_copies_the_line_as_shown_Tab_filters_paging_moves_and_Esc_steps_back()
    {
        _log = Sample();
        Key(ChatLogPanel.LogOpen);
        Key(ChatLogPanel.LogCopy);
        Assert.Equal(["Bo: hello from Bo"], _copied);
        Assert.True(ChatLogPanel.CopiedLately);
        _now += 5000;
        Assert.False(ChatLogPanel.CopiedLately);
        Key(ChatLogPanel.LogFilterNext);
        Assert.Equal(ChatLogFilter.Players, ChatLogPanel.View.Filter);
        Key(ChatLogPanel.LogFilterPrevious);
        Key(ChatLogPanel.LogFilterPrevious);
        Assert.Equal(ChatLogFilter.Mine, ChatLogPanel.View.Filter);
        Assert.Equal("Me: HELLO again", Selected);  // Mine: its only line
        Key(ChatLogPanel.LogFilterNext);
        Assert.Equal("Me: HELLO again", Selected);  // back to All: the chosen line kept
        ChatLogPanel.View.PageRows = 3;
        Key(ChatLogPanel.LogPageOlder);
        Assert.Equal("Server restarts in 5 minutes", Selected);  // two lines up, over the separator
        Key(ChatLogPanel.LogPageNewer);
        Assert.Equal("Me: HELLO again", Selected);
        Key(ChatLogPanel.LogCharacter, 'z');
        Key(ChatLogPanel.LogBack);
        Assert.True(ChatLogPanel.IsOpen);  // the search cleared
        Assert.Equal("", ChatLogPanel.View.Query);
        Assert.Equal(0, _closes);
        Key(ChatLogPanel.LogBack);
        Assert.False(ChatLogPanel.IsOpen);  // then closed, kiln.ui told
        Assert.Equal(1, _closes);
        Assert.Empty(_put);
    }

    [Fact]
    public void Enter_with_no_line_puts_nothing_and_kiln_ui_closing_the_panel_closes_it_here()
    {
        Key(ChatLogPanel.LogOpen);  // an empty log
        Key(ChatLogPanel.LogAccept);
        Assert.Empty(_put);
        Assert.Equal(1, _closes);
        _log = Sample();
        _keys.Enqueue(Field(ChatLogPanel.LogOpen));
        _keys.Enqueue(Field(ChatLogPanel.LogCharacter, 'h'));
        _keys.Enqueue(Field(0));
        ChatLogPanel.Frame();
        Assert.True(ChatLogPanel.IsOpen);
        Assert.Equal("h", ChatLogPanel.View.Query);
        _keys.Enqueue(Field(0, open: false, focused: false));  // the chat lost focus: kiln.ui closed it
        ChatLogPanel.Frame();
        Assert.False(ChatLogPanel.IsOpen);
        Assert.Equal(1, _closes);  // kiln.ui closed it itself: not told again
        _keys.Enqueue(Field(ChatLogPanel.LogOpen));
        _keys.Enqueue(Field(ChatLogPanel.LogClose));  // the binding pressed again
        _keys.Enqueue(Field(0, open: false));
        ChatLogPanel.Frame();
        Assert.False(ChatLogPanel.IsOpen);
    }

    [Fact]
    public void New_lines_arrive_while_open_and_Clear_empties_the_log()
    {
        _log = Sample();
        Key(ChatLogPanel.LogOpen);
        _log.Add(Line(8, "brand new", type: 4));
        _now += 1000;
        ChatLogPanel.Frame();
        Assert.Equal("brand new", Selected);
        ChatLogPanel.ClearAll();
        Assert.Equal(0, ChatLogPanel.View.ShownCount);
        _log = [Line(9, "after clear", type: 4)];
        _now += 1000;
        ChatLogPanel.Frame();  // another generation: read from the start
        Assert.Equal("after clear", Selected);
    }

    [Fact]
    public void Without_a_chat_log_the_panel_does_not_open_and_hands_the_keys_back()
    {
        ChatLogPanel.ReadAll = () => null;
        Key(ChatLogPanel.LogOpen);
        Assert.False(ChatLogPanel.IsOpen);
        Assert.Equal(1, _closes);
    }

    [Fact]
    public void A_word_click_runs_only_a_kept_action_of_this_server_link()
    {
        var run = ClickAction.Copy("copied text");
        var root = ChatText.Of("Click ").Append(ChatText.Of("here").OnClick(run)).Append(ChatText.Of(" or not"));
        var body = Rich(0x80000011, root);
        var copied = new List<string>();
        ChatLineActions.CopyText = t =>
        {
            copied.Add(t);
            return true;
        };
        ChatLineActions.Remember(null, 1, body);
        var e = ChatLogEntry.Of(Line(1, "Click here or not", type: 4, rich: body, tag2: 0x80000011), 0);
        var runs = ChatLogPanel.RunsOf(e);
        Assert.Equal(["Click ", "here", " or not"], runs.Select(r => r.Text));
        Assert.Equal([-1, 0, -1], runs.Select(r => r.Action));
        // the line's kept action matches the logged one: its index is what the click runs
        var kept = Assert.Single(ChatLineActions.For(0x80000011)!);
        Assert.Equal(e.Actions[0].WireKind, kept.Kind);
        Assert.True(ChatLineActions.Activate(0x80000011, runs[1].Action));
        Assert.Equal(["copied text"], copied);
    }

    [Fact]
    public void A_server_change_closes_the_panel_even_if_the_field_keeps_focus()
    {
        _log = Sample();
        Key(ChatLogPanel.LogOpen);
        ChatLineActions.Retire(2);
        _keys.Enqueue(Field(0, open: false));
        ChatLogPanel.Frame();
        Assert.False(ChatLogPanel.IsOpen);
        Assert.Equal(1, _closes); // reset the native keys as well, not only the rendered panel
    }

    [Fact]
    public void A_stale_log_entry_cannot_activate_a_reused_action_before_the_log_refreshes()
    {
        const uint id = 0x80000011;
        var body = Rich(id, ChatText.Of("copy").OnClick(ClickAction.Copy("same value")));
        _log = [Line(1, "copy", type: 4, rich: body, tag2: id)];
        ChatLineActions.Remember(null, 1, body);
        Key(ChatLogPanel.LogOpen);
        var old = ChatLogPanel.View.SelectedEntry!;
        var copied = new List<string>();
        ChatLineActions.CopyText = t => { copied.Add(t); return true; };
        var activate = typeof(ChatLogPanel).GetMethod("Activate", BindingFlags.NonPublic | BindingFlags.Static)!;
        activate.Invoke(null, [old, 0]);
        Assert.Equal(["same value"], copied); // exercise the panel's real guard, not ChatLineActions directly
        copied.Clear();
        ChatLineActions.Retire(2);
        ChatLineActions.Remember(new object(), 2, body); // another server, same id and action; 250 ms refresh not due
        activate.Invoke(null, [old, 0]);
        Assert.Empty(copied);
    }

    // ---- rich lines ----

    [Fact]
    public void A_rich_line_keeps_exact_colours_styles_hover_and_each_pieces_own_action()
    {
        var a = ClickAction.Run("/tp 1 2 3");
        var b = ClickAction.Copy("x");
        var root = ChatText.Of("Go ").Color(TextColor.FromRgb(0x12, 0x34, 0x56)).Bold()
            .Append(ChatText.Of("there").Underline().OnClick(a).OnHover(ChatText.Of("Teleport")))
            .Append(ChatText.Of(" now").Color(TextColor.Red).Strikethrough().OnClick(b))
            .Append(ChatText.Key("kiln.commands"));
        var line = ChatLinesCodec.Read(Rich(0x80000001, root), out var actions);
        var runs = ChatLogRuns.Of(line.Root, actions, id => id == "kiln.commands" ? "Ctrl+K" : "?");
        Assert.Equal(["Go ", "there", " now", "[Ctrl+K]"], runs.Select(r => r.Text));
        Assert.All(runs, r => Assert.True(r.Bold));  // a parent's style holds for its children
        Assert.Equal(0x123456, runs[0].Rgb);
        Assert.Equal(0x123456, runs[1].Rgb);  // inherited
        Assert.Equal(TextColor.Red.Rgb, runs[2].Rgb);  // its own
        Assert.True(runs[1].Underline && !runs[0].Underline);
        Assert.True(runs[2].Strike);
        Assert.Equal("Teleport", runs[1].Hover);
        Assert.Null(runs[0].Hover);
        Assert.Equal(Array.IndexOf(actions, actions.First(x => x.WireKind == ChatLineActions.Run)), runs[1].Action);
        Assert.Equal(Array.IndexOf(actions, actions.First(x => x.WireKind == ChatLineActions.Copy)), runs[2].Action);
        Assert.Equal(-1, runs[0].Action);
    }

    [Fact]
    public void Pieces_wrap_word_by_word_or_cut_one_line_with_an_ellipsis()
    {
        float W(string s) => s.Length;  // one unit a character
        var runs = new List<ChatLogRun>
        {
            new("Name: ", -2, false, false, false, false, -1, null),
            new("the quick brown fox", -1, false, false, false, false, 3, null),
        };
        var wrapped = ChatLogRuns.Place(runs, W, 12, wrap: true, out var lines);
        Assert.Equal(3, lines);
        Assert.Equal([("Name: ", 0, 0f), ("the ", 0, 6f), ("quick ", 1, 0f), ("brown ", 1, 6f), ("fox", 2, 0f)],
            wrapped.Select(p => (p.Text, p.Line, p.X)));
        Assert.All(wrapped.Skip(1), p => Assert.Equal(3, p.Run.Action));  // every word keeps its piece's action
        var cut = ChatLogRuns.Place(runs, W, 14, wrap: false, out lines);
        Assert.Equal(1, lines);
        Assert.Equal("Name: the q...", string.Concat(cut.Select(p => p.Text)));
        var huge = ChatLogRuns.Place([new ChatLogRun(new string('w', 30), -1, false, false, false, false, -1, null)], W, 10, true, out _);
        Assert.Equal(10, huge[0].Text.Length);  // a word wider than a line is cut, never past it
        Assert.Equal(["a  ", "b"], ChatLogRuns.Words("a  b"));
    }

    [Fact]
    public void The_panel_sits_on_the_field_inside_the_screen_up_to_60_percent_high()
    {
        var (x, y, w, h) = ChatLogPanel.PanelRect(1920, 1080, 40, 980, 600, 1);
        Assert.Equal(40, x);
        Assert.Equal(600, w);
        Assert.Equal(976, y + h);  // its bottom just above the field
        Assert.Equal(1080 * 0.6f, h, 0.01f);
        var (x2, _, w2, h2) = ChatLogPanel.PanelRect(800, 600, 700, 200, 100, 1);
        Assert.Equal(520, w2);  // at least 520 units wide
        Assert.Equal(800 - 520 - 4, x2);  // kept on the screen
        Assert.Equal(192, h2);  // no higher than the room above the field
    }

    // ---- the key binding ----

    [Theory]
    [InlineData("PageUp", 0x21u, 0u)]
    [InlineData("Ctrl+L", 0x4Cu, 1u)]
    [InlineData("Backquote", 0xC0u, 0u)]  // a place: kiln.ui matches it by scan code
    [InlineData("Key223", 223u, 0u)]
    [InlineData("Pad:LB+X", 0x20Eu, 8u)]
    [InlineData("None", 0u, 0u)]
    [InlineData("Mouse4", 0u, 0u)]  // the chat field gets no mouse buttons
    [InlineData("WheelUp", 0u, 0u)]
    public void The_binding_reaches_kiln_ui_as_its_code_and_modifiers(string key, uint code, uint mods)
    {
        Assert.Equal((code, mods), ChatLogKey.Code(KeyChord.Parse(key)));
    }

    [Fact]
    public void The_binding_refuses_the_mouse()
    {
        Assert.False(KeyBindings.Rebind(ChatLogKey.Id, "Mouse4"));
        Assert.False(KeyBindings.Rebind(ChatLogKey.Id, "WheelDown"));
        Assert.True(ChatLogKey.Refused(KeyChord.Parse("Mouse5")));
        Assert.False(ChatLogKey.Refused(KeyChord.Parse("Pad:Y")));
        Assert.False(ChatLogKey.Refused(KeyChord.Parse("F7")));
    }

    [Fact]
    public void The_hint_names_the_keys_or_the_controllers_buttons()
    {
        static UiWidgetInput Input(UiInputDevice device, UiGlyphFamily glyphs) =>
            new(device, glyphs, UiGlyphFamily.Auto, true, device == UiInputDevice.Gamepad, false, true, 0, 0, default,
                PadButtons.None, 1, 1);
        Assert.Equal(KilnText.T("chat.log.keys"), ChatPadHints.Log(Input(UiInputDevice.KeyboardMouse, UiGlyphFamily.Xbox), true));
        Assert.Equal(KilnText.T("chat.log.keys"), ChatPadHints.Log(Input(UiInputDevice.Gamepad, UiGlyphFamily.Xbox), false));
        var pad = ChatPadHints.Log(Input(UiInputDevice.Gamepad, UiGlyphFamily.PlayStation), true);
        Assert.Contains("Cross", pad);
        Assert.Contains("L1/R1", pad);
        Assert.DoesNotContain("{", pad);
    }
}

/// <summary>The binding as UiEngine's start registers it (needs the fake kiln.ui table for KeyBindings.Register).</summary>
[Collection(UiSerial.Name)]
public sealed class ChatLogKeyRegistrationTests : IDisposable
{
    private const BindingFlags Static = BindingFlags.NonPublic | BindingFlags.Static;
    private readonly IKilnBackend _backend = Backend.Current;
    private readonly string _root = KilnPaths.Root;
    private readonly string? _config = (string?)typeof(KilnPaths).GetField("_config", Static)!.GetValue(null);
    private readonly string _temporary = Path.Combine(Path.GetTempPath(), "kiln-chat-log-key-" + Guid.NewGuid().ToString("N"));
    private readonly object? _saved = typeof(KeyBindings).GetField("_saved", Static)!.GetValue(null);
    private readonly object? _loaded = typeof(KeyBindings).GetField("_loaded", Static)!.GetValue(null);
    private readonly object? _loadedPath = typeof(KeyBindings).GetField("_loadedPath", Static)?.GetValue(null);
    private readonly KeyBinding? _existing = KeyBindings.Find(ChatLogKey.Id);

    public ChatLogKeyRegistrationTests()
    {
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        Directory.CreateDirectory(_temporary);
        KilnPaths.Root = _temporary;
        KilnPaths.Config = _temporary;
        typeof(KeyBindings).GetField("_loaded", Static)!.SetValue(null, false);
        typeof(KeyBindings).GetField("_saved", Static)!.SetValue(null, new Dictionary<string, string>(StringComparer.Ordinal));
        _existing?.Dispose();
    }

    public void Dispose()
    {
        KeyBindings.Find(ChatLogKey.Id)?.Dispose();
        typeof(KeyBindings).GetField("_loaded", Static)!.SetValue(null, _loaded);
        typeof(KeyBindings).GetField("_saved", Static)!.SetValue(null, _saved);
        typeof(KeyBindings).GetField("_loadedPath", Static)?.SetValue(null, _loadedPath);
        KilnPaths.Root = _root;
        KilnPaths.Config = _config!;
        Backend.Current = _backend;
        UiNative.ResetForTests();
        FakeUiTable.Free();
        Directory.Delete(_temporary, true);
    }

    [Fact]
    public void Kilns_binding_is_PageUp_in_the_Kiln_group_never_consumed_in_play_and_rebindable()
    {
        var b = ChatLogKey.Register();
        Assert.Equal(ChatLogKey.Id, b.Id);
        Assert.Equal(new KeyChord(0x21, KeyMods.None), b.Default);
        Assert.Equal(b.Default, b.Key);
        Assert.False(b.Consume);  // the game keeps PageUp outside the chat field
        Assert.Null(b.OnPress);
        Assert.Equal("Kiln", b.Category);
        Assert.Equal(KilnText.T("chat.log.key"), b.Description);
        Assert.Same(b, ChatLogKey.Register());  // once
        Assert.True(KeyBindings.Rebind(ChatLogKey.Id, "Pad:LB+X"));
        Assert.Equal((0x20Eu, 8u), ChatLogKey.Code(b.Key));
        Assert.False(KeyBindings.Rebind(ChatLogKey.Id, "Mouse4"));
        Assert.Equal("Pad:LB+X", b.Key.ToString());  // unchanged
        Assert.Contains("\"kiln.chat.log\": \"Pad:LB+X\"", File.ReadAllText(KeyBindings.FilePath!));
    }
}
