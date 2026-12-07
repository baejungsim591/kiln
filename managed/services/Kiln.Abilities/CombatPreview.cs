// SPDX-License-Identifier: MIT
// A read-only spell combat preview (GitHub issue 166, Spellbook): what a spell cast with a given owned staff would deal,
// the staff substituted into one snapshot of the caster's gear, talents and effects, without casting, equipping, paying,
// spawning an impact or advancing anything. Kiln computes what it can work out exactly with the game's own arithmetic (the
// hit's damage config, docs/re/abilities.md section 2 and docs/re/creatures.md section 16; since 0.2.0-dev.32.25 the hit and
// the critical hit on a neutral target, the hits per cast, the charge and fire times and the effects the hit puts on,
// kiln#166, Preview/) and names every other part as a structured gap with its reason (a perk Kiln cannot evaluate, a rule
// not decoded on this build, or not applicable), never a guess. Guide: docs/kiln/services/abilities.md "Spell combat preview".
using System.Buffers.Binary;

namespace Kiln;

/// <summary>How a <see cref="CombatPreview.PreviewSpell"/> ended. Since 0.2.0-dev.32.1.</summary>
public enum SpellPreviewStatus
{
    /// <summary>Evaluated against the context of the revision asked for.</summary>
    Ok = 0,
    /// <summary>The caster's context changed since the revision the caller holds (<see cref="SpellCombatPreview.ContextRevision"/>
    /// is the current one): ask again.</summary>
    StaleContext = 1,
    /// <summary>The staff ref names no item now, or another item (a stale stamp).</summary>
    StaleStaff = 2,
    /// <summary>The staff is not in the caster's own inventories or storages.</summary>
    NotOwned = 3,
    /// <summary>The staff is not a staff (an item with damage of its own that casts the spell it is given).</summary>
    NotAStaff = 4,
    /// <summary>The spell is not a spell item (an item of the spell equipment slot).</summary>
    NotASpell = 5,
    /// <summary>The caster is not a player character Kiln can read.</summary>
    NotAPlayer = 6,
}

/// <summary>Why a <see cref="PreviewValue"/> has no number. Since 0.2.0-dev.32.1.</summary>
public enum PreviewGap
{
    /// <summary>It has a number.</summary>
    None = 0,
    /// <summary>Kiln cannot work it out exactly: the game computes it in code Kiln has not decoded on this build, or an
    /// input (a perk, a gem, an effect, named in <see cref="PreviewValue.Why"/>) is one Kiln cannot evaluate. No number
    /// rather than a guess.</summary>
    NotMapped = 1,
    /// <summary>It does not apply (a healing spell has no damage; a refused preview has no values).</summary>
    NotApplicable = 2,
}

/// <summary>One number of a preview with its unit, or the reason it has none. Since 0.2.0-dev.32.1.</summary>
/// <param name="Value">The number; null when <paramref name="Gap"/> says why not.</param>
/// <param name="Unit">What it counts (<c>damage points per hit</c>, <c>probability (0-1)</c>, <c>s</c>, ...).</param>
/// <param name="Gap">None, or why there is no number.</param>
/// <param name="Why">The reason in words; null when there is a number.</param>
public readonly record struct PreviewValue(double? Value, string Unit, PreviewGap Gap, string? Why)
{
    /// <summary>True when <see cref="Value"/> is a number.</summary>
    public bool Known => Value.HasValue;

    internal static PreviewValue Of(double value, string unit) => new(value, unit, PreviewGap.None, null);
    internal static PreviewValue NotMapped(string unit, string why) => new(null, unit, PreviewGap.NotMapped, why);
    internal static PreviewValue NotApplicable(string unit, string why) => new(null, unit, PreviewGap.NotApplicable, why);
}

/// <summary>The target a preview assumes. Since 0.2.0-dev.32.1.</summary>
public enum SpellTargetKind
{
    /// <summary>One eligible, dry target with no armour and no susceptibility, hit by a new cast at the first legal step, the
    /// caster with enough resources and full charge.</summary>
    Neutral = 0,
}

/// <summary>The target of a preview (only <see cref="Neutral"/> in this release). Since 0.2.0-dev.32.1.</summary>
/// <param name="Kind">The kind of target.</param>
public sealed record SpellTargetProfile(SpellTargetKind Kind)
{
    /// <summary>One eligible, dry, neutral target (no armour, no susceptibility).</summary>
    public static SpellTargetProfile Neutral { get; } = new(SpellTargetKind.Neutral);
}

/// <summary>What a preview took into account, or names as left out. Since 0.2.0-dev.32.1.</summary>
public enum PreviewEffectKind
{
    /// <summary>The staff's power at its level.</summary>
    Staff,
    /// <summary>The spell's power at its level and its kinds of damage.</summary>
    Spell,
    /// <summary>A perk of the staff.</summary>
    Perk,
    /// <summary>The staff's gem.</summary>
    Gem,
    /// <summary>The caster's attributes (magic damage, the attribute the spell scales with), from gear and effects; also a worn
    /// item's own program, perks and gem (armour, rings), which are the caster's gear and not the staff's.</summary>
    CasterAttributes,
    /// <summary>The caster's talents.</summary>
    Talent,
    /// <summary>The caster's effects (buffs, food).</summary>
    Buff,
    /// <summary>The target.</summary>
    Target,
}

