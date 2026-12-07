// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>Kiln's universal null item, "Missing mod item" (debug name Kiln_Unknown_Item since dev.29): an item defined by
/// kiln-content on every client and server before any mod's content, on a game sword's record, inert, with Kiln's icon. A Kiln
/// client answers each item id it lacks with a copy of it, so a slot a mod's item sits in shows this instead of an error or an
/// empty slot. It is in every world's item registry and in no list: <see cref="ItemCatalog"/> skips it, so
/// <c>Items.All</c>, <c>Items.Get</c>, <c>Items.Lookup</c>, the creative menu and the item pickers never show it, and the item
/// remap does not count it a game item. Internal: no public API. The id is FNV-1a of the GUID's 16 bytes in the game's order;
/// native kiln-content's <c>kNullItemId</c> is the same number (each side's tests pin it to the GUID).</summary>
internal static class MissingItem
{
    /// <summary>The item's GUID.</summary>
    internal const string Guid = "c7d9a1e4-52b6-4f08-93ad-6e1f0b7c24d8";

    /// <summary>The item's id: FNV-1a of <see cref="Guid"/> (<c>new Guid(...).ToByteArray()</c> is the game's byte order).</summary>
    internal const uint Id = 0x851DDCEB;

    /// <summary>The item's debug name.</summary>
    internal const string Name = "Kiln_Unknown_Item";
}
