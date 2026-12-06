// SPDX-License-Identifier: MIT
// Clickable rich lines, the client's actions (GitHub #44 phase 3, DESIGN 4.2; WIRE-DECISIONS.md "Phase 3"). Each RichLine
// kiln:chatlines delivers is also decoded here (ChatLinesBridge.Deliver) for its click actions, kept per server link like
// kiln.ui's own cache (512 lines, 10 minutes). The chat overlay (lane chat-click-native: line rectangles, highlight) asks
// For(tag2) what a line offers and shows it at once in the line's choices list (ChatActionPopup, 0.2.0-dev.32.13: no
// "Click for N choices" hint any more), and calls Click(tag2, x, y) when the player clicks the line: one action runs at
// once; with several the list stays open and takes the keyboard (Up/Down, Tab, Enter, Esc). What each kind does:
//   run, callback: a Click to the server that sent the line (it runs only what it issued; 4 a second here as there);
//   suggest: the text into the focused chat field (the field's replace op with its revision check);
//   copy: the clipboard; url: Client.OpenUrl's Open/Copy/Cancel dialog (https only, the host shown), unless the player
//   turned links off (kiln.json "ui": {"chatLinks": false}); internal "commands": the Kiln menu on Commands.
// Nothing runs without the player's click, and no chat text is logged.
using System.Text;
using System.Text.Json;

namespace Kiln;

/// <summary>One thing clicking a line can do: its wire index and kind, a short label (its row in the line's choices list)
/// and what it does in words (the row's second part).</summary>
internal sealed record ChatLineAction(int Index, byte Kind, string Value, string Label, string Hint);

internal static class ChatLineActions
{
    internal const int MaxLines = 512, ClicksPerSecond = 4, MaxLabelChars = 40;
    internal const long KeepMs = 10 * 60 * 1000;
    internal const byte Run = 0, Suggest = 1, Copy = 2, Url = 3, Callback = 4, Internal = 5;

    private sealed record Line(object? Link, ChatLineAction[] Actions, long At);

    private static readonly object Gate = new();
    private static readonly Dictionary<uint, Line> Lines = new();
    private static readonly Queue<uint> Order = new();
    private static readonly Queue<long> Clicks = new();
    private static uint _generation;
    internal static uint Generation { get { lock (Gate) return _generation; } }

    // ---- seams (tests replace them) ----
    internal static Func<long> Now = static () => Environment.TickCount64;
    internal static Func<object?, uint, byte, bool> SendClick = ChatLinesNetwork.SendClick;
    internal static Func<string, bool> SuggestText = SuggestIntoField;
    internal static Func<string, bool> CopyText = ClipboardText.Set;
    internal static Func<string, bool> OpenUrl = static url =>
    {
        _ = Client.OpenUrl(url);  // the dialog answers later; the click's part is done
        return true;
    };
    internal static Func<bool> OpenCommands = static () =>
    {
        CommandBrowser.OpenMenu();
        return true;
    };
    internal static Func<bool> LinksOn = ChatLinksSetting.On;

    /// <summary>A RichLine body kiln.ui took for server link generation <paramref name="generation"/> (ChatLinesBridge):
    /// its click actions are kept. A body that does not decode or has no actions keeps nothing. Any thread.</summary>
    internal static void Remember(object? link, uint generation, ReadOnlySpan<byte> body)
    {
        ChatRichLine line;
        ClickAction[] actions;
        try { line = ChatLinesCodec.Read(body, out actions); }
        catch (Exception e) when (e is NetFormatException or ArgumentException or FormatException) { return; }
        if (actions.Length == 0) return;
        var list = new ChatLineAction[actions.Length];
        for (var i = 0; i < actions.Length; i++)
            list[i] = Describe(i, actions[i], LabelOf(line.Root, actions[i]));
        var now = Now();
        lock (Gate)
        {
            if (generation != _generation) Clear(generation);
            if (!Lines.ContainsKey(line.Id)) Order.Enqueue(line.Id);
            Lines[line.Id] = new Line(link, list, now);
            while (Order.Count > MaxLines) Lines.Remove(Order.Dequeue());
        }
    }

    /// <summary>A new server link (a connect, a disconnect, another world): every kept line goes.</summary>
    internal static void Retire(uint generation)
    {
        lock (Gate) Clear(generation);
        ChatActionPopup.Close();
    }

    private static void Clear(uint generation)
    {
        _generation = generation;
        Lines.Clear();
        Order.Clear();
    }

