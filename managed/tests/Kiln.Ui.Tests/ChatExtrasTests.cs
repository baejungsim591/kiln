// SPDX-License-Identifier: MIT
// GitHub #44 leftovers (lane chat-extras, 0.2.0-dev.32.24): the Tab completion list's usage hint (the chosen match's
// command, its usage and description from the server's command list), the chat log panel's "Clear Up/Down history" with
// its question, the server's sensitive commands handed to kiln.ui (chat_lines op 9) from the command list, and the command
// list asked once per server while the browser is closed (prefetch).
using Kiln.FakeUi;
using Xunit;

namespace Kiln.ChatExtrasTests;

[Collection(UiSerial.Name)]
public sealed class ChatExtrasTests : IDisposable
{
    private static readonly CommandIndexEntry Zone = new("zone", ["area"], "Manage zones", "zones", "Zone Tools",
        ["zone create <name> [size]", "zone delete <name>", "zone list"], []);
    private static readonly CommandIndexEntry Help = new("help", [], "", "kiln", "Kiln", ["help [page]"], []);
    private static readonly CommandIndexEntry Bare = new("ping", [], "Answers pong", "kiln", "Kiln", [], []);
    private static CommandIndexReply Index(string prefix = "/", params string[] sensitive) =>
        new(1, false, prefix, [Zone, Help, Bare]) { Sensitive = sensitive };

    private readonly List<(string Prefix, string[] Names, bool All)> _sentNames = [];
    private bool _historyOn = true, _clearWorks = true;
    private int _clears, _closes;
    private long _now = 1_000_000;

    public ChatExtrasTests()
    {
        ChatLogPanel.ResetForTests();
        ChatSensitiveSync.ResetForTests();
        ChatLogPanel.Now = () => _now;
        ChatLogPanel.ReadAll = () => new ChatLogPage(1, 1, 1, 2000, []);
        ChatLogPanel.ReadFrom = _ => new ChatLogPage(1, 1, 1, 2000, []);
        ChatLogPanel.LogAvailable = () => true;
        ChatLogPanel.PutText = (_, _) => true;
        ChatLogPanel.CloseKeys = () =>
        {
            _closes++;
            return true;
        };
        ChatLogPanel.HistoryState = () => (_historyOn, 3);
        ChatLogPanel.ClearHistory = () =>
        {
            _clears++;
            return _clearWorks;
        };
        ChatSensitiveSync.Send = (prefix, names, all) =>
        {
            _sentNames.Add((prefix, names.ToArray(), all));
            return true;
        };
    }

    public void Dispose()
    {
        ChatLogPanel.ResetForTests();
        ChatSensitiveSync.ResetForTests();
    }

    private static UiNative.ChatCompletion Field(uint action) =>
        new() { Focused = 1, Field = 1, Revision = 7, Action = action, ListOpen = 1, X = 100, Y = 900, Width = 600, Height = 40 };

    private static void Key(uint action) => ChatLogPanel.Handle(action, 0, Field(action));

    // ---- the usage hint ----

    [Theory]
    [InlineData("/zone", "/zone create <name> [size]")]            // the command alone: its first usage line
    [InlineData("/zone delete", "/zone delete <name>")]            // a subcommand: its own line
    [InlineData("/zone de", "/zone delete <name>")]                // the word being completed
    [InlineData("/zone list", "/zone list")]
    [InlineData("/ZONE Create MyZone", "/zone create <name> [size]")]  // any case; a placeholder takes any word
    [InlineData("/area delete", "/zone delete <name>")]            // an alias
    [InlineData("/zone frobnicate", "/zone create <name> [size]")] // nothing fits: the first line
    [InlineData("/ping", "/ping")]                                  // no usage line: the name
    public void The_hint_shows_the_usage_line_that_fits_the_match(string line, string usage)
    {
        var hint = ChatCompletionHint.For(Index(), line);
        Assert.NotNull(hint);
        Assert.Equal(usage, hint.Value.Usage);
    }

    [Fact]
    public void The_hint_has_the_description_and_nothing_without_the_servers_list()
    {
        Assert.Equal("Manage zones", ChatCompletionHint.For(Index(), "/zone")!.Value.Description);
        Assert.Equal("", ChatCompletionHint.For(Index(), "/help")!.Value.Description);
        Assert.Null(ChatCompletionHint.For(null, "/zone"));               // a server without the list (vanilla, older Kiln)
        Assert.Null(ChatCompletionHint.For(Index(), "/nothing"));         // a command the list does not have (another loader's)
        Assert.Null(ChatCompletionHint.For(Index(), "/"));
        Assert.Null(ChatCompletionHint.For(Index(), "zone"));             // not a command line
        Assert.Null(ChatCompletionHint.For(Index("!"), "/zone"));         // the server's prefix is another
        Assert.Equal("!zone list", ChatCompletionHint.For(Index("!"), "!zone list")!.Value.Usage);
    }

