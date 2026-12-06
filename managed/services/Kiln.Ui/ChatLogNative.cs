// SPDX-License-Identifier: MIT
// GitHub #44 phase 4, slice S4.1 (lane chat-click-native): Kiln.Ui's reader of kiln.ui's chat log, the scrollback's store
// (native/services/ui/chat_log.h; DESIGN.md 5). kiln.ui keeps the last 200-10000 lines of the game's chat (kiln.json
// "ui": {"chatLogLines": N}, default 2000) in the game's memory only, with a separator where the server or world
// changed, the speakers' names, the text the game drew for its own notices, and the RichLine of each Kiln line. The
// scrollback panel (slice S4.2) pages through it with Read and empties it with Clear. Nothing here is logged or saved.
using System.Buffers.Binary;
using System.Text;

namespace Kiln;

/// <summary>One line of the chat log (kiln_ui.h KilnUiChatLogRecord). <see cref="Rich"/> is the line's RichLine body
/// (kiln:chatlines message 2 after its id: ChatLinesCodec.Read decodes it) or empty.</summary>
internal sealed record ChatLogRecord(uint Seq, bool Separator, byte Type, byte Flags, uint Tag1, uint Tag2, DateTimeOffset Time,
                                     string Text, string Name, string Drawn, byte[] Rich)
{
    internal const byte Own = 1, Named = 2, DrawnFlag = 4, Local = 8, RichFlag = 16;
    internal bool IsOwn => (Flags & Own) != 0;
    internal bool HasName => (Flags & Named) != 0;
    internal bool HasDrawn => (Flags & DrawnFlag) != 0;
    /// <summary>A player's line (text, emote, death, ping): spoken by <see cref="Name"/>.</summary>
    internal bool Spoken => !Separator && Type <= 3;
}

/// <summary>A page of the log: <see cref="First"/> the oldest line kept, <see cref="Next"/> the sequence number the next
/// line gets (read from it for what came since), <see cref="Generation"/> moves when the log is cleared.</summary>
internal sealed record ChatLogPage(uint First, uint Next, uint Generation, uint Capacity, IReadOnlyList<ChatLogRecord> Records);

internal static unsafe class ChatLogNative
{
    internal const uint OpRead = 6, OpClear = 7;
    internal const int PageHeader = 32, RecordHeader = 32;
    /// <summary>The read buffer: the largest record (32 + 1024 + 256 + 1024 + 16384 bytes) fits with room for many small ones.</summary>
    internal const int BufferBytes = 64 * 1024;
    private static readonly UTF8Encoding Utf8 = new(false, false);

    /// <summary>The lines from sequence number <paramref name="from"/> on (older than the oldest kept: from the oldest), as
    /// many as one buffer holds; null: no chat log (off, or a kiln.ui without it). Any thread.</summary>
    internal static ChatLogPage? Read(uint from)
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return null;
        var buffer = new byte[BufferBytes];
        fixed (byte* p = buffer)
        {
            var io = new UiNativeChatLines.ChatLines
            {
                Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpRead, Link = from, DataLen = (uint)buffer.Length, Data = p,
            };
            if (f(&io) != UiNative.Ok) return null;
        }
        return Parse(buffer);
    }

    /// <summary>Every line from <paramref name="from"/> on, page after page (at most <paramref name="maxPages"/>).</summary>
    internal static ChatLogPage? ReadAll(uint from = 0, int maxPages = 1024)
    {
        var first = Read(from);
        if (first is null) return null;
        var records = new List<ChatLogRecord>(first.Records);
        var page = first;
        for (var i = 1; i < maxPages && page.Records.Count > 0 && page.Records[^1].Seq + 1 < page.Next; i++)
        {
            var next = Read(page.Records[^1].Seq + 1);
            if (next is null || next.Generation != first.Generation) break;
            records.AddRange(next.Records);
            page = next;
        }
        return page with { Records = records, First = first.First };
    }

    /// <summary>kiln.ui keeps a chat log (ui.chatLog on, a build with chat.ui.log): a page header only, no lines read.</summary>
    internal static bool Available()
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return false;
        var header = stackalloc byte[PageHeader];
        var io = new UiNativeChatLines.ChatLines
        {
            Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpRead, Link = uint.MaxValue, DataLen = PageHeader, Data = header,
        };
        return f(&io) == UiNative.Ok;
    }

    /// <summary>Empties the log (the panel's Clear); false without one.</summary>
    internal static bool Clear()
    {
        var f = UiNativeChatLines.Slot;
        if (f == null) return false;
        var io = new UiNativeChatLines.ChatLines { Size = (uint)sizeof(UiNativeChatLines.ChatLines), Operation = OpClear };
        return f(&io) == UiNative.Ok;
    }

    /// <summary>A page as kiln.ui writes it; null when malformed (a size or a count past the buffer).</summary>
    internal static ChatLogPage? Parse(ReadOnlySpan<byte> b)
    {
        if (b.Length < PageHeader) return null;
        var header = U32(b, 0);
        var count = U32(b, 4);
        var bytes = U32(b, 24);
        if (header != PageHeader || bytes > b.Length - PageHeader || count > bytes / RecordHeader) return null;
        var records = new List<ChatLogRecord>((int)count);
        var at = PageHeader;
        var end = PageHeader + (int)bytes;
        for (var i = 0u; i < count; i++)
        {
            if (end - at < RecordHeader) return null;
            var r = b.Slice(at, RecordHeader);
            int text = U16(r, 24), name = U16(r, 26), drawn = U16(r, 28), rich = U16(r, 30);
            var size = RecordHeader + text + name + drawn + rich;
            if (size > end - at) return null;
            var q = b.Slice(at + RecordHeader);
            var time = BinaryPrimitives.ReadUInt64LittleEndian(r[16..]);
            records.Add(new ChatLogRecord(
                U32(r, 0), r[4] == 1, r[5], r[6], U32(r, 8), U32(r, 12),
                DateTimeOffset.FromUnixTimeMilliseconds((long)Math.Min(time, 253402300799999UL)),
                Utf8.GetString(q[..text]), Utf8.GetString(q.Slice(text, name)), Utf8.GetString(q.Slice(text + name, drawn)),
                q.Slice(text + name + drawn, rich).ToArray()));
            at += (size + 7) & ~7;
        }
        return new ChatLogPage(U32(b, 8), U32(b, 12), U32(b, 16), U32(b, 20), records);
    }

    private static uint U32(ReadOnlySpan<byte> s, int at) => BinaryPrimitives.ReadUInt32LittleEndian(s[at..]);
    private static int U16(ReadOnlySpan<byte> s, int at) => BinaryPrimitives.ReadUInt16LittleEndian(s[at..]);
}
