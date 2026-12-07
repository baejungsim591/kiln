// SPDX-License-Identifier: MIT
// Kiln's universal null item ("Missing mod item", Kiln_Unknown_Item): it is in every world's registry and in no list. The
// catalog skips it, so Items.All, Items.Get, Items.Lookup and everything built on them (the creative menu, the pickers, the
// item remap's list of game ids) never hold it, and its id is FNV-1a of its GUID (native kiln-content pins the same number).
using System.Reflection;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln;

[Collection("items table")]
public sealed unsafe class MissingItemTests : IDisposable
{
    private const uint Sword = 0x5A0D0001, Bow = 0x5A0D0002;

    private static readonly string[] CatalogFields = ["_all", "_byId", "_byName", "_byNameCi", "_byDisplay", "_loadedCount", "_rowsRevision"];
    private readonly (FieldInfo Field, object? Value)[] _before = typeof(ItemCatalog).GetFields(BindingFlags.Static | BindingFlags.NonPublic)
        .Where(f => CatalogFields.Contains(f.Name)).Select(f => (f, f.GetValue(null))).ToArray();
    private ItemsNative.Table* _table;

    public void Dispose()
    {
        foreach (var (field, value) in _before) field.SetValue(null, value);
        if (_table != null) NativeMemory.Free(_table);
    }

    private static readonly (uint Id, string Name, nint Text)[] Rows =
    [
        (Sword, "Weapon_T1_1H_SwordEpic_01", Marshal.StringToCoTaskMemUTF8("Weapon_T1_1H_SwordEpic_01")),
        (MissingItem.Id, MissingItem.Name, Marshal.StringToCoTaskMemUTF8(MissingItem.Name)),
        (Bow, "Weapon_T1_2H_Bow_01", Marshal.StringToCoTaskMemUTF8("Weapon_T1_2H_Bow_01")),
    ];

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static uint ItemCount() => (uint)Rows.Length;

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static int ItemAt(uint index, ItemsNative.ItemInfo* info)
    {
        if (index >= Rows.Length) return ItemsNative.NotFound;
        var (id, name, text) = Rows[index];
        info->Id = id;
        info->MaxStack = 1;
        var at = (byte*)info + (int)Marshal.OffsetOf<ItemsNative.ItemInfo>("Name");
        *(nint*)at = text;
        ((nuint*)at)[1] = (nuint)System.Text.Encoding.UTF8.GetByteCount(name);
        return ItemsNative.Ok;
    }

    private ItemsNative.Table* Table()
    {
        _table = (ItemsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(ItemsNative.Table));
        ((uint*)_table)[0] = (uint)sizeof(ItemsNative.Table);
        ((uint*)_table)[1] = 1;
        _table->ItemCount = &ItemCount;
        _table->ItemAt = &ItemAt;
        typeof(ItemCatalog).GetField("_loadedCount", BindingFlags.Static | BindingFlags.NonPublic)!.SetValue(null, 0u);  // read it again
        return _table;
    }

    [Fact]
    public void The_id_is_FNV_1a_of_the_GUID_in_the_games_byte_order()
    {
        var hash = 2166136261u;
        foreach (var b in Guid.Parse(MissingItem.Guid).ToByteArray()) hash = (hash ^ b) * 16777619u;
        Assert.Equal(MissingItem.Id, hash);
        Assert.Equal(0x851DDCEBu, MissingItem.Id);
        Assert.Equal("Kiln_Unknown_Item", MissingItem.Name);
    }

    [Fact]
    public void The_catalog_does_not_hold_it()
    {
        var t = Table();
        var all = ItemCatalog.Load(t);
        Assert.Equal([Sword, Bow], all.Select(i => i.Id.Value).Order());             // the registry had three: the null item is no list item
        Assert.DoesNotContain(all, i => i.Id.Value == MissingItem.Id || i.Name == MissingItem.Name);
        Assert.Null(ItemCatalog.Get(t, new ItemId(MissingItem.Id)));
        Assert.Null(ItemCatalog.Lookup(t, MissingItem.Name));
        Assert.Null(ItemCatalog.Lookup(t, "kiln_unknown_item"));
        Assert.Null(ItemCatalog.Lookup(t, "0x851ddceb"));
        Assert.Null(ItemCatalog.Lookup(t, "0X851DDCEB"));
        Assert.Null(ItemCatalog.Lookup(t, MissingItem.Id.ToString()));
        Assert.Empty(ItemCatalog.Search(t, "Unknown", 10));
        Assert.NotNull(ItemCatalog.Get(t, new ItemId(Sword)));                       // the others are as before
        Assert.Equal(Bow, ItemCatalog.Lookup(t, "Weapon_T1_2H_Bow_01")!.Id.Value);
    }
}
