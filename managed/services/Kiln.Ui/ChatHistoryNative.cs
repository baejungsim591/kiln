// SPDX-License-Identifier: MIT
// GitHub #44 leftovers (0.2.0-dev.32.25): Kiln.Ui's side of kiln.ui's chat_lines ops 9-11 (native/services/ui/ui.h
// kChatLines*, chat_input_probe.cpp chat_history_io), past kiln_ui.h's 1-8 and kept out of the public header:
//  9 the server's sensitive commands (Kiln.Commands' CommandRegistration.Sensitive, from the server's command list:
//    kiln:commands message 3): kiln.ui keeps no line of them in the Up/Down chat history nor in the chat log, beside its
//    own built-in list (chat_sensitive.h: /login, /password, /register, /auth);
// 10 the chat history's state (on, and how many lines Up/Down has);
// 11 clear the chat history (the chat log panel's "Clear Up/Down history").
// ChatSensitiveSync keeps op 9 in step with the command list CommandBrowser holds for the server the player is on.
using System.Text;

namespace Kiln;

internal static unsafe class ChatHistoryNative
{
    internal const uint OpSensitive = 9, OpHistory = 10, OpHistoryClear = 11;
    internal const int MaxNames = 512, MaxName = 48, MaxPrefix = 8;

    /// <summary>kiln.ui has the chat_lines slot (a kiln-ui.dll with the game's chat in it).</summary>
    internal static bool Present => UiNativeChatLines.Slot != null;

    /// <summary>Op 9's data: u8 prefix byte count, the prefix, u16 count (bit 15: <paramref name="all"/>, the server's overflow
    /// flag, also set when more than 512 names are given), then (u8 byte count, name) each. A name op 9 cannot take (empty,
    /// over 48 bytes, a space or control character) is left out; a prefix it cannot take sends no names (the built-in list
    /// only).</summary>
    internal static byte[] Encode(string prefix, IReadOnlyList<string> names, bool all = false)
    {
        if (!Valid(prefix, MaxPrefix)) return [0, 0, 0];
        var valid = names.Where(n => n.Length > 0 && Valid(n, MaxName)).Distinct(StringComparer.Ordinal).Take(MaxNames + 1).ToArray();
        var kept = valid.Take(MaxNames).ToArray();
        all |= valid.Length > MaxNames;
        var data = new List<byte>(3 + prefix.Length + kept.Sum(n => 1 + Encoding.UTF8.GetByteCount(n)));
        var p = Encoding.UTF8.GetBytes(prefix);
        data.Add((byte)p.Length);
        data.AddRange(p);
        data.Add((byte)(kept.Length & 0xFF));
        data.Add((byte)((kept.Length >> 8) | (all ? 0x80 : 0)));
        foreach (var n in kept)
        {
            var b = Encoding.UTF8.GetBytes(n);
            data.Add((byte)b.Length);
            data.AddRange(b);
        }
        return data.ToArray();
    }

    private static bool Valid(string text, int maxBytes) =>
        !text.Any(c => char.IsControl(c) || char.IsWhiteSpace(c) || char.IsSurrogate(c)) && Encoding.UTF8.GetByteCount(text) <= maxBytes;

    /// <summary>Hands kiln.ui the server's sensitive commands (an empty list: none, the built-in list only; <paramref
    /// name="all"/>: the overflow flag, every command line after the prefix). False without the op (an older kiln-ui.dll)
    /// or when it refused the list. Any thread.</summary>
    internal static bool SetSensitive(string prefix, IReadOnlyList<string> names, bool all)
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return false;
        var data = Encode(prefix, names, all);
        fixed (byte* p = data)
        {
            var io = new UiNativeChatLines.ChatLines
            {
                Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpSensitive, DataLen = (uint)data.Length, Data = p,
            };
            return f(&io) == UiNative.Ok;
        }
    }

    /// <summary>The chat history now: on (kiln.json ui.chatHistory) and the lines Up/Down has; null without the op.</summary>
    internal static (bool On, int Lines)? State()
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return null;
        var io = new UiNativeChatLines.ChatLines { Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpHistory };
        if (f(&io) != UiNative.Ok) return null;
        return (io.Flags != 0, (int)Math.Min(io.Changes, int.MaxValue));
    }

    /// <summary>Forgets every line of the chat history (Up/Down, Ctrl+R, chat-history.json); false without the op. The
    /// chat log is not touched.</summary>
    internal static bool Clear()
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return false;
        var io = new UiNativeChatLines.ChatLines { Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpHistoryClear };
        return f(&io) == UiNative.Ok;
    }
}

/// <summary>Keeps kiln.ui's sensitive commands (op 9) in step with the command list of the server the player is on
/// (<see cref="CommandBrowser.Model"/>): its names once it answers, none on another server or none at all (an older server,
/// a vanilla one: kiln.ui's built-in list only). Render thread (CommandBrowser.Update).</summary>
internal static class ChatSensitiveSync
{
    internal static Func<string, IReadOnlyList<string>, bool, bool> Send = ChatHistoryNative.SetSensitive;
    private const string None = "\n";  // no server names: what kiln.ui starts with
    private static string? _sent = None, _refused;

    internal static void Update(CommandIndexReply? reply)
    {
        var prefix = reply?.Prefix ?? "";
        IReadOnlyList<string> names = reply?.Sensitive ?? [];
        var all = reply?.SensitiveOverflow ?? false;
        if (names.Count == 0 && !all) prefix = "";
        var key = prefix + "\n" + string.Join("\n", names) + (all ? "\n\n" : "");
        if (key == _sent || key == _refused) return;
        if (Send(prefix, names, all)) { _sent = key; _refused = null; }
        else _refused = key;  // an older kiln-ui.dll: not again until the list changes
    }

    internal static void ResetForTests()
    {
        _sent = None;
        _refused = null;
        Send = ChatHistoryNative.SetSensitive;
    }
}