    [Theory]
    [InlineData(3, -1, false, 2, 0)]   // the list just showed: the first match
    [InlineData(3, -1, true, 2, 2)]    // Tab is cycling: the chosen match
    [InlineData(3, 1, true, 2, 1)]     // the pointer over a match: that one
    [InlineData(3, 7, true, 9, 0)]     // out of range: the first
    [InlineData(0, -1, false, 0, -1)]  // no matches: none
    public void The_hint_follows_the_pointer_then_the_choice_then_the_first(int count, int hovered, bool active, int selected, int expected) =>
        Assert.Equal(expected, ChatCompletionPanel.HintIndex(count, hovered, active, selected));

    // ---- clear history ----

    [Fact]
    public void Clear_history_asks_first_and_forget_clears_only_the_history()
    {
        Key(ChatLogPanel.LogOpen);
        Assert.True(ChatLogPanel.HistoryOn);
        ChatLogPanel.AskClearHistory();
        Assert.True(ChatLogPanel.AskingHistory);
        Assert.Equal(0, _clears);                            // nothing until the answer
        ChatLogPanel.AnswerClearHistory(true);
        Assert.Equal(1, _clears);
        Assert.False(ChatLogPanel.AskingHistory);
        Assert.True(ChatLogPanel.HistoryClearedLately);       // the header says so for a moment
        _now += 2000;
        Assert.False(ChatLogPanel.HistoryClearedLately);
        Assert.True(ChatLogPanel.IsOpen);                     // the panel stays
        ChatLogPanel.AnswerClearHistory(true);                // no question up: nothing
        Assert.Equal(1, _clears);
    }

    [Fact]
    public void Keep_Esc_or_closing_answer_keep_and_Enter_does_nothing_while_asking()
    {
        Key(ChatLogPanel.LogOpen);
        ChatLogPanel.AskClearHistory();
        ChatLogPanel.AnswerClearHistory(false);
        Assert.False(ChatLogPanel.AskingHistory);
        ChatLogPanel.AskClearHistory();
        Key(ChatLogPanel.LogAccept);                          // Enter: no line into the field, the question stays
        Assert.True(ChatLogPanel.AskingHistory && ChatLogPanel.IsOpen);
        Key(ChatLogPanel.LogBack);                            // Esc / B: keep, the panel stays open
        Assert.False(ChatLogPanel.AskingHistory);
        Assert.True(ChatLogPanel.IsOpen);
        ChatLogPanel.AskClearHistory();
        Key(ChatLogPanel.LogClose);                           // the panel closing takes the question away
        Assert.False(ChatLogPanel.AskingHistory);
        Assert.Equal(0, _clears);
        Assert.False(ChatLogPanel.HistoryClearedLately);
    }

    [Fact]
    public void Without_the_chat_history_there_is_nothing_to_clear_and_a_refusal_says_nothing()
    {
        _historyOn = false;
        Key(ChatLogPanel.LogOpen);
        Assert.False(ChatLogPanel.HistoryOn);
        ChatLogPanel.AskClearHistory();
        Assert.False(ChatLogPanel.AskingHistory);
        Key(ChatLogPanel.LogClose);
        ChatLogPanel.AskClearHistory();                       // a closed panel asks nothing
        Assert.False(ChatLogPanel.AskingHistory);
        _historyOn = true;
        _clearWorks = false;                                  // an older kiln-ui.dll without the op
        Key(ChatLogPanel.LogOpen);
        ChatLogPanel.AskClearHistory();
        ChatLogPanel.AnswerClearHistory(true);
        Assert.Equal(1, _clears);
        Assert.False(ChatLogPanel.HistoryClearedLately);
    }

    [Fact]
    public void The_history_switch_is_read_when_the_panel_opens_and_then_once_a_second()
    {
        var reads = 0;
        ChatLogPanel.HistoryState = () => { reads++; return (_historyOn, 0); };
        Key(ChatLogPanel.LogOpen);
        _ = ChatLogPanel.HistoryOn;
        _ = ChatLogPanel.HistoryOn;
        Assert.Equal(1, reads);
        _now += 1000;
        _historyOn = false;
        Assert.False(ChatLogPanel.HistoryOn);
        Assert.Equal(2, reads);
    }

    [Fact]
    public void The_locales_have_the_new_words()
    {
        foreach (var key in new[] { "chat.log.history.clear", "chat.log.history.ask", "chat.log.history.forget", "chat.log.history.keep",
                     "chat.log.history.cleared" })
            Assert.NotEqual(key, KilnText.T(key));
    }

    // ---- sensitive commands to kiln.ui ----

    [Fact]
    public void The_servers_sensitive_names_reach_kiln_ui_once_per_change()
    {
        ChatSensitiveSync.Update(null);                       // nothing yet: kiln.ui starts with none, nothing to send
        Assert.Empty(_sentNames);
        ChatSensitiveSync.Update(Index("/", "login", "signin"));
        ChatSensitiveSync.Update(Index("/", "login", "signin"));  // the same list again: once
        Assert.Equal(["/\nlogin,signin"], Sent());
        ChatSensitiveSync.Update(Index("/"));                 // a list without sensitive commands: none
        ChatSensitiveSync.Update(null);                       // another server (the list forgotten): still none
        Assert.Equal(["/\nlogin,signin", "\n"], Sent());
        ChatSensitiveSync.Update(Index("!", "pin"));
        Assert.Equal(["/\nlogin,signin", "\n", "!\npin"], Sent());
    }

