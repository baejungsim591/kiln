// SPDX-License-Identifier: MIT
// kiln#166 against the game's own attribute table: KILN_ATTR_JSON is the game's keen::AttributeContainerResource as
// tools/kfc decodes it (JSON: attributes[] {type, ids[], structure[].calculation[], debugNames[]}; never committed), and
// KILN_ITEMREG_JSON optionally its keen::ItemRegistryResource. The preview's attribute ids are where the game has them,
// with the type its hit formula reads, every formula of their groups runs in Kiln's interpreter, and the staff weapon
// category's damage mod is FNV-1a of its GUID.
using System.Text.Json;
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class SpellPreviewHostTests
{
    private static List<(PreviewAttrGroup Group, string[] Names)> Groups()
    {
        var path = Environment.GetEnvironmentVariable("KILN_ATTR_JSON");
        if (string.IsNullOrEmpty(path))
            Assert.Skip("KILN_ATTR_JSON is not set (the game's AttributeContainerResource decoded by tools/kfc, never committed)");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var list = new List<(PreviewAttrGroup, string[])>();
        foreach (var a in doc.RootElement.GetProperty("attributes").EnumerateArray())
        {
            var ids = a.GetProperty("ids").EnumerateArray().Select(i => i.GetProperty("value").GetUInt32()).ToArray();
            var formulas = a.GetProperty("structure").EnumerateArray()
                .Select(s => s.GetProperty("calculation").EnumerateArray().Select(w => w.GetUInt32()).ToArray()).ToArray();
            var names = a.GetProperty("debugNames").EnumerateArray().Select(n => n.GetString()!).ToArray();
            list.Add((new PreviewAttrGroup(a.GetProperty("type").GetProperty("value").GetUInt32(), ids, formulas, names[0]), names));
        }
        return list;
    }

    [Fact]
    public void ThePreviewsAttributesAreInTheGamesTableWithTheirTypes()
    {
        var groups = Groups();
        PreviewAttrGroup Of(uint id, string name, uint type)
        {
            var (g, names) = Assert.Single(groups, x => x.Group.Ids.Contains(id));
            Assert.Equal(name, names[Array.IndexOf(g.Ids, id)]);
            Assert.Equal(type, g.Type);
            return g;
        }
        var used = new List<PreviewAttrGroup>
        {
            Of(SpellAnalysis.DamageMod, "DamageMod", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.CritChance, "CritChance", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.CritAdderMagic, "CritChance_Adder_Magic", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.CritDamageMod, "CritDamageMod", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.MagicDamageMod, "MagicDamageMod", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.SpellChargeMod, "RangedCombat_Spell_ChargeDurationMod", SpellAnalysis.FloatAttr),
            Of(SpellAnalysis.SpellFireMod, "RangedCombat_Spell_FireDurationMod", SpellAnalysis.FloatAttr),
            // the stat spells scale with: the hit formula reads it as a whole number
            Of(PreviewCasterReader.Intelligence, "Intelligence", SpellAnalysis.IntAttr),
        };
        string[] perType = ["Physical_Cut", "Physical_Pierce", "Physical_Blunt", "Magical_Fire", "Magical_Ice", "Magical_Fog", "Magical_Lightning"];
        for (var k = 0; k < 7; k++) used.Add(Of(SpellAnalysis.MagicPerType[k], "MagicDamageMod_" + perType[k], SpellAnalysis.FloatAttr));
        // every formula of those float groups runs in Kiln's interpreter (the swap recalculates them the game's way)
        foreach (var g in used.Distinct().Where(g => g.Type == SpellAnalysis.FloatAttr))
        {
            var slots = Enumerable.Repeat(1f, g.Ids.Length).ToArray();
            Assert.True(PreviewMath.Recalc(g.Formulas, slots), $"{g.Root}: a formula Kiln's interpreter does not run");
        }
    }

    [Fact]
    public void TheStaffCategorysDamageModIsTheFnvOfItsGuid()
    {
        var groups = Groups();
        var path = Environment.GetEnvironmentVariable("KILN_ITEMREG_JSON");
        if (string.IsNullOrEmpty(path)) Assert.Skip("KILN_ITEMREG_JSON is not set");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        JsonElement? categories = null;
        void Find(JsonElement e)
        {
            if (categories is not null) return;
            if (e.ValueKind == JsonValueKind.Object)
                foreach (var p in e.EnumerateObject())
                    if (p.Name == "weaponCategories") categories = p.Value;
                    else Find(p.Value);
            else if (e.ValueKind == JsonValueKind.Array)
                foreach (var x in e.EnumerateArray()) Find(x);
        }
        Find(doc.RootElement);
        Assert.NotNull(categories);
        var staff = Assert.Single(categories.Value.EnumerateArray(), c => c.GetProperty("guid").GetString() == "15ab545f-a83d-4a59-b3d5-a65b0fba0614");
        var mod = Abilities.IdOf(Guid.Parse(staff.GetProperty("weaponCategory").GetProperty("damageMod").GetString()!));
        var (g, names) = Assert.Single(groups, x => x.Group.Ids.Contains(mod));
        Assert.Equal("WeaponCategoryDamageMod_Staff", names[Array.IndexOf(g.Ids, mod)]);
        Assert.Equal(SpellAnalysis.FloatAttr, g.Type);
    }
}
