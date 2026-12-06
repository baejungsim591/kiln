// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Admin.Tests;

/// <summary>An item_search hit (Ops.Items.cs): what the admin pages' item picker shows for an item. Since
/// 0.2.0-dev.31.34 a hit says the item's category, rarity, stack size and level range besides its id, names and
/// whether it is gear (docs/kiln/launcher/admin-protocol.md).</summary>
public sealed class ItemSearchTests
{
    private static readonly Dictionary<string, string> NoModNames = new(StringComparer.Ordinal);

    private static ItemInfo TestItem(uint id) => new(new ItemId(id), $"Weapon_{id}", $"Sword {id}", 1,
        ItemCategory.Weapons, ItemRarity.Rare, IsGear: true, LevelMin: 5, LevelMax: 12, EquipSlot: 3, Flags: 0, Guid: Guid.Empty);

    [Fact]
    public void Localized_ids_resolve_on_this_server_and_keep_the_normal_search_results()
    {
        var translated = TestItem(4000000000);
        var direct = TestItem(20);
        var mod = TestItem(30);
        var catalog = new[] { translated, direct, mod }.ToDictionary(i => i.Id);
        var lookedUp = new List<ItemId>();
        var hits = Ops.MergeItemSearch([direct, mod], JsonNode.Parse("[4000000000,20,4000000000,999]"),
            id => { lookedUp.Add(id); return catalog.GetValueOrDefault(id); });
        Assert.Equal(new[] { translated, direct, mod }, hits);
        Assert.Equal(new[] { translated.Id, direct.Id, new ItemId(999) }, lookedUp);
        Assert.Same(translated, hits[0]);
    }

    [Fact]
    public void Two_full_result_lists_keep_matches_from_both_sides_and_stay_bounded()
    {
        var text = Enumerable.Range(1, 50).Select(i => TestItem((uint)i)).ToList();
        var ids = new JsonArray(Enumerable.Range(101, 50).Select(i => (JsonNode?)JsonValue.Create((uint)i)).ToArray());
        var hits = Ops.MergeItemSearch(text, ids, id => TestItem(id.Value));
        Assert.Equal(50, hits.Count);
        Assert.Equal(new uint[] { 101, 1, 102, 2 }, hits.Take(4).Select(i => i.Id.Value));
        Assert.Same(text, Ops.MergeItemSearch(text, null, _ => throw new Exception("unexpected lookup")));
    }

    [Theory]
    [InlineData("{}")]
    [InlineData("[0]")]
    [InlineData("[-1]")]
    [InlineData("[4294967296]")]
    [InlineData("[\"1\"]")]
    public void Rejects_invalid_candidate_ids(string json)
    {
        Assert.Throws<AdminError>(() => Ops.MergeItemSearch([], JsonNode.Parse(json), _ => throw new Exception("unexpected lookup")));
    }

    [Fact]
    public void Rejects_an_oversized_candidate_list_before_lookups()
    {
        var ids = new JsonArray(Enumerable.Range(1, 51).Select(i => (JsonNode?)JsonValue.Create((uint)i)).ToArray());
        Assert.Throws<AdminError>(() => Ops.MergeItemSearch([], ids, _ => throw new Exception("unexpected lookup")));
    }

    [Fact]
    public void A_hit_says_what_a_picker_shows()
    {
        var sword = new ItemInfo(new ItemId(328060575), "Weapon_Sword_T2", "Iron Sword", 1, ItemCategory.Weapons, ItemRarity.Rare,
            IsGear: true, LevelMin: 5, LevelMax: 12, EquipSlot: 3, Flags: 0, Guid: Guid.Empty);
        var o = Ops.ItemHitJson(sword, NoModNames);
        Assert.Equal(328060575u, o["id"]!.GetValue<uint>());
        Assert.Equal("Iron Sword", o["name"]!.GetValue<string>());
        Assert.Equal("Weapon_Sword_T2", o["debug"]!.GetValue<string>());
        Assert.True(o["gear"]!.GetValue<bool>());
        Assert.Equal("Weapons", o["category"]!.GetValue<string>());
        Assert.Equal("Rare", o["rarity"]!.GetValue<string>());
        Assert.Equal(1, o["maxStack"]!.GetValue<int>());
        Assert.Equal(5, o["levelMin"]!.GetValue<int>());
        Assert.Equal(12, o["levelMax"]!.GetValue<int>());
        Assert.False(o["blueprint"]!.GetValue<bool>());
    }

    [Fact]
    public void A_stackable_item_a_mod_item_and_values_the_enums_do_not_name()
    {
        var logs = new ItemInfo(new ItemId(7), "Material_T1_Wood_Logs", "Wood Logs", 500, ItemCategory.Materials, ItemRarity.Common,
            IsGear: false, LevelMin: 0, LevelMax: 0, EquipSlot: 0, Flags: 0x8, Guid: Guid.Empty);
        var o = Ops.ItemHitJson(logs, NoModNames);
        Assert.False(o["gear"]!.GetValue<bool>());
        Assert.Equal("Materials", o["category"]!.GetValue<string>());
        Assert.Equal("Common", o["rarity"]!.GetValue<string>());
        Assert.Equal(500, o["maxStack"]!.GetValue<int>());
        Assert.True(o["blueprint"]!.GetValue<bool>());

        // a mod's item: the catalog Kiln ships does not know it, its definition's display name is what players see
        var shard = new ItemInfo(new ItemId(9), "Kiln_Sample_FrostShard", null, 20, ItemCategory.Materials, ItemRarity.Uncommon,
            IsGear: false, LevelMin: 0, LevelMax: 0, EquipSlot: 0, Flags: 0, Guid: Guid.Empty);
        var named = Ops.ItemHitJson(shard, new Dictionary<string, string> { ["Kiln_Sample_FrostShard"] = "Frost Shard" });
        Assert.Equal("Frost Shard", named["name"]!.GetValue<string>());
        Assert.Equal("Kiln_Sample_FrostShard", Ops.ItemHitJson(shard, NoModNames)["name"]!.GetValue<string>());

        // a category or rarity a game update added: its number as text, never a wrong name
        var odd = shard with { Category = (ItemCategory)14, Rarity = (ItemRarity)9 };
        var json = Ops.ItemHitJson(odd, NoModNames);
        Assert.Equal("14", json["category"]!.GetValue<string>());
        Assert.Equal("9", json["rarity"]!.GetValue<string>());
        Assert.IsType<JsonObject>(json);
    }
}