    /// <summary>What clicking the line with tag2 <paramref name="tag2"/> can do now, in wire order; null when it is not a
    /// kept Kiln line or offers nothing (links off hide its links). Render thread (any thread is safe).</summary>
    internal static IReadOnlyList<ChatLineAction>? For(uint tag2)
    {
        if ((tag2 & 0x80000000u) == 0) return null;
        Line? line;
        lock (Gate)
        {
            if (!Lines.TryGetValue(tag2, out line)) return null;
            if (Now() - line.At >= KeepMs)
            {
                Lines.Remove(tag2);
                return null;
            }
        }
        var links = line.Actions.Any(a => a.Kind == Url) && LinksOn();
        var shown = line.Actions.Where(a => Usable(a) && (a.Kind != Url || links)).ToList();
        return shown.Count == 0 ? null : shown;
    }

    /// <summary>The player clicked the line with tag2 <paramref name="tag2"/> at (<paramref name="x"/>, <paramref name="y"/>)
    /// pixels: its one action runs, or for several its choices list (shown already while the pointer is over the line)
    /// stays open and takes the keyboard. False: nothing to do. Render thread.</summary>
    internal static bool Click(uint tag2, float x, float y)
    {
        if (For(tag2) is not { } actions) return false;
        if (actions.Count == 1)
        {
            ChatActionPopup.Close();
            return Activate(tag2, actions[0].Index);
        }
        ChatActionPopup.Open(tag2, actions, x, y);
        return true;
    }

    /// <summary>As <see cref="Click(uint, float, float)"/>, from an overlay that has the chat field's snapshot already
    /// (a suggest action reads it again itself, right before replacing).</summary>
    internal static bool Click(uint tag2, float x, float y, in UiNative.ChatCompletion field, string fieldText) => Click(tag2, x, y);

    /// <summary>Runs action <paramref name="index"/> (wire order) of line <paramref name="tag2"/>, under the rules of its kind.</summary>
    internal static bool Activate(uint tag2, int index, uint? generation = null, ClickAction? expected = null)
    {
        ChatLineAction action;
        object? link;
        lock (Gate)
        {
            // Scrollback can still show an old page while a new server reuses an id. Check the generation and the saved
            // action together with choosing its link, not in a separate read before Activate.
            if (generation is { } g && g != _generation) return false;
            if (For(tag2)?.FirstOrDefault(a => a.Index == index) is not { } kept) return false;
            if (expected is not null && (kept.Kind != expected.WireKind || kept.Value != expected.Value)) return false;
            action = kept;
            link = Lines.TryGetValue(tag2, out var line) ? line.Link : null;
        }
        switch (action.Kind)
        {
            case Run or Callback:
                if (!TakeClick()) return false;
                return SendClick(link, tag2, (byte)index);
            case Suggest:
                return SuggestText(action.Value);
            case Copy:
                return CopyText(action.Value);
            case Url:
                return LinksOn() && OpenUrl(action.Value);
            case Internal:
                return action.Value == "commands" && OpenCommands();
            default:
                return false;
        }
    }

    // 4 server clicks a second from this client (the server drops more anyway)
    private static bool TakeClick()
    {
        var now = Now();
        lock (Gate)
        {
            while (Clicks.Count > 0 && now - Clicks.Peek() >= 1000) Clicks.Dequeue();
            if (Clicks.Count >= ClicksPerSecond) return false;
            Clicks.Enqueue(now);
            return true;
        }
    }

    // kinds this client knows; an internal action only with a value it knows; links only of Client.OpenUrl's rules
    private static bool Usable(ChatLineAction a) => a.Kind switch
    {
        Run or Callback or Copy => true,
        Suggest => Encoding.UTF8.GetByteCount(a.Value) <= 256,  // the chat field's replace op takes 256 bytes
        Url => UrlRules.Problem(a.Value) is null && a.Value.StartsWith("https://", StringComparison.OrdinalIgnoreCase),
        Internal => a.Value == "commands",
        _ => false,
    };

    private static ChatLineAction Describe(int index, ClickAction a, string label)
    {
        var value = a.Value;
        var (fallback, hint) = a.WireKind switch
        {
            Run => ("chat.click.label.run", KilnText.T("chat.click.run", value)),
            Suggest => ("chat.click.label.suggest", KilnText.T("chat.click.suggest", value)),
            Copy => ("chat.click.label.copy", KilnText.T("chat.click.copy")),
            Url => ("chat.click.label.url", KilnText.T("chat.click.url", HostOf(value))),
            Internal => ("chat.click.label.commands", KilnText.T("chat.click.commands")),
            _ => ("chat.click.label.callback", ""),
        };
        var shown = label.Length > 0 ? label : KilnText.T(fallback);
        if (a.WireKind == Callback) hint = KilnText.T("chat.click.callback", shown);
        return new ChatLineAction(index, a.WireKind, value, shown, hint);
    }

    private static string HostOf(string url)
    {
        try { return UrlRules.Problem(url) is null ? UrlRules.HostOf(url) : "?"; }
        catch (UriFormatException) { return "?"; }
    }

