// SPDX-License-Identifier: MIT
// The item remap's sites on the game's reflected layouts (the TestKit's kiln.types over Kiln.Game's dump): an item id in an
// item slot (keen::ItemStack, keen::ItemInstanceInfo) carries the slot's clear, so an id the remap turns into 0 empties
// the whole slot (the 12-06 client crash: the hotbar's wand kept its count and item entity with id 0, and the game's
// armour step read the perks of a null ItemInfo); other item ids stay alone.
using System.Runtime.InteropServices;
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace ReplicationTests;

public class RemapSlotTests
{
    private static GameType Type(string name) => GameTypes.Find(name) ?? throw new InvalidOperationException($"{name} is not in Kiln.Game's dump");

    private static int At(string type, string field) => Type(type).Field(field)!.Value.Offset;

    [Fact]
    public void An_inventory_slot_clears_its_count_and_item_entity_with_its_id()
    {
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            var stack = Type("keen::ItemStack");
            var slots = Type("keen::ecs::Inventory").Field("slots")!.Value;
            var site = Assert.Single(ItemRemap.SitesOf(Type("keen::ecs::Inventory")));
            Assert.Equal((slots.Offset + At("keen::ItemStack", "id"), slots.Type.ArrayLength, stack.Size), (site.Offset, site.Count, site.Stride));
            // the clear runs from the id to the slot's end: its ItemData (count, pide) too, nothing of the next slot
            var data = At("keen::ItemStack", "data");
            Assert.Equal(stack.Size - At("keen::ItemStack", "id"), site.Clear);
            Assert.True(site.Clear >= data + Type("keen::ItemData").Size - At("keen::ItemStack", "id"));
            Assert.True(ItemRemap.SlotFits(site.Offset, site.Count, site.Stride, site.Clear, Type("keen::ecs::Inventory").Size));
        });
    }

    [Fact]
    public void The_action_item_clears_its_item_entity_and_state_and_keeps_the_slot_it_names()
    {
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            var sites = ItemRemap.SitesOf(Type("keen::ecs::SlotSelection"));
            var action = At("keen::ecs::SlotSelection", "actionItem");
            var id = action + At("keen::ItemInstanceInfo", "itemId");
            var site = Assert.Single(sites, s => s.Offset == id);
            Assert.Equal((1, 0), (site.Count, site.Stride));
            Assert.Equal(action + Type("keen::ItemInstanceInfo").Size, site.Offset + site.Clear);
            foreach (var field in new[] { "pide", "stateMask" })
                Assert.InRange(action + At("keen::ItemInstanceInfo", field), site.Offset, site.Offset + site.Clear - 1);
            Assert.True(action + At("keen::ItemInstanceInfo", "slotId") < site.Offset);
            // item ids outside an item slot (the material selection's four) stay ids alone
            var others = sites.Where(s => s.Offset != id).ToList();
            Assert.NotEmpty(others);
            Assert.All(others, s => Assert.Equal(0, s.Clear));
        });
    }

    [Fact]
    public void Item_ids_outside_a_slot_and_slots_that_do_not_fit_keep_the_id_alone()
    {
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            var state = Assert.Single(ItemRemap.SitesOf(Type("keen::ecs::ItemState")));
            Assert.Equal((At("keen::ecs::ItemState", "itemId"), 0), (state.Offset, state.Clear));
        });
        Assert.False(ItemRemap.SlotFits(0, 8, 12, 13, 200));   // past its own slot into the next one's id
        Assert.False(ItemRemap.SlotFits(204, 1, 0, 13, 216));  // past the component
        Assert.False(ItemRemap.SlotFits(0, 1, 0, 4, 216));     // the id alone needs no clear
        Assert.True(ItemRemap.SlotFits(0, 8, 12, 12, 96));
    }

    [Fact]
    public void A_build_without_a_slot_type_says_so_once_because_the_remap_then_clears_the_id_alone()
    {
        using var kiln = new KilnHarness();
        kiln.Run(() =>
        {
            // this build's own types: both slot types are there, nothing to say
            ItemRemap.WarnMissingSlotTypes(GameTypes.Find);
            Assert.False(kiln.HasLog("reflected type"), kiln.DumpLogs());
            // a build that renamed keen::ItemStack: one Warn that names it, however often the table is built
            Func<string, GameType?> renamed = name => name == "keen::ItemStack" ? null : GameTypes.Find(name);
            ItemRemap.WarnMissingSlotTypes(renamed);
            ItemRemap.WarnMissingSlotTypes(renamed);
            var said = Assert.Single(kiln.FindLogs("keen::ItemStack was not found"));
            Assert.Equal(LogLevel.Warn, said.Level);
            Assert.DoesNotContain("keen::ItemInstanceInfo", said.Text);
            // the reflection failing is not a missing type (BuildSites waits for it)
            ItemRemap.WarnMissingSlotTypes(_ => throw new InvalidOperationException("types not read yet"));
            Assert.Single(kiln.FindLogs("reflected type"));
        });
    }

    [Fact]
    public void The_site_record_keeps_kiln_repl_h_layout_with_clear_where_pad_was()
    {
        Assert.Equal(12, Marshal.SizeOf<ReplNetNative.ItemSite>());
        Assert.Equal(10, (int)Marshal.OffsetOf<ReplNetNative.ItemSite>(nameof(ReplNetNative.ItemSite.Clear)));
    }
}
