// SPDX-License-Identifier: MIT
using System.Text;

namespace Kiln;

internal sealed record CommandIndexRequest(uint Id)
{
    internal static void Encode(CommandIndexRequest m, NetWriter w) => w.UInt32(m.Id);
    internal static CommandIndexRequest Decode(ref NetReader r)
    {
        var value = new CommandIndexRequest(r.UInt32());
        if (!r.End) throw new NetFormatException("command request trailing bytes");
        return value;
    }
}

internal sealed record CommandIndexArgument(string Name, string Kind, string Description, byte Flags, string Default, string[] Options);
internal sealed record CommandIndexEntry(string Name, string[] Aliases, string Description, string ModId, string ModName,
    string[] Usage, CommandIndexArgument[] Arguments);
internal sealed record CommandIndexReply(uint Id, bool Truncated, string Prefix, CommandIndexEntry[] Commands)
{
    /// <summary>The names and aliases of the sensitive commands (CommandRegistration.Sensitive) this player may use, typed
    /// after <see cref="Prefix"/>. Not part of message 2 (v1, unchanged): the server's Build fills it, message 3 carries it
    /// to a remote client just before the reply. Empty from a server older than 0.2.0-dev.32.24.</summary>
    internal string[] Sensitive { get; init; } = [];

    /// <summary>The player may use more sensitive commands than <see cref="Sensitive"/> holds (512, message 3's bound):
    /// the client treats every line after <see cref="Prefix"/> as sensitive (since the overflow flag, review 12-06).</summary>
    internal bool SensitiveOverflow { get; init; }

    internal static void Encode(CommandIndexReply m, NetWriter w)
    {
        // Validate and measure before writing anything, including an oversized but otherwise valid index.
        if (CommandIndexProtocol.Size(m) > CommandIndexProtocol.MaxBytes) throw new NetFormatException("command index budget");
        w.UInt32(m.Id).Byte(m.Truncated ? (byte)1 : (byte)0).String(m.Prefix).UInt16((ushort)m.Commands.Length);
        foreach (var c in m.Commands) CommandIndexProtocol.Write(c, w);
    }

    internal static CommandIndexReply Decode(ref NetReader r)
    {
        if (r.Remaining > CommandIndexProtocol.MaxBytes) throw new NetFormatException("command index budget");
        var id = r.UInt32();
        var flags = r.Byte();
        if (flags > 1) throw new NetFormatException("command index flags");
        var prefix = CommandIndexProtocol.ReadText(ref r, 8);
        var count = CommandIndexProtocol.Count(r.UInt16(), 512);
        var entries = new CommandIndexEntry[count];
        for (var i = 0; i < count; i++) entries[i] = CommandIndexProtocol.Read(ref r);
        if (!r.End) throw new NetFormatException("command index trailing bytes");
        return new(id, flags != 0, prefix, entries);
    }
}

/// <summary>kiln:commands message 3, server to client (since 0.2.0-dev.32.24, GitHub #44 leftovers): the sensitive commands of
/// the reply <see cref="Id"/>, sent just before that reply (message 2), only when there is one: u32 id, u16 count (at most
/// 512; bit 15 is the overflow flag), count x str name (1-48 bytes, no spaces or control characters). Additive within v1: a
/// client from before it has no handler for message 3 and the engine drops it unread; an older server never sends it.
/// <see cref="Overflow"/>: the player may use more than 512, these are the first 512 (sorted); the client then treats
/// every command line after the server's prefix as sensitive. A reader without the flag sees a count over 512 and refuses
/// the whole message.</summary>
internal sealed record CommandIndexSensitive(uint Id, string[] Names, bool Overflow = false)
{
    internal const ushort MessageId = 3;
    internal const int MaxNames = 512, MaxName = 48;
    private const ushort OverflowBit = 0x8000;  // kiln-game-value: not a game value: kiln:commands message 3's overflow flag (Kiln's own wire format)

    internal static bool Valid(string name) =>
        name.Length > 0 && !name.Any(c => char.IsControl(c) || char.IsWhiteSpace(c)) && Encoding.UTF8.GetByteCount(name) <= MaxName;

    internal static void Encode(CommandIndexSensitive m, NetWriter w)
    {
        if (m.Names.Length > MaxNames || !m.Names.All(Valid)) throw new NetFormatException("command sensitive names");
        w.UInt32(m.Id).UInt16((ushort)(m.Names.Length | (m.Overflow ? OverflowBit : 0)));
        foreach (var name in m.Names) w.String(name);
    }

    internal static CommandIndexSensitive Decode(ref NetReader r)
    {
        var id = r.UInt32();
        var count = r.UInt16();
        var names = new string[CommandIndexProtocol.Count(count & ~OverflowBit, MaxNames)];
        for (var i = 0; i < names.Length; i++)
        {
            names[i] = CommandIndexProtocol.ReadText(ref r, MaxName);
            if (!Valid(names[i])) throw new NetFormatException("command sensitive name");
        }
        // up to 3 zero bytes of the game transport's frame padding (kiln:chatlines' rule), nothing else
        if (r.Remaining > 3 || r.Rest().IndexOfAnyExcept((byte)0) >= 0) throw new NetFormatException("command sensitive trailing bytes");
        return new(id, names, (count & OverflowBit) != 0);
    }
}