/// <summary>One input of a preview: included in its numbers, or named as left out with the reason. Since 0.2.0-dev.32.1.</summary>
/// <param name="Id">Kiln's id of the thing (an items or perks registry id, or a kind such as <c>caster.attributes</c>).</param>
/// <param name="DisplayName">Its name for players, never null or empty.</param>
/// <param name="DisplayNameSource">Where <paramref name="DisplayName"/> comes from.</param>
/// <param name="Kind">What kind of input it is.</param>
/// <param name="Included">True when the numbers include it.</param>
/// <param name="Detail">What it adds, or why it is left out.</param>
public sealed record PreviewEffect(string Id, string DisplayName, DisplayNameSource DisplayNameSource, PreviewEffectKind Kind, bool Included, string Detail);

/// <summary>What kind of effect a spell's hit puts on (kiln#166). Since 0.2.0-dev.32.25.</summary>
[System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx034")]
public enum SpellAppliedEffectKind
{
    /// <summary>Damage over time on the target: the effect's own program deals damage again and again (a burn, a poison).</summary>
    Periodic = 0,
    /// <summary>An effect on the target without damage over time of its own (a slow, a weakness).</summary>
    Debuff = 1,
    /// <summary>An effect on the caster.</summary>
    Buff = 2,
}

/// <summary>An effect a spell's hit puts on, listed apart from the hit's damage (kiln#166: periodic damage and debuffs are
/// reported separately). Since 0.2.0-dev.32.25.</summary>
/// <param name="Id">Kiln's id of the effect (<c>game:buff_&lt;id in hex&gt;</c>, the buffs registry's).</param>
/// <param name="DisplayName">Its name for players, never null or empty.</param>
/// <param name="DisplayNameSource">Where <paramref name="DisplayName"/> comes from.</param>
/// <param name="Kind">Periodic damage, a debuff or a buff on the caster.</param>
/// <param name="Duration">How long it lasts, in s (the hit's own duration, else the effect's default).</param>
/// <param name="TickInterval">For periodic damage, the time between two ticks, in s.</param>
/// <param name="DamagePerTick">For periodic damage, the damage of one tick.</param>
[System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx034")]
public sealed record SpellAppliedEffect(string Id, string DisplayName, DisplayNameSource DisplayNameSource, SpellAppliedEffectKind Kind,
    PreviewValue Duration, PreviewValue TickInterval, PreviewValue DamagePerTick);

/// <summary>The part of a hit of one kind of damage. Since 0.2.0-dev.32.1.</summary>
/// <param name="Kind">The kind (cut to poison).</param>
/// <param name="Damage">Damage points per hit of that kind.</param>
public readonly record struct SpellDamagePart(GearDamageKind Kind, double Damage);

/// <summary>The caster's context a preview is evaluated against: one revision of the worn gear, the held item, the talents
/// and the effects. Since 0.2.0-dev.32.1.</summary>
/// <param name="Actor">The caster.</param>
/// <param name="Revision">The revision: any change of those parts is another (a 64-bit hash of their canonical bytes).</param>
/// <param name="WornItems">How many equipment slots hold an item.</param>
/// <param name="Talents">How many talents are unlocked.</param>
/// <param name="Effects">How many effects are on the caster.</param>
public sealed record CombatPreviewContext(EntityId Actor, ulong Revision, int WornItems, int Talents, int Effects);

/// <summary>
/// What <see cref="CombatPreview.PreviewSpell"/> found: the numbers Kiln has mapped, each with its unit, and the others as
/// gaps with their reason; the inputs it took into account and those it names as left out. Read-only: nothing was cast,
/// equipped, paid or spawned. Since 0.2.0-dev.32.1.
/// </summary>
/// <param name="Status">Ok, or why not.</param>
/// <param name="Reason">Why, for anything but Ok (it starts with the status: <c>StaleContext: ...</c>).</param>
/// <param name="Actor">The caster.</param>
/// <param name="ContextRevision">The context's current revision (also on a refusal: ask again with it).</param>
/// <param name="Staff">The staff.</param>
/// <param name="StaffDisplayName">The staff's name for players.</param>
/// <param name="StaffDisplayNameSource">Where it comes from.</param>
/// <param name="StaffLevel">The staff's level.</param>
/// <param name="StaffPower">The staff's power at that level (the game's formula).</param>
/// <param name="Spell">The spell item.</param>
/// <param name="SpellDisplayName">The spell's name for players.</param>
/// <param name="SpellDisplayNameSource">Where it comes from.</param>
/// <param name="SpellLevel">The spell's level used.</param>
/// <param name="SpellPower">The spell's power at that level.</param>
/// <param name="HitDamage">The hit's damage per kind (cut to poison), as the game writes the hit's damage config.</param>
/// <param name="BaseHitDamage">Their sum, damage points per hit, before the caster's attributes, critical hits and the target.</param>
/// <param name="CritProbability">The chance of a critical hit (0-1): the sum the game compares its roll against (the
/// caster's critical chance plus the magic adder for a magic hit, in the game's order), clamped to 0-1; 0 when the hit
/// cannot be critical.</param>
/// <param name="CritFactor">The game's raw critical factor (CritDamageMod): a critical hit adds (factor - 1) times the
/// hit's base damage, so it is not a multiplier of <see cref="SpellCombatPreview.Hit"/>.</param>
/// <param name="CritDamage">The damage of a critical hit on the neutral target (for a hit with a random factor, at its
/// lowest; <see cref="SpellCombatPreview.CritDamageMax"/> at its highest).</param>
/// <param name="ExpectedDamagePerCycle">The expected damage of one cast on one target: <see cref="SpellCombatPreview.HitsPerCast"/>
/// hits, critical hits weighted by <see cref="CritProbability"/>; periodic damage and procs are not in it.</param>
/// <param name="CastInterval">The time from one legal cast start to the next.</param>
/// <param name="Effects">The inputs: included, or named as left out.</param>
public sealed record SpellCombatPreview(SpellPreviewStatus Status, string? Reason, EntityId Actor, ulong ContextRevision,
    ItemInstanceRef Staff, string StaffDisplayName, DisplayNameSource StaffDisplayNameSource, int StaffLevel, int StaffPower,
    ItemId Spell, string SpellDisplayName, DisplayNameSource SpellDisplayNameSource, int SpellLevel, int SpellPower,
    IReadOnlyList<SpellDamagePart> HitDamage, PreviewValue BaseHitDamage, PreviewValue CritProbability, PreviewValue CritFactor,
    PreviewValue CritDamage, PreviewValue ExpectedDamagePerCycle, PreviewValue CastInterval,
    IReadOnlyList<PreviewEffect> Effects) : IKilnResult
{
    /// <summary>The hit's damage per kind (a copy).</summary>
    public IReadOnlyList<SpellDamagePart> HitDamage { get; init; } = Array.AsReadOnly(HitDamage.ToArray());

    /// <summary>The inputs (a copy).</summary>
    public IReadOnlyList<PreviewEffect> Effects { get; init; } = Array.AsReadOnly(Effects.ToArray());

    /// <summary>True for <see cref="SpellPreviewStatus.Ok"/>.</summary>
    public bool Ok => Status == SpellPreviewStatus.Ok;

    private const string Kilnx034Url = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx034";
    private static readonly PreviewValue NoHit = PreviewValue.NotApplicable(CombatPreview.HitUnit, "not evaluated");
    private IReadOnlyList<SpellAppliedEffect> _applied = [];

    /// <summary>The damage of one hit without a critical hit on the neutral target, by the game's hit formula: the hit's
    /// damage (<see cref="HitDamage"/>) scaled by the attribute the spell scales with, the staff's weapon category and the
    /// hit's attack modifier, then the caster's damage and magic damage attributes, rounded as the game rounds. For a hit
    /// with a random factor (a bolt's spread), the hit at the lowest factor; <see cref="HitMax"/> at the highest.
    /// Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue Hit { get; init; } = NoHit;

    /// <summary>The hit at the highest random factor; the same as <see cref="Hit"/> for a hit without one. Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue HitMax { get; init; } = NoHit;

    /// <summary>The critical hit at the highest random factor; the same as <see cref="CritDamage"/> for a hit without one.
    /// Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue CritDamageMax { get; init; } = NoHit;

    /// <summary>How many direct hits one cast lands on one target: 1 for a projectile, or the explosion it ends in, whose
    /// damage call may run for every collision of a step (the game keeps one hit per target and impact in a step). A zone that
    /// can hit the same target again, several spawns and a channelled spell are gaps. Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue HitsPerCast { get; init; } = PreviewValue.NotApplicable("hits per cast", "not evaluated");

    /// <summary>How long the cast charges, in s: the larger of the staff's and the spell's charge time, times the caster's
    /// Spell_ChargeDurationMod, as the game's cast builder computes it. Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue ChargeTime { get; init; } = PreviewValue.NotApplicable("s", "not evaluated");

    /// <summary>How long the cast fires, in s: the larger of the staff's and the spell's fire time, times the caster's
    /// Spell_FireDurationMod. Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue FireTime { get; init; } = PreviewValue.NotApplicable("s", "not evaluated");

    /// <summary>The damage per second: for a channelled spell while it channels, for another spell
    /// <see cref="ExpectedDamagePerCycle"/> over <see cref="CastInterval"/>. Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public PreviewValue DamagePerSecond { get; init; } = PreviewValue.NotApplicable("damage points per s", "not evaluated");

    /// <summary>The effects the spell's hit puts on (periodic damage, debuffs, buffs on the caster), listed apart from the
    /// hit (a copy). Since 0.2.0-dev.32.25.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX034", UrlFormat = Kilnx034Url)]
    public IReadOnlyList<SpellAppliedEffect> Applied { get => _applied; init => _applied = Array.AsReadOnly(value.ToArray()); }

    internal static SpellCombatPreview Refused(SpellPreviewStatus status, string why, EntityId actor, ulong revision, ItemInstanceRef staff, ItemId spell)
    {
        var none = PreviewValue.NotApplicable("", "the preview was refused");
        var (staffName, staffSource) = DisplayNames.Item(staff.Item.Value, null);
        var (spellName, spellSource) = DisplayNames.Item(spell.Value, null);
        return new SpellCombatPreview(status, $"{status}: {why}", actor, revision, staff, staffName, staffSource, 0, 0, spell, spellName, spellSource, 0, 0, [],
            none with { Unit = CombatPreview.HitUnit }, none with { Unit = "probability (0-1)" }, none with { Unit = "factor" }, none with { Unit = CombatPreview.HitUnit },
            none with { Unit = "damage points per cast" }, none with { Unit = "s" }, [])
        {
            Hit = none with { Unit = CombatPreview.HitUnit }, HitMax = none with { Unit = CombatPreview.HitUnit }, CritDamageMax = none with { Unit = CombatPreview.HitUnit },
            HitsPerCast = none with { Unit = "hits per cast" }, ChargeTime = none with { Unit = "s" }, FireTime = none with { Unit = "s" },
            DamagePerSecond = none with { Unit = "damage points per s" },
        };
    }
}

/// <summary>A preview's inputs as gathered (pure data; the unit tests build them by hand).</summary>
internal sealed record SpellPreviewInput(EntityId Actor, ulong Revision, ItemInstanceRef Staff, string StaffDisplayName, DisplayNameSource StaffDisplayNameSource,
    int StaffLevel, int StaffUnlocked, ItemId StaffGem, PreviewItemDamage StaffDamage, ItemId Spell, string SpellDisplayName,
    DisplayNameSource SpellDisplayNameSource, int SpellLevel, PreviewItemDamage SpellDamage, IReadOnlyList<PreviewPerk> StaffPerks,
    SpellTargetProfile Target, int WornItems, int Talents, int Effects)
{
    /// <summary>The staff's and the spell's items registry ids (<c>game:&lt;debug name&gt;</c>); null: the item ids' hex form.</summary>
    public string? StaffKilnId { get; init; }
    public string? SpellKilnId { get; init; }
    /// <summary>The staff's gem's items registry id; null: the item id's hex form.</summary>
    public string? GemKilnId { get; init; }
    /// <summary>The game data the attribute, crit and cast numbers read (kiln#166); null: they are gaps (<see cref="DataWhy"/>).</summary>
    public IPreviewData? Data { get; init; }
    public string DataWhy { get; init; } = "the game's data (items, programs, attributes) is not readable";
    /// <summary>The caster as gathered; null: the attribute numbers are gaps (<see cref="CasterWhy"/>).</summary>
    public PreviewCaster? Caster { get; init; }
    public string CasterWhy { get; init; } = "the caster's attributes are not readable";
    /// <summary>The staff's gem's program and configs; null: no gem, or <see cref="GemWhy"/>.</summary>
    public PreviewEffectData? Gem { get; init; }
    public string? GemWhy { get; init; }
    /// <summary>Why the hit formula or the cast times cannot be used on this build (their sigdb capability is off); null: they can.</summary>
    public string? HitCodeWhy { get; init; }
    public string? CastCodeWhy { get; init; }
}

/// <summary>An item's power at the level used (Kiln.Content's damage solver, GearStats.PowerAt) and its damage shares.</summary>
internal sealed record PreviewItemDamage(int Power, IReadOnlyDictionary<GearDamageKind, double> Shares);

/// <summary>One perk of the staff, in enhancement-slot order: its damage shares when it is a simple damage perk.</summary>
internal sealed record PreviewPerk(uint Id, string KilnId, string DisplayName, DisplayNameSource DisplayNameSource, bool DamageModifier,
    IReadOnlyDictionary<GearDamageKind, double> Shares)
{
    /// <summary>Its place in the staff type's perk list (ItemInfo.perkIds): the game unlocks the first
    /// <c>unlockedPerks</c> places, empty and unknown ones included; -1: its place in the list given.</summary>
    public int Slot { get; init; } = -1;
}

/// <summary>One worn item as the context revision reads it.</summary>
internal sealed record PreviewWorn(EquipmentSlot Slot, ItemInstanceRef Item, int Level, int Unlocked, ItemId Gem);

/// <summary>What a context revision covers (pure data).</summary>
internal sealed record CombatPreviewContextParts(EntityId Actor, IReadOnlyList<PreviewWorn> Worn, ItemInstanceRef Held,
    IReadOnlyList<(uint Node, int Level)> Talents, IReadOnlyList<(uint Buff, int Level)> Effects)
{
    /// <summary>The raw bits of the attributes the preview reads (every slot of their groups), by id; null: not readable.</summary>
    public IReadOnlyList<(uint Id, int Bits)>? Attributes { get; init; }
}

/// <summary>
/// Read-only previews of combat: <see cref="PreviewSpell"/> (GitHub issue 166). Server side, tick thread, host first
/// (the server's own world; a joined client has no route yet). Since 0.2.0-dev.32.1.
/// </summary>
public static class CombatPreview
{
    internal const string HitUnit = "damage points per hit";
    // sigdb features (sigdb/symbols/server.d/combat-preview.json): the game code whose arithmetic the preview repeats
    internal const string HitCapability = "combat.preview_hit", CastCapability = "combat.preview_cast";

    // the hit kinds the game's damage writer adds (docs/re/creatures.md section 16): healing and the whole-number kinds
    // (wood, stone, metal, explosion) are not scaled shares
    private static readonly GearDamageKind[] HitKinds =
        [GearDamageKind.Cut, GearDamageKind.Pierce, GearDamageKind.Blunt, GearDamageKind.Fire, GearDamageKind.Ice, GearDamageKind.Shroud, GearDamageKind.Lightning,
         GearDamageKind.Poison];

    /// <summary>
    /// The context of <paramref name="actor"/> now: the revision of the worn gear (each item, its level, unlocked
    /// enhancements and gem), the held item, the unlocked talents and the effects on the caster. Pass the revision to
    /// <see cref="PreviewSpell"/>: a preview of another revision is refused, so a stale preview is never shown as current.
    /// </summary>
    /// <param name="actor">The caster (a player character).</param>
    /// <returns>The context; null when the actor is not a player character Kiln can read.</returns>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    /// <exception cref="KilnUnavailableException">Item instances are off (<c>items.instances</c>).</exception>
    [ServerOnly]
    [TickThreadOnly]
    public static CombatPreviewContext? Context(EntityId actor)
    {
        Services.RequireTickThread("CombatPreview.Context");
        if (actor.IsNone) return null;
        var parts = PartsOf(actor);
        return parts is null ? null : new CombatPreviewContext(actor, RevisionOf(parts), parts.Worn.Count, parts.Talents.Count, parts.Effects.Count);
    }

    /// <summary>
    /// What a cast of <paramref name="spell"/> with the owned <paramref name="staff"/> would deal, the staff substituted
    /// into the caster's context of <paramref name="expectedContextRevision"/> (equipped or not), on
    /// <paramref name="target"/>. Read-only: no cast, no equip, no payment, no impact, no simulation step, no event.
    /// Numbers Kiln can work out exactly come with their unit; the rest are gaps with their reason (<see cref="PreviewGap"/>):
    /// the hit's damage per kind (the game's damage config: the staff's and the spell's power at their levels, times the
    /// shares of the staff, its unlocked simple damage perks and the spell); since 0.2.0-dev.32.25 also the hit and the
    /// critical hit on the neutral target with the caster's attributes (the held weapon's and the equipped spell's running
    /// effects taken off, the staff's put on, by the game's arithmetic), the critical chance and factor, the hits per cast,
    /// the expected damage per cast, the charge and fire times and the effects the hit puts on. A perk, gem, talent or effect
    /// Kiln cannot evaluate exactly turns the numbers it touches into gaps that name it. The interval between casts and the
    /// damage per second are gaps in this release.
    /// </summary>
    /// <param name="actor">The caster (a player character).</param>
    /// <param name="staff">An owned staff (in the caster's backpack, worn or held, or in one of the caster's storages), with its kiln.items stamp.</param>
    /// <param name="spell">The spell item.</param>
    /// <param name="spellRank">The spell's level to evaluate at; 0: the spell item's own (its level range's lowest).</param>
    /// <param name="target">The target (<see cref="SpellTargetProfile.Neutral"/>).</param>
    /// <param name="expectedContextRevision">The revision of <see cref="Context"/> the caller shows.</param>
    /// <returns>The preview; a refusal is a result (<see cref="SpellPreviewStatus"/>), with the current revision.</returns>
    /// <exception cref="ArgumentException">A none actor, staff or spell, a negative rank, or a null target.</exception>
    /// <exception cref="InvalidOperationException">Not on the tick thread.</exception>
    /// <exception cref="KilnUnavailableException">Item instances (<c>items.instances</c>) or the content registries are off.</exception>
    /// <example><code>
    /// var ctx = CombatPreview.Context(player)!;
    /// var p = CombatPreview.PreviewSpell(player, staffRef, fireball, 0, SpellTargetProfile.Neutral, ctx.Revision);
    /// if (p.Ok) label.Text = $"{p.BaseHitDamage.Value:0} per hit (crit: {(p.CritProbability.Known ? p.CritProbability.Value : "n/a")})";
    /// </code></example>
    [ServerOnly]
    [TickThreadOnly]
    public static SpellCombatPreview PreviewSpell(EntityId actor, ItemInstanceRef staff, ItemId spell, int spellRank, SpellTargetProfile target,
        ulong expectedContextRevision)
    {
        Services.RequireTickThread("CombatPreview.PreviewSpell");
        if (actor.IsNone) throw new ArgumentException("no actor", nameof(actor));
        if (staff.IsNone) throw new ArgumentException("no staff", nameof(staff));
        if (spell.IsNone) throw new ArgumentException("no spell", nameof(spell));
        ArgumentOutOfRangeException.ThrowIfNegative(spellRank);
        ArgumentNullException.ThrowIfNull(target);
        var parts = PartsOf(actor);
        if (parts is null) return SpellCombatPreview.Refused(SpellPreviewStatus.NotAPlayer, $"{actor} is not a player character Kiln can read", actor, 0, staff, spell);
        var revision = RevisionOf(parts);
        if (revision != expectedContextRevision)
            return SpellCombatPreview.Refused(SpellPreviewStatus.StaleContext, $"the caster's context is revision {revision:x16}, not {expectedContextRevision:x16}",
                actor, revision, staff, spell);
        var info = ItemInstances.Read(staff);
        if (info is not { } at) return SpellCombatPreview.Refused(SpellPreviewStatus.StaleStaff, $"{staff.Entity.Id} is not that staff now (gone, or a stale stamp)", actor, revision, staff, spell);
        if (!Owned(actor, at.Location.Holder))
            return SpellCombatPreview.Refused(SpellPreviewStatus.NotOwned, $"the staff lies in {at.Location.Holder}, not in the caster's inventories or storages", actor, revision, staff, spell);
        var staffEntry = Content.Items.Get(staff.Item);
        var staffGear = staffEntry is null ? null : Content.Gear(staffEntry);
        if (staffEntry is null || staffGear is not { HasDamage: true } || !IsStaff(staffEntry))
            return SpellCombatPreview.Refused(SpellPreviewStatus.NotAStaff, $"{staff.Item} is not a staff (an item with damage of its own that casts the spell it is given)", actor, revision, staff, spell);
        var spellInfo = Items.Get(spell);
        var spellEntry = Content.Items.Get(spell);
        var spellGear = spellEntry is null ? null : Content.Gear(spellEntry);
        if (spellInfo is null || spellInfo.EquipSlot != 7 || spellGear is not { HasDamage: true })
            return SpellCombatPreview.Refused(SpellPreviewStatus.NotASpell, $"{spell} is not a spell item (the spell equipment slot, with damage of its own)", actor, revision, staff, spell);
        var staffLevel = Math.Max(1, at.Record.Level);
        var spellLevel = spellRank > 0 ? spellRank : spellGear.Level;
        var (staffName, staffSource) = (staffEntry.DisplayName, staffEntry.DisplayNameSource);
        var gemKilnId = at.Record.Gem.IsNone || Content.Items.Get(at.Record.Gem) is not { } gemEntry ? null : KilnIdOf(gemEntry.Name);
        // kiln#166: the game data, the caster as it is now and the staff's gem, read live; what cannot be read is a gap
        var data = LivePreviewData.Now();
        PreviewCaster? caster;
        string? casterWhy;
        try
        {
            (caster, casterWhy) = PreviewCasterReader.Read(actor, staff, spell, data);
        }
        catch (KilnUnavailableException e)
        {
            (caster, casterWhy) = (null, $"the caster is not readable ({e.Message})");
        }
        PreviewEffectData? gem = null;
        string? gemWhy = null;
        if (!at.Record.Gem.IsNone)
        {
            var (gemName, gemSource) = DisplayNames.Item(at.Record.Gem.Value, null);
            if (data.Item(at.Record.Gem.Value) is { } g)
                gem = new PreviewEffectData(gemKilnId ?? at.Record.Gem.ToString(), gemName, gemSource, PreviewEffectKind.Gem, g.Program, g.Configs);
            else gemWhy = "the gem's item data (ItemInfo) is not readable";
        }
        var input = new SpellPreviewInput(actor, revision, staff, staffName, staffSource, staffLevel, at.Record.PerksUnlocked, at.Record.Gem,
            new PreviewItemDamage(staffGear.PowerAt(staffLevel), SharesOf(staffGear)), spell, spellInfo.DisplayName, spellInfo.DisplayNameSource, spellLevel,
            new PreviewItemDamage(spellGear.PowerAt(spellLevel), SharesOf(spellGear)), PerksOf(staffEntry), target,
            parts.Worn.Count, parts.Talents.Count, parts.Effects.Count)
        {
            StaffKilnId = KilnIdOf(staffEntry.Name), SpellKilnId = KilnIdOf(spellEntry!.Name), GemKilnId = gemKilnId,
            Data = data, Caster = caster, CasterWhy = casterWhy ?? "the caster's attributes are not readable", Gem = gem, GemWhy = gemWhy,
            HitCodeWhy = Capabilities.Is(HitCapability) ? null
                : $"the game's hit formula (the crit and magic helpers, the attribute change and recalculation) is not verified on this build (capability {HitCapability})",
            CastCodeWhy = Capabilities.Is(CastCapability) ? null
                : $"the game's cast builder (charge and fire times) is not verified on this build (capability {CastCapability})",
        };
        return Evaluate(input);
    }

    /// <summary>The preview of gathered inputs (pure).</summary>
    internal static SpellCombatPreview Evaluate(SpellPreviewInput x)
    {
        var effects = new List<PreviewEffect>
        {
            new(x.StaffKilnId ?? x.Staff.Item.ToString(), x.StaffDisplayName, x.StaffDisplayNameSource, PreviewEffectKind.Staff, true,
                $"power {x.StaffDamage.Power} at level {x.StaffLevel} (substituted for the held weapon)"),
            new(x.SpellKilnId ?? x.Spell.ToString(), x.SpellDisplayName, x.SpellDisplayNameSource, PreviewEffectKind.Spell, true,
                $"power {x.SpellDamage.Power} at level {x.SpellLevel}, its kinds of damage"),
        };
        // the hit's damage config as the game's damage writer fills it (server 26430253 0x192250, RE.md section 6): the
        // staff's shares, each unlocked damage perk's in the order of the staff's perk list, then the spell's, added in float,
        // each kind times (float)(uint)(staff power + spell power); the whole-number kinds (wood to explosion) are not scaled
        var acc = new float[PreviewMath.Kinds];
        void Add(IReadOnlyDictionary<GearDamageKind, double> shares, bool healing)
        {
            for (var i = 0; i < HitKinds.Length; i++) acc[KindIndex(i)] += (float)shares.GetValueOrDefault(HitKinds[i]);
            if (healing) acc[7] += (float)shares.GetValueOrDefault(GearDamageKind.Healing);
        }
        Add(x.StaffDamage.Shares, true);
        var perks = x.StaffPerks.Select((p, i) => (Perk: p, Place: p.Slot >= 0 ? p.Slot : i)).OrderBy(p => p.Place).ToArray();
        foreach (var (perk, place) in perks)
        {
            var unlocked = place < x.StaffUnlocked;
            if (!perk.DamageModifier)
            {
                if (!unlocked) effects.Add(new PreviewEffect(perk.KilnId, perk.DisplayName, perk.DisplayNameSource, PreviewEffectKind.Perk, false, "locked"));
                continue;  // an unlocked one: its program is evaluated with the caster's attributes
            }
            if (unlocked) Add(perk.Shares, false);
            var adds = string.Join(", ", HitKinds.Where(k => perk.Shares.GetValueOrDefault(k) != 0).Select(k => $"{perk.Shares[k]:0.###} {k}"));
            effects.Add(new PreviewEffect(perk.KilnId, perk.DisplayName, perk.DisplayNameSource, PreviewEffectKind.Perk, unlocked,
                unlocked ? $"adds {adds} to the hit's shares" : "locked"));
        }
        Add(x.SpellDamage.Shares, true);
        var power = (float)(uint)(x.StaffDamage.Power + x.SpellDamage.Power);
        var raw = new float[PreviewMath.Kinds];
        for (var k = 0; k < 9; k++) raw[k] = power * acc[k];
        // the whole-number kinds: the items' own numbers, not scaled (docs/re/abilities.md section 2); the hit's sum takes them,
        // and SpellPreviewNumbers names them as a gap
        for (var j = 0; j < WholeKinds.Length; j++)
            raw[9 + j] = (float)(x.StaffDamage.Shares.GetValueOrDefault(WholeKinds[j]) + x.SpellDamage.Shares.GetValueOrDefault(WholeKinds[j]));

        var healing = x.SpellDamage.Shares.GetValueOrDefault(GearDamageKind.Healing) > 0 && HitKinds.All(k => x.SpellDamage.Shares.GetValueOrDefault(k) == 0);
        var interval = PreviewValue.NotMapped("s", SpellPreviewNumbers.IntervalWhy);
        if (healing)
        {
            const string heals = "the spell heals: it deals no damage";
            effects.Add(new PreviewEffect("target.neutral", "Neutral target", DisplayNameSource.Derived, PreviewEffectKind.Target, true, NeutralTarget));
            var no = PreviewValue.NotApplicable(HitUnit, heals);
            return new SpellCombatPreview(SpellPreviewStatus.Ok, null, x.Actor, x.Revision, x.Staff, x.StaffDisplayName, x.StaffDisplayNameSource, x.StaffLevel,
                x.StaffDamage.Power, x.Spell, x.SpellDisplayName, x.SpellDisplayNameSource, x.SpellLevel, x.SpellDamage.Power, [],
                no, PreviewValue.NotApplicable(SpellPreviewNumbers.Probability, heals), PreviewValue.NotApplicable(SpellPreviewNumbers.Factor, heals),
                no, PreviewValue.NotApplicable(SpellPreviewNumbers.PerCast, heals), interval, effects)
            {
                Hit = no, HitMax = no, CritDamageMax = no, HitsPerCast = PreviewValue.NotApplicable(SpellPreviewNumbers.Hits, heals),
                DamagePerSecond = PreviewValue.NotApplicable(SpellPreviewNumbers.PerSecond, heals),
                ChargeTime = PreviewValue.NotApplicable("s", heals), FireTime = PreviewValue.NotApplicable("s", heals),
            };
        }
        var n = SpellPreviewNumbers.Compute(x, raw, effects);
        effects.Add(new PreviewEffect("target.neutral", "Neutral target", DisplayNameSource.Derived, PreviewEffectKind.Target, true, NeutralTarget));
        var parts = Enumerable.Range(0, HitKinds.Length).Where(i => acc[KindIndex(i)] != 0)
            .Select(i => new SpellDamagePart(HitKinds[i], raw[KindIndex(i)])).ToArray();
        var total = parts.Sum(p => p.Damage);
        return new SpellCombatPreview(SpellPreviewStatus.Ok, null, x.Actor, x.Revision, x.Staff, x.StaffDisplayName, x.StaffDisplayNameSource, x.StaffLevel,
            x.StaffDamage.Power, x.Spell, x.SpellDisplayName, x.SpellDisplayNameSource, x.SpellLevel, x.SpellDamage.Power, parts,
            PreviewValue.Of(total, HitUnit), n.CritProbability, n.CritFactor, n.CritDamage, n.Expected, interval, effects)
        {
            Hit = n.Hit, HitMax = n.HitMax, CritDamageMax = n.CritDamageMax, HitsPerCast = n.HitsPerCast, ChargeTime = n.ChargeTime,
            FireTime = n.FireTime, DamagePerSecond = n.DamagePerSecond, Applied = n.Applied,
        };
    }

    internal const string NeutralTarget = "one eligible, dry target: no armour, no susceptibility, no faction (no DamageModAgainst bonus), not soaked "
        + "(no Vs_Soaked bonus) and no combat flags (it does not block, is not immune and ignores no kind of hit), touched by one collision of the "
        + "damage entity per step (two collisions at once would roll its critical hit twice, and the game keeps the larger hit); a new cast at the first "
        + "legal step, enough resources, full charge";

    // a hit kind's place in the game's damage vector (keen::DamageSetup: cut .. lightning 0-6, healing 7, poison 8)
    private static int KindIndex(int hitKind) => hitKind < 7 ? hitKind : 8;

    /// <summary>The revision of a context (pure): FNV-1a 64 over the canonical little-endian bytes of the parts, every list
    /// sorted, so the order the game lists them in does not matter. Form 2 (since 0.2.0-dev.32.25) also hashes the raw bits
    /// of the caster's attributes the preview reads, so a change of one of them (an effect's strength, a stat point) is a
    /// new revision. A collision would only let a stale preview through (nothing is written), and 64 bits make it
    /// practically impossible.</summary>
    internal static ulong RevisionOf(CombatPreviewContextParts p)
    {
        var b = new List<byte>(256);
        void U32(uint v) { Span<byte> s = stackalloc byte[4]; BinaryPrimitives.WriteUInt32LittleEndian(s, v); b.AddRange(s.ToArray()); }
        void U64(ulong v) { Span<byte> s = stackalloc byte[8]; BinaryPrimitives.WriteUInt64LittleEndian(s, v); b.AddRange(s.ToArray()); }
        void Ref(ItemInstanceRef r) { U32(r.Entity.Id.Value); U64(r.Entity.Serial); U32(r.Item.Value); }
        U32(2);  // the form of these bytes
        U32(p.Actor.Value);
        var worn = p.Worn.OrderBy(w => (int)w.Slot).ToArray();
        U32((uint)worn.Length);
        foreach (var w in worn)
        {
            U32((uint)w.Slot);
            Ref(w.Item);
            U32((uint)w.Level);
            U32((uint)w.Unlocked);
            U32(w.Gem.Value);
        }
        Ref(p.Held);
        var talents = p.Talents.OrderBy(t => t.Node).ToArray();
        U32((uint)talents.Length);
        foreach (var (node, level) in talents) { U32(node); U32((uint)level); }
        var effects = p.Effects.OrderBy(e => e.Buff).ThenBy(e => e.Level).ToArray();
        U32((uint)effects.Length);
        foreach (var (buff, level) in effects) { U32(buff); U32((uint)level); }
        if (p.Attributes is { } attrs)
        {
            var sorted = attrs.OrderBy(a => a.Id).ToArray();
            U32((uint)sorted.Length);
            foreach (var (id, bits) in sorted) { U32(id); U32((uint)bits); }
        }
        else U32(uint.MaxValue);  // not readable: a stable marker
        var h = 0xcbf29ce484222325ul;
        foreach (var x in b) h = (h ^ x) * 0x100000001b3ul;
        return h == 0 ? 1 : h;
    }

    // ---- reading the live context (tick thread) ----

    private static CombatPreviewContextParts? PartsOf(EntityId actor)
    {
        if (PlayerSlots.Selection(actor) is null) return null;
        var worn = new List<PreviewWorn>();
        foreach (var slot in Enum.GetValues<EquipmentSlot>())
        {
            var item = Items.Equipped(actor, slot);
            if (item.IsNone) continue;
            var r = ItemInstances.Read(item)?.Record;
            worn.Add(new PreviewWorn(slot, item, r?.Level ?? 0, r?.PerksUnlocked ?? 0, r?.Gem ?? ItemId.None));
        }
        var held = Items.Held(actor);
        IReadOnlyList<(uint, int)> talents;
        try
        {
            talents = Progression.UnlockedNodes(actor).Select(n => (n.Id, n.Level)).ToArray();
        }
        catch (KilnUnavailableException)
        {
            talents = [(uint.MaxValue, -1)];  // not readable: a stable marker (a change while unreadable is not seen)
        }
        IReadOnlyList<(uint, int)> effects;
        try
        {
            effects = Abilities.BuffsOf(actor).Select(b => (b.Id, b.Level)).ToArray();
        }
        catch (KilnUnavailableException)
        {
            effects = [(uint.MaxValue, -1)];
        }
        IReadOnlyList<(uint, int)>? attributes;
        try
        {
            attributes = PreviewCasterReader.ContextBits(actor, LivePreviewData.Now());
        }
        catch (KilnUnavailableException)
        {
            attributes = null;
        }
        return new CombatPreviewContextParts(actor, worn, held, talents, effects) { Attributes = attributes };
    }

    // The staff lies in the caster's own inventories, or in one of the caster's storages.
    private static bool Owned(EntityId actor, EntityId holder)
    {
        if (holder == actor) return true;
        try
        {
            foreach (var s in Items.PlayerStorages.Of(actor))
                if (s.Holder == holder) return true;
        }
        catch (KilnUnavailableException)
        {
        }
        return false;
    }

    // A staff casts the spell it is given (equipment.primaryAnimationSet Staff); a build without the field: any item with
    // damage of its own is taken as one (named in the effects by its power).
    private static bool IsStaff(ContentEntry staff)
    {
        if (Content.Items.Field("equipment.primaryAnimationSet") is null) return true;
        var v = staff.Get("equipment.primaryAnimationSet");
        return v.Name is { } name ? name.Equals("Staff", StringComparison.OrdinalIgnoreCase) : v.Integer == 6;
    }

    private static readonly GearDamageKind[] WholeKinds = [GearDamageKind.Wood, GearDamageKind.Stone, GearDamageKind.Metal, GearDamageKind.Explosion];

    private static IReadOnlyDictionary<GearDamageKind, double> SharesOf(GearStats g)
    {
        var d = new Dictionary<GearDamageKind, double>();
        foreach (var k in HitKinds.Append(GearDamageKind.Healing).Concat(WholeKinds))
            if (g.Damage(k) is var v and not 0) d[k] = v;
        return d;
    }

    // The staff type's perks in enhancement-slot order (ItemInfo.perkIds); a simple damage perk's shares
    // (Perk.damageModifier: isSet and its distribution, docs/re/creatures.md section 16).
    private static IReadOnlyList<PreviewPerk> PerksOf(ContentEntry staff)
    {
        var list = new List<PreviewPerk>();
        for (var i = 0; i < 5; i++)
        {
            var path = $"perkIds[{i}]";
            if (Content.Items.Field(path) is null) break;
            var id = (uint)staff.Get(path).Integer;
            if (id == 0) continue;
            var perk = Content.Perks.Get(id);
            if (perk is null) continue;
            var isSet = perk.Get("damageModifier.isSet").Bool;
            var shares = new Dictionary<GearDamageKind, double>();
            if (isSet)
                foreach (var k in HitKinds)
                    if (perk.Get("damageModifier.distribution." + Member(k)).AsDouble is var v and not 0) shares[k] = v;
            list.Add(new PreviewPerk(id, KilnIdOf(perk.Name), perk.DisplayName, perk.DisplayNameSource, isSet, shares) { Slot = i });
        }
        return list;
    }

    // A game entry's Kiln id, as the items and perks registries name it (game:<debug name in lower case>).
    private static string KilnIdOf(string debugName) => "game:" + debugName.ToLowerInvariant();

    private static string Member(GearDamageKind k) => k switch
    {
        GearDamageKind.Cut => "physicalCutDamage",
        GearDamageKind.Pierce => "physicalPierceDamage",
        GearDamageKind.Blunt => "physicalBluntDamage",
        GearDamageKind.Fire => "magicalFireDamage",
        GearDamageKind.Ice => "magicalIceDamage",
        GearDamageKind.Shroud => "magicalFogDamage",
        GearDamageKind.Lightning => "magicalLightningDamage",
        _ => "poisonDamage",
    };
}
