// SPDX-License-Identifier: MIT
// kiln#166 against the game's own attribute table: KILN_ATTR_JSON is the game's keen::AttributeContainerResource as
// tools/kfc decodes it (JSON: attributes[] {type, ids[], structure[].calculation[], debugNames[]}; never committed), and
// KILN_ITEMREG_JSON optionally its keen::ItemRegistryResource. The preview's attribute ids are where the game has them,
// with the type its hit formula reads, every formula of their groups runs in Kiln's interpreter, and the staff weapon
// category's damage mod is FNV-1a of its GUID. KILN_PROGRAMS_DIR optionally names a folder of the game's impact programs as
// tools/impact assembles them (<guid>.bin, never committed): the spell families' real control flow.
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

    private static ImpactProgramModel Program(string guid)
    {
        var dir = Environment.GetEnvironmentVariable("KILN_PROGRAMS_DIR");
        if (string.IsNullOrEmpty(dir)) Assert.Skip("KILN_PROGRAMS_DIR is not set (the game's impact programs, <guid>.bin from tools/impact asm, never committed)");
        var path = Directory.GetFiles(dir, guid + "*.bin").SingleOrDefault();
        if (path is null) Assert.Skip($"no program {guid} in KILN_PROGRAMS_DIR");
        return ImpactProgramModel.Decode(File.ReadAllBytes(path));
    }

    private static IEnumerable<ImpactCall> Calls(ImpactProgramModel p, uint native) => p.Calls.Where(c => !c.Shutdown && c.Native == native);

    private static readonly IReadOnlyDictionary<uint, byte[]?> NoConfigs = new Dictionary<uint, byte[]?>();

    [Fact]
    public void TheRealSpellProgramsControlFlowHasTheShapeTheShapeAnalysisReads()
    {
        // 80a2448f, the generic explosion (Fireball, Meteor, Acid Cone): one pass over the collisions in a step, then the end: the
        // damage call repeats in the same step only; the buffs behind DebuffCanBeBlocked (start value false) run on the plain branch
        var explosion = Program("80a2448f");
        Assert.Equal(Rerun.SameStep, explosion.Reruns(Assert.Single(Calls(explosion, ImpactProgramModel.ApplyDamage)), NoConfigs));
        var buffs = Calls(explosion, ImpactProgramModel.ApplyBuff).ToList();
        Assert.Equal(4, buffs.Count);
        Assert.All(buffs.Where(c => explosion.Reachable(c, NoConfigs) == true), c => Assert.True(c.Args[2] < 0));
        Assert.Equal(2, buffs.Count(c => explosion.Reachable(c, NoConfigs) == true));
        // DebuffCanBeBlocked bound true, and the neutral target does not block: the other pair runs, whose first buff takes the hit's damage
        var blockable = new Dictionary<uint, byte[]?> { [0x6489a096] = [1] };
        Assert.Equal(2, buffs.Count(c => explosion.Reachable(c, blockable) == true));
        Assert.Equal(1, buffs.Count(c => explosion.Reachable(c, blockable) == true && c.Args[2] >= 0));
        // 62b4d50e, the zone (Blizzard, Fire Pillar): the same pass, and the next step's after an RVM
        var zone = Program("62b4d50e");
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, zone.Reruns(Assert.Single(Calls(zone, ImpactProgramModel.ApplyDamage)), NoConfigs));
        // d9021d36, Lightburst: four damage sites by the target's faction and an attribute, all in the same pass with no RVM
        var burst = Program("d9021d36");
        var sites = Calls(burst, ImpactProgramModel.ApplyDamage).ToList();
        Assert.Equal(4, sites.Count);
        Assert.All(sites, c => Assert.Equal(Rerun.SameStep, burst.Reruns(c, NoConfigs)));
        // they take the same variables for everything but the target and the hit reaction: the numbers do not depend on which runs
        for (var k = 0; k < sites[0].Args.Length; k++)
            if (k is not (0 or 2 or 13)) Assert.All(sites, c => Assert.Equal(sites[0].Args[k], c.Args[k]));
        // bae6dc9c, the Fireball projectile: it spawns its explosion once, then destroys itself before it yields
        var projectile = Program("bae6dc9c");
        foreach (var spawn in Calls(projectile, ImpactProgramModel.SpawnEntity)) Assert.False(projectile.OnCycle(spawn, NoConfigs));
        // the effects' own programs, by their structure (no configs: the neutral target's branches are not the question): Burning and
        // the poison cloud deal damage in a loop
        foreach (var dot in new[] { "51a10f44", "8aa2b17a" })
        {
            var p = Program(dot);
            var hit = Assert.Single(Calls(p, ImpactProgramModel.ApplyDamage));
            Assert.True((p.Reruns(hit, null)!.Value & Rerun.LaterStep) != 0, dot);
        }
        Assert.Empty(Calls(Program("7273aee2"), ImpactProgramModel.ApplyDamage));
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
