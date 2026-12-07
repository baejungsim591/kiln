// SPDX-License-Identifier: MIT
// kiln.internal.registry v7's four missing_* members (native/services/content/include/kiln_registry_host.h; Kiln-internal, this
// build's kiln-content.dll only), read by offset like ContentSync's balance_revision. They are the client's side of the "Missing
// mod item": kiln-content answers an item id this game lacks with Kiln's null item, and Kiln.Content tells the server which ids those
// are (MissingItemsMsg), and gives kiln-content the server's item index so each answer is built on the real item's kind.
using System.Runtime.InteropServices;

namespace Kiln;

internal static unsafe class MissingNative
{
    [StructLayout(LayoutKind.Explicit, Size = 136)]
    internal struct Table
    {
        [FieldOffset(0)] public uint Size;
        [FieldOffset(4)] public uint Version;
        [FieldOffset(104)] public delegate* unmanaged[Cdecl]<ulong> State;
        [FieldOffset(112)] public delegate* unmanaged[Cdecl]<NativeStr, int> Index;
        [FieldOffset(120)] public delegate* unmanaged[Cdecl]<int> Prepare;
        [FieldOffset(128)] public delegate* unmanaged[Cdecl]<uint*, uint, uint*, int> List;

        public const string Name = "kiln.internal.registry";
        public const uint Version7 = 7, SizeV7 = 136;
    }

    /// <summary>State bit 0: this client answers an unknown item id with the null item.</summary>
    internal const ulong Answering = 1;
    /// <summary>State bit 1: more ids lack than the report holds (<see cref="ContentSync.MissingItemsMsg.MaxMissing"/>).</summary>
    internal const ulong Overflow = 2;

    /// <summary>The table when this build's kiln-content.dll publishes v7 of its full size, else null (an older kiln-content.dll:
    /// no report, and the server hides every item the client lacks as before). Looked up at the client's tick, about once a second.</summary>
    private static Table* Find()
    {
        var t = (Table*)Backend.Current.Service(Table.Name, Table.Version7);
        return t != null && t->Version >= Table.Version7 && t->Size >= Table.SizeV7 && t->State != null && t->Index != null &&
               t->Prepare != null && t->List != null ? t : null;
    }

    internal static bool Available => Find() != null;

    /// <summary>The native state word: <see cref="Answering"/>, <see cref="Overflow"/> and the lacking set's generation in bits 32-63
    /// (0 until the set has been made once since the client world's registry answered). Null without the table.</summary>
    internal static ulong? State()
    {
        var t = Find();
        return t != null ? t->State() : null;
    }

    /// <summary>Asks kiln-content's client world step to bring the lacking set up to date (it does at most once a second).</summary>
    internal static void Prepare()
    {
        var t = Find();
        if (t != null) t->Prepare();
    }

    /// <summary>The server's "@kilnItems" document to kiln-content. False: no table, or kiln-content refused the text.</summary>
    internal static bool SetIndex(string json)
    {
        var t = Find();
        if (t == null) return false;
        using var s = new ContentNative.Utf8(json);
        return t->Index(s.Str) == ContentNative.Ok;
    }

    /// <summary>The lacking set, sorted and distinct, at most <see cref="ContentSync.MissingItemsMsg.MaxMissing"/> ids (empty without the table).</summary>
    internal static uint[] List()
    {
        var t = Find();
        if (t == null) return [];
        var ids = new uint[ContentSync.MissingItemsMsg.MaxMissing];
        uint count;
        int rc;
        fixed (uint* p = ids) rc = t->List(p, (uint)ids.Length, &count);
        return rc == ContentNative.Ok ? ids.AsSpan(0, (int)count).ToArray() : [];
    }
}