    [Fact]
    public void An_older_kiln_ui_refusing_the_names_is_not_asked_again_until_they_change()
    {
        var calls = 0;
        ChatSensitiveSync.Send = (_, _, _) => { calls++; return false; };
        ChatSensitiveSync.Update(Index("/", "login"));
        ChatSensitiveSync.Update(Index("/", "login"));
        Assert.Equal(1, calls);
        ChatSensitiveSync.Update(Index("/", "login", "pin"));
        Assert.Equal(2, calls);
    }

    [Fact]
    public void Op_9s_data_is_the_prefix_and_the_names_leaving_out_what_kiln_ui_would_refuse()
    {
        byte[] expected = [1, (byte)'/', 2, 0, 5, .. "login"u8.ToArray(), 3, .. "pin"u8.ToArray()];
        Assert.Equal(expected, ChatHistoryNative.Encode("/", ["login", "pin", "two words", "", new string('a', 49), "login"]));
        Assert.Equal(new byte[] { 0, 0, 0 }, ChatHistoryNative.Encode("", []));
        Assert.Equal(new byte[] { 0, 0, 0 }, ChatHistoryNative.Encode("123456789", ["login"]));  // a prefix over 8 bytes: none
    }

    // Review 12-06 (chat-extras-fix): the server's overflow flag (more sensitive names than message 3 carries) reaches
    // kiln.ui as bit 15 of op 9's count, with the prefix even without names; so does a list op 9 itself has to cut.
    [Fact]
    public void The_overflow_flag_reaches_kiln_ui_as_bit_15_of_op_9s_count()
    {
        ChatSensitiveSync.Update(Index("/", "login") with { SensitiveOverflow = true });
        ChatSensitiveSync.Update(Index("/", "login"));          // the flag gone: a change, sent again
        ChatSensitiveSync.Update(Index("!") with { SensitiveOverflow = true });  // the flag alone keeps the prefix
        Assert.Equal(["/\nlogin +all", "/\nlogin", "!\n +all"], Sent());
        byte[] expected = [1, (byte)'/', 1, 0x80, 5, .. "login"u8.ToArray()];
        Assert.Equal(expected, ChatHistoryNative.Encode("/", ["login"], all: true));
        Assert.Equal(new byte[] { 1, (byte)'!', 0, 0x80 }, ChatHistoryNative.Encode("!", [], all: true));
        var many = ChatHistoryNative.Encode("/", Enumerable.Range(0, 600).Select(i => "c" + i).ToArray());
        Assert.Equal(512 | 0x8000, many[2] | many[3] << 8);  // cut to 512 here: every command line is sensitive
    }

    // ---- the command list asked once per server ----

    [Fact]
    public void With_prefetch_a_new_server_is_asked_once_with_the_browser_closed()
    {
        var model = new CommandBrowserModel();
        var peer = new object();
        uint sent = 0;
        uint Ask() => ++sent;
        model.Update(peer, 1, CommandIndexLink.Connecting, false, 0, Ask, prefetch: true);
        Assert.Equal(0u, sent);                               // still joining
        model.Update(peer, 1, CommandIndexLink.Available, false, 10, Ask, prefetch: true);
        Assert.Equal(1u, sent);
        model.Update(peer, 1, CommandIndexLink.Available, false, 20, Ask, prefetch: true);
        Assert.Equal(1u, sent);                               // once
        model.Update(peer, 1, CommandIndexLink.Available, false, 5010, Ask, prefetch: true);
        Assert.Equal(2u, sent);                               // no answer in 5 s: one retry
        model.Update(peer, 1, CommandIndexLink.Available, false, 10020, Ask, prefetch: true);
        Assert.Equal(CommandIndexStatus.NoAnswer, model.Status);
        model.Update(peer, 1, CommandIndexLink.Available, false, 60000, Ask, prefetch: true);
        Assert.Equal(2u, sent);                               // then nothing more while closed
        model.Update(peer, 2, CommandIndexLink.Available, false, 60010, Ask, prefetch: true);
        Assert.Equal(3u, sent);                               // another world: asked again
        Assert.True(model.Receive(Index() with { Id = 3 }, 60020));
        model.Update(peer, 2, CommandIndexLink.Available, true, 60030, Ask, prefetch: true);
        Assert.Equal(3u, sent);                               // opening the browser uses the fresh answer
        model.Update(peer, 3, CommandIndexLink.Unsupported, false, 60040, Ask, prefetch: true);
        Assert.Equal(3u, sent);                               // a server without the list: never asked
        var closed = new CommandBrowserModel();
        closed.Update(peer, 1, CommandIndexLink.Available, false, 0, Ask);
        Assert.Equal(3u, sent);                               // without prefetch: as before, not until the browser opens
    }

    private string[] Sent() => _sentNames.Select(n => n.Prefix + "\n" + string.Join(",", n.Names) + (n.All ? " +all" : "")).ToArray();
}
