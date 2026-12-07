// SPDX-License-Identifier: MIT
// The item remap's list of game ids (ItemRemap.GameIds) and Kiln's null item ("Missing mod item", MissingItem.Id): it is in
// every registry and in no list, so it is no game id. A look-alike is never it, and where the remap has no look-alike, its
// fail-closed path empties the slot.
using Kiln;
using Xunit;

namespace ReplicationTests;

public sealed class RemapNullItemTests
{
    private static ItemInfo Info(uint id, string name) =>
        new(new ItemId(id), name, null, 100, ItemCategory.Materials, ItemRarity.Common, false, 1, 1, 0, 0, default);

    [Fact]
    public void The_null_item_is_no_game_id()
    {
        ItemInfo[] all = [Info(30, "Material_T1_Sand"), Info(MissingItem.Id, MissingItem.Name), Info(10, "Material_T1_Wood"), Info(0, "None"), Info(20, "Kiln_Only"), Info(10, "Material_T1_Wood")];
        Assert.Equal([10u, 30u], ItemRemap.GameIds(all, new HashSet<uint> { 20 }));  // not 0, not the Kiln-only item, not the null item, once each
        Assert.Equal([10u, 20u, 30u], ItemRemap.GameIds(all, new HashSet<uint>()));
        Assert.DoesNotContain(MissingItem.Id, ItemRemap.GameIds(all, new HashSet<uint>()));
    }

    [Fact]
    public void Its_id_is_FNV_1a_of_its_GUID()
    {
        var hash = 2166136261u;
        foreach (var b in Guid.Parse(MissingItem.Guid).ToByteArray()) hash = (hash ^ b) * 16777619u;
        Assert.Equal(MissingItem.Id, hash);
    }
}
