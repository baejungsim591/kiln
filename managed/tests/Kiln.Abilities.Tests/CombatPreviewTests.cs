// SPDX-License-Identifier: MIT
// The read-only spell combat preview offline (GitHub issue 166): the context revision (one snapshot of the worn gear, the
// held item, the talents and the effects; any change, also talents re-spent with the same number of points, is a new
// revision), and the evaluation of a staff substituted into a spell cast with the game's damage formula
// (docs/re/abilities.md section 2, docs/re/creatures.md section 16): two instances of one staff model with different
// unlocked perks give different numbers, A -> B -> A gives A's numbers again, a stale context or staff is refused, and
// what Kiln does not map is a structured gap, never a guess. What a cast in the game deals is not shown here.
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class CombatPreviewTests
{
    private static ItemInstanceRef Ref(uint entity, uint item, uint stamp) =>
        new(new EntityRef(new EntityId(entity), IdentitySources.Stamp(EntitySourceOrder.Items, stamp)), new ItemId(item));

    private static readonly ItemInstanceRef StaffA = Ref(5101, 0x11110001, 7), StaffB = Ref(5102, 0x11110001, 8);
    private static readonly ItemId Fireball = new(0x22220001), Heal = new(0x22220002);

    private static CombatPreviewContextParts Parts() => new(new EntityId(1),
        [new PreviewWorn(EquipmentSlot.ArmourHead, Ref(5001, 0x33330001, 1), 12, 1, ItemId.None),
         new PreviewWorn(EquipmentSlot.Ring0, Ref(5002, 0x33330002, 2), 10, 0, ItemId.None)],
        Ref(5101, 0x11110001, 7), [(0xA1u, 1), (0xA2u, 1)], [(0xB1u, 2)]);

    [Fact]
    public void TheRevisionChangesWithEveryPartAndIsStableOtherwise()
    {
        var a = CombatPreview.RevisionOf(Parts());
        Assert.Equal(a, CombatPreview.RevisionOf(Parts()));
        Assert.NotEqual(0ul, a);
        var p = Parts();
        // a critical-bonus ring swapped for another instance of the same type
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Worn = [p.Worn[0], p.Worn[1] with { Item = Ref(5003, 0x33330002, 3) }] }));
        // the same ring at another level, or with a perk unlocked
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Worn = [p.Worn[0], p.Worn[1] with { Level = 11 }] }));
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Worn = [p.Worn[0], p.Worn[1] with { Unlocked = 1 }] }));
        // talents re-spent with the same number of points
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Talents = [(0xA1u, 1), (0xA3u, 1)] }));
        // an effect's level
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Effects = [(0xB1u, 3)] }));
        // another held item
        Assert.NotEqual(a, CombatPreview.RevisionOf(p with { Held = ItemInstanceRef.None }));
        // the order the lists come in does not matter
        Assert.Equal(a, CombatPreview.RevisionOf(p with { Worn = [p.Worn[1], p.Worn[0]], Talents = [(0xA2u, 1), (0xA1u, 1)] }));
        // form 2 (kiln#166): the attributes the preview reads, by their raw bits; their order does not matter
        var attrs = p with { Attributes = [(0x67369c1bu, 0x3e19999a), (0xf49706f0u, 20)] };
        var r = CombatPreview.RevisionOf(attrs);
        Assert.NotEqual(a, r);
        Assert.Equal(r, CombatPreview.RevisionOf(p with { Attributes = [(0xf49706f0u, 20), (0x67369c1bu, 0x3e19999a)] }));
        Assert.NotEqual(r, CombatPreview.RevisionOf(p with { Attributes = [(0x67369c1bu, 0x3e19999b), (0xf49706f0u, 20)] }));
    }

    // a level-12 staff (dmgMod 0.5, speed 1, no damage shares of its own: power int(int(10 * 0.15 * 12 + 10) * 0.5) = 14) and
    // Fireball I (level 10, dmgMod 1.08, speed 3.5, fire: power int(25 * 1.08 * 3.5) = 94, the number docs/re/abilities.md reads);
    // the powers come from Kiln.Content's one damage solver (GearStats.PowerAt) when the preview gathers its inputs
    private static SpellPreviewInput Input(ItemInstanceRef staff, int unlocked, params PreviewPerk[] perks) => new(
        new EntityId(1), 0xFEEDul, staff, "Apprentice Staff", DisplayNameSource.Catalog, 12, unlocked, ItemId.None,
        new PreviewItemDamage(14, new Dictionary<GearDamageKind, double>()),
        Fireball, "Fireball I", DisplayNameSource.Catalog, 10, new PreviewItemDamage(94, new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 1 }),
        perks, SpellTargetProfile.Neutral, 2, 2, 1);

    private static readonly PreviewPerk FirePerk = new(0x9001, "perk_damage_fire", "Fire Damage", DisplayNameSource.Catalog, true,
        new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 0.1 });
    private static readonly PreviewPerk CritPerk = new(0x9002, "perk_crit_chance", "Critical Chance", DisplayNameSource.Catalog, false,
        new Dictionary<GearDamageKind, double>());

    [Fact]
    public void TheHitDamageIsTheGamesFormulaWithTheStaffSubstituted()
    {
        var r = CombatPreview.Evaluate(Input(StaffA, 0, FirePerk));
        Assert.Equal(SpellPreviewStatus.Ok, r.Status);
        Assert.True(r.Ok);
        Assert.Equal(14, r.StaffPower);
        Assert.Equal(94, r.SpellPower);
        Assert.Equal(108.0, r.BaseHitDamage.Value!.Value, 6);
        Assert.Equal("damage points per hit", r.BaseHitDamage.Unit);
        var fire = Assert.Single(r.HitDamage);
        Assert.Equal(GearDamageKind.Fire, fire.Kind);
        Assert.Equal(108.0, fire.Damage, 6);
        // a locked perk does not act
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.Perk && e.Id == "perk_damage_fire" && !e.Included);
    }

    [Fact]
    public void TwoInstancesOfOneStaffModelDifferByTheirUnlockedPerks()
    {
        var a = CombatPreview.Evaluate(Input(StaffA, 0, FirePerk, CritPerk));
        var b = CombatPreview.Evaluate(Input(StaffB, 1, FirePerk, CritPerk));
        Assert.Equal(108.0, a.BaseHitDamage.Value!.Value, 6);
        Assert.Equal(108.0 * 1.1, b.BaseHitDamage.Value!.Value, 4);  // the fire perk's 0.1 share is added (the game keeps the config as a float32)
        var perk = Assert.Single(b.Effects, e => e.Id == "perk_damage_fire");
        Assert.True(perk.Included && perk.DisplayName == "Fire Damage" && perk.DisplayNameSource == DisplayNameSource.Catalog);
        // A -> B -> A: the same numbers again, nothing kept between previews
        var again = CombatPreview.Evaluate(Input(StaffA, 0, FirePerk, CritPerk));
        Assert.Equal(a.BaseHitDamage, again.BaseHitDamage);
        Assert.Equal(a.HitDamage, again.HitDamage);
    }

    // review: the game walks the first `unlockedPerks` entries of the staff type's perk list by position (docs/re/creatures.md
    // section 16), so a perk's place in that list decides whether it is unlocked, not its place among the perks Kiln found
    // (an empty or unknown entry before it still takes a place)
    [Fact]
    public void APerkIsUnlockedByItsPlaceInTheStaffsPerkList()
    {
        var behindAHole = FirePerk with { Slot = 1 };  // perk list: [none, fire]
        var one = CombatPreview.Evaluate(Input(StaffB, 1, behindAHole));
        Assert.Equal(108.0, one.BaseHitDamage.Value!.Value, 6);  // only place 0 is unlocked: the fire perk is locked
        Assert.Contains(one.Effects, e => e.Id == "perk_damage_fire" && !e.Included);
        var two = CombatPreview.Evaluate(Input(StaffB, 2, behindAHole));
        Assert.Equal(108.0 * 1.1, two.BaseHitDamage.Value!.Value, 4);
        Assert.Contains(two.Effects, e => e.Id == "perk_damage_fire" && e.Included);
    }

    // review: every input is named by its registry id, the gem too (as the staff, the spell and the perks)
    [Fact]
    public void TheGemIsNamedByItsItemsRegistryId()
    {
        var input = Input(StaffA, 0) with { StaffGem = new ItemId(0x44440001) };
        var named = CombatPreview.Evaluate(input with { GemKilnId = "game:gem_fire_t1" });
        var gem = Assert.Single(named.Effects, e => e.Kind == PreviewEffectKind.Gem);
        Assert.Equal("game:gem_fire_t1", gem.Id);
        Assert.False(gem.Included);
        Assert.False(string.IsNullOrEmpty(gem.DisplayName));
    }

    [Fact]
    public void WhatKilnDoesNotMapIsAGapWithAReasonNeverANumber()
    {
        var r = CombatPreview.Evaluate(Input(StaffB, 2, FirePerk, CritPerk));
        foreach (var v in new[] { r.CritProbability, r.CritFactor, r.CritDamage, r.ExpectedDamagePerCycle, r.CastInterval })
        {
            Assert.Null(v.Value);
            Assert.Equal(PreviewGap.NotMapped, v.Gap);
            Assert.False(string.IsNullOrWhiteSpace(v.Why));
        }
        Assert.Equal("probability (0-1)", r.CritProbability.Unit);
        Assert.Equal("s", r.CastInterval.Unit);
        // a programmed perk, the caster's attributes, the talents, the effects and the target are named as not included
        Assert.Contains(r.Effects, e => e.Id == "perk_crit_chance" && !e.Included);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.CasterAttributes && !e.Included);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.Talent && !e.Included);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.Buff && !e.Included);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.Target && e.Included);  // the neutral target: no armour, no susceptibility
        Assert.All(r.Effects, e => Assert.False(string.IsNullOrEmpty(e.DisplayName)));
    }

    [Fact]
    public void AHealingSpellSaysTheDamageMetricsDoNotApply()
    {
        var input = Input(StaffA, 0) with
        {
            Spell = Heal,
            SpellDamage = new PreviewItemDamage(30, new Dictionary<GearDamageKind, double> { [GearDamageKind.Healing] = 1 }),
        };
        var r = CombatPreview.Evaluate(input);
        Assert.Equal(SpellPreviewStatus.Ok, r.Status);
        Assert.Empty(r.HitDamage);
        Assert.Equal(PreviewGap.NotApplicable, r.BaseHitDamage.Gap);
        Assert.Equal(PreviewGap.NotApplicable, r.CritProbability.Gap);
        Assert.Contains("heal", r.BaseHitDamage.Why);
    }

    [Fact]
    public void RefusalsAreResultsWithTheCurrentRevision()
    {
        var stale = SpellCombatPreview.Refused(SpellPreviewStatus.StaleContext, "the context changed", new EntityId(1), 0xBEEF, StaffA, Fireball);
        Assert.False(stale.Ok);
        Assert.Equal(0xBEEFul, stale.ContextRevision);
        Assert.Equal(PreviewGap.NotApplicable, stale.BaseHitDamage.Gap);
        Assert.StartsWith("StaleContext:", stale.Reason);
        Assert.False(string.IsNullOrEmpty(stale.StaffDisplayName));
    }
}