    /// <summary>The text of the first piece that carries <paramref name="action"/> (with its children that have no action of
    /// their own), trimmed and cut:
    /// "[next >]", "Teleport". Empty when that piece has no text (an image).</summary>
    internal static string LabelOf(ChatText root, ClickAction action)
    {
        var carrier = Find(root, action);
        if (carrier is null) return "";
        var sb = new StringBuilder();
        LabelText(carrier, action, sb);
        var text = sb.ToString().Trim();
        if (text.Length <= MaxLabelChars) return text;
        var n = MaxLabelChars - 3;
        if (char.IsHighSurrogate(text[n - 1])) n--;
        return text[..n] + "...";
    }

    // the piece's own text and its children's, leaving out children that carry another action of their own
    private static void LabelText(ChatText t, ClickAction action, StringBuilder sb)
    {
        if (t.Click is { } own && !ReferenceEquals(own, action)) return;
        switch (t.Kind)
        {
            case TextKind.Key: sb.Append('[').Append(ChatText.KeyFallback(t.Content)).Append(']'); break;
            case TextKind.Image: break;
            default: sb.Append(t.Content); break;
        }
        foreach (var c in t.Children) LabelText(c, action, sb);
    }

    private static ChatText? Find(ChatText t, ClickAction action)
    {
        if (ReferenceEquals(t.Click, action)) return t;
        foreach (var c in t.Children)
            if (Find(c, action) is { } hit) return hit;
        return null;
    }

    // suggest: the focused field's text replaced, on the native side's revision check (the op the command browser's Use takes)
    private static bool SuggestIntoField(string text)
    {
        if (UiNative.ChatInput() is not { } input || input.Focused == 0) return false;
        return UiNative.ChatReplace(input, UiNative.ChatText(input), text);
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            Clear(0);
            Clicks.Clear();
        }
        Now = static () => Environment.TickCount64;
        SendClick = ChatLinesNetwork.SendClick;
        SuggestText = SuggestIntoField;
        CopyText = ClipboardText.Set;
        OpenUrl = static url =>
        {
            _ = Client.OpenUrl(url);
            return true;
        };
        OpenCommands = static () =>
        {
            CommandBrowser.OpenMenu();
            return true;
        };
        LinksOn = ChatLinksSetting.On;
        ChatActionPopup.ResetForTests();
    }
}

/// <summary>The chat overlay's view of <see cref="ChatLineActions"/> (lane chat-click-native's <see cref="IChatLineActions"/>,
/// set as <see cref="ChatLineOverlay.Actions"/> when Kiln's UI starts): a line's choices are <see cref="ChatLineActions.For"/>
/// (shown as its choices list while the pointer is over it), a click is ChatLineActions.Click (one action runs, several keep
/// the list open with the keyboard). A line For has nothing for (not kept, expired, links off with only links) has no
/// choices, so the overlay leaves the mouse to the game over it.</summary>
internal sealed class ChatLineActionsOverlay : IChatLineActions
{
    internal static readonly ChatLineActionsOverlay Instance = new();

    public IReadOnlyList<ChatLineAction>? Choices(uint tag2) => ChatLineActions.For(tag2);

    public void Click(uint tag2, float x, float y, in UiNative.ChatCompletion field, string fieldText) =>
        ChatLineActions.Click(tag2, x, y, field, fieldText);
}

/// <summary>The player's switch for links in chat lines: kiln.json <c>"ui": {"chatLinks": false}</c> turns them off; on by
/// default (each link asks first: Client.OpenUrl's dialog). Read again when kiln.json changes (looked at once a second).</summary>
internal static class ChatLinksSetting
{
    private static readonly object Gate = new();
    private static bool _on = true;
    private static long _lookedAt = long.MinValue;
    private static DateTime _stamp;

    /// <summary>Tests: kiln.json somewhere else.</summary>
    internal static string? PathOverride;

    internal static bool On()
    {
        var now = Environment.TickCount64;
        lock (Gate)
        {
            if (_lookedAt != long.MinValue && now - _lookedAt < 1000) return _on;
            _lookedAt = now;
            var path = PathOverride ?? PlayerLook.KilnJson;
            try
            {
                var stamp = File.Exists(path) ? File.GetLastWriteTimeUtc(path) : DateTime.MinValue;
                if (stamp == _stamp) return _on;
                _stamp = stamp;
                _on = stamp == DateTime.MinValue || Parse(File.ReadAllText(path));
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            return _on;
        }
    }

    /// <summary>The switch in a kiln.json text: false only for <c>"ui": {"chatLinks": false}</c>.</summary>
    internal static bool Parse(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            return !(doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("ui", out var ui) &&
                     ui.ValueKind == JsonValueKind.Object && ui.TryGetProperty("chatLinks", out var v) && v.ValueKind == JsonValueKind.False);
        }
        catch (JsonException) { return true; }
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            _on = true;
            _lookedAt = long.MinValue;
            _stamp = default;
        }
        PathOverride = null;
    }
}