internal static class CommandIndexProtocol
{
    internal const int MaxBytes = 64 * 1024;
    private static readonly UTF8Encoding Utf8 = new(false, true);
    internal static int Count(int count, int cap) => count <= cap ? count : throw new NetFormatException("command index count");
    internal static int TextSize(string text, int cap)
    {
        int n;
        try { n = Utf8.GetByteCount(text); }
        catch (EncoderFallbackException) { throw new NetFormatException("command index UTF-16"); }
        if (n > cap || text.Any(char.IsControl)) throw new NetFormatException("command index text");
        return n + (n < 128 ? 1 : 2);
    }
    internal static string ReadText(ref NetReader r, int cap)
    {
        // Read the byte length ourselves: NetReader.String uses replacement UTF-8 decoding.
        // Every string cap fits in two LEB128 bytes. Refuse overlong/noncanonical lengths as well as overflow.
        var first = r.Byte();
        var n = first & 0x7F;
        if ((first & 0x80) != 0)
        {
            var second = r.Byte();
            if (second is 0 or > 2) throw new NetFormatException("command index text length");
            n |= second << 7;
        }
        if (n > cap) throw new NetFormatException("command index text length");
        string text;
        try { text = Utf8.GetString(r.Raw((int)n)); }
        catch (DecoderFallbackException) { throw new NetFormatException("command index UTF-8"); }
        TextSize(text, cap);
        return text;
    }
    private static int StringsSize(string[] values, int count, int cap)
    {
        Count(values.Length, count);
        return 1 + values.Sum(s => TextSize(s, cap));
    }
    internal static int Size(CommandIndexEntry c)
    {
        Count(c.Arguments.Length, 16);
        var n = TextSize(c.Name, 48) + StringsSize(c.Aliases, 8, 48) + TextSize(c.Description, 256)
            + TextSize(c.ModId, 64) + TextSize(c.ModName, 64) + StringsSize(c.Usage, 12, 256) + 1;
        foreach (var a in c.Arguments)
        {
            if (a.Flags > 3) throw new NetFormatException("command argument flags");
            n += TextSize(a.Name, 48) + TextSize(a.Kind, 128) + TextSize(a.Description, 256) + 1
                + TextSize(a.Default, 64) + StringsSize(a.Options, 32, 48);
        }
        return n;
    }
    internal static int Size(CommandIndexReply r)
    {
        Count(r.Commands.Length, 512);
        return 7 + TextSize(r.Prefix, 8) + r.Commands.Sum(Size);
    }
    private static void Strings(string[] values, NetWriter w)
    {
        w.Byte((byte)values.Length);
        foreach (var text in values) w.String(text);
    }
    internal static void Write(CommandIndexEntry c, NetWriter w)
    {
        w.String(c.Name); Strings(c.Aliases, w);
        w.String(c.Description).String(c.ModId).String(c.ModName); Strings(c.Usage, w);
        w.Byte((byte)c.Arguments.Length);
        foreach (var a in c.Arguments)
        {
            w.String(a.Name).String(a.Kind).String(a.Description).Byte(a.Flags).String(a.Default);
            Strings(a.Options, w);
        }
    }
    private static string[] Strings(ref NetReader r, int count, int cap)
    {
        var values = new string[Count(r.Byte(), count)];
        for (var i = 0; i < values.Length; i++) values[i] = ReadText(ref r, cap);
        return values;
    }
    internal static CommandIndexEntry Read(ref NetReader r)
    {
        var name = ReadText(ref r, 48); var aliases = Strings(ref r, 8, 48);
        var description = ReadText(ref r, 256); var mod = ReadText(ref r, 64); var modName = ReadText(ref r, 64);
        var usage = Strings(ref r, 12, 256);
        var args = new CommandIndexArgument[Count(r.Byte(), 16)];
        for (var i = 0; i < args.Length; i++)
        {
            var arg = ReadText(ref r, 48); var kind = ReadText(ref r, 128); var desc = ReadText(ref r, 256);
            var flags = r.Byte();
            if (flags > 3) throw new NetFormatException("command argument flags");
            args[i] = new(arg, kind, desc, flags, ReadText(ref r, 64), Strings(ref r, 32, 48));
        }
        return new(name, aliases, description, mod, modName, usage, args);
    }

    // Mod text is untrusted. Replace controls/invalid surrogates and shorten only at scalar boundaries.
    internal static string Shorten(string? text, int cap, ref bool truncated)
    {
        text ??= "";
        var result = new StringBuilder();
        var bytes = 0;
        foreach (var rune in text.EnumerateRunes())
        {
            var safe = Rune.IsControl(rune) ? new Rune(' ') : rune;
            if (bytes + safe.Utf8SequenceLength > cap) break;
            result.Append(safe); bytes += safe.Utf8SequenceLength;
        }
        var value = result.ToString();
        truncated |= value != text;
        return value;
    }
}
