// SPDX-License-Identifier: MIT
// kiln#166: what the spell preview reads of the game's data and of the caster, and the analysis on it, pure: the spell's
// damage site and how often it lands on one target, the effects of perks, gems, talents and buffs as their programs show
// them, and the caster's attributes with the held staff and the equipped spell swapped by the game's own arithmetic.
// Evidence: out/spell-preview-166/RE.md, docs/re/abilities.md sections 1 and 2, docs/re/combat.md "Damage computation".
using System.Buffers.Binary;

namespace Kiln;

/// <summary>An entity template: its name, its Impact program, its LifeTime and its ImpactConfiguration's raw configs.</summary>
internal sealed record PreviewTemplate(Guid Guid, string Name, Guid Program, long? LifeNs, IReadOnlyDictionary<uint, byte[]?> Configs);

/// <summary>An ItemInfo: its placed entity, own program, raw configs (impactValues; a scaled one is null), perks by slot
/// (perkReferences) and how many SpawnEntityEvents of its own entity and SpawnImpact events its sequences hold.</summary>
internal sealed record PreviewItemData(uint Id, Guid PlacedEntity, Guid Program, IReadOnlyDictionary<uint, byte[]?> Configs,
    IReadOnlyList<Guid> Perks, int SpawnEvents, int ImpactEvents)
{
    /// <summary>The SpawnEntityEvents of its sequences that spawn a template other than its own entity.</summary>
    public int OtherSpawns { get; init; }

    /// <summary>The SpawnEntityEvents of its own entity that do not spawn exactly one entity each time: a spawn count other than
    /// 1..1, a chance under 1, a skill or entity tag condition, or a cap by the number of enemies.</summary>
    public int SpawnsVary { get; init; }

    /// <summary>ItemInfo.ammunitionType (Invalid 0, Arrow 1, Spell 2, FishingBait 3): the cast builder takes the arrow
    /// duration attributes for 1 and the spell ones otherwise; -1: not read.</summary>
    public int AmmoType { get; init; } = -1;
}

/// <summary>A program an effect runs (a perk, a gem, an item's own, a talent, a buff) with its configs, named for players.</summary>
internal sealed record PreviewEffectData(string Id, string Name, DisplayNameSource Source, PreviewEffectKind Kind, Guid Program,
    IReadOnlyDictionary<uint, byte[]?> Configs);

/// <summary>A BuffType: its id, default lifetime and name, and the program it runs with its configs (the game's
/// BuffType.impact and impactValues).</summary>
internal sealed record PreviewBuffData(uint Id, long DefaultLifeNs, string Name, DisplayNameSource Source)
{
    /// <summary>The buff's own Impact program; empty: none (or not read).</summary>
    public Guid Program { get; init; }

    public IReadOnlyDictionary<uint, byte[]?> Configs { get; init; } = new Dictionary<uint, byte[]?>();
}

/// <summary>An attribute group of the AttributeContainerResource: its type hash, slot ids, slot formulas and the name of its
/// root (the component Kiln reads it through).</summary>
internal sealed record PreviewAttrGroup(uint Type, uint[] Ids, uint[][] Formulas, string Root);

/// <summary>The game data the preview reads (live: ReflectedResources; tests: by hand).</summary>
internal interface IPreviewData
{
    PreviewItemData? Item(uint id);
    PreviewTemplate? Template(Guid guid);
    ImpactProgramModel? Program(Guid guid);
    PreviewEffectData? Perk(Guid guid);
    PreviewBuffData? Buff(uint id);
    IReadOnlyList<PreviewAttrGroup> Groups { get; }
    /// <summary>BalancingTable.damageScalePerAttributePoint; null: not read.</summary>
    float? PerPoint { get; }
    /// <summary>The attribute id of a weapon category's damageMod; null: no such category.</summary>
    uint? CategoryMod(Guid category);
}

/// <summary>A running effect of the held item or the equipped spell, which the swap takes off: its program and the live
/// instance's variable bytes in program order.</summary>
internal sealed record PreviewRunning(PreviewEffectData Effect, IReadOnlyList<byte[]> Vars);

/// <summary>The caster as gathered: a reader of attribute slots (component, id) -> raw bits, the running effects the swap takes
/// off, the talents and buffs that stay, whether the held item changes, and whether the spell is the equipped one.</summary>
internal sealed record PreviewCaster(Func<string, uint, int?> Read, IReadOnlyList<PreviewRunning> Off, IReadOnlyList<PreviewEffectData> Standing,
    bool HeldChanges, bool SpellEquipped)
{
    /// <summary>The running effects of the worn gear (every equipment slot but the held item's and the equipped spell's), which stay.</summary>
    public IReadOnlyList<PreviewRunning> Worn { get; init; } = [];
}

internal enum PreviewEffectRole { None, Attributes, Proc, ReadsHeld, Skill, Unknown }

/// <summary>One attribute change: an apply (op Add 0, Sub 1, Mul 2, Div 3 by Value) or a revert (Value is the stored amount,
/// Added its sign).</summary>
internal sealed record PreviewAttrOp(string Effect, uint Attribute, bool Revert, int Op, float Value, bool Added);

internal sealed record PreviewEffectClass(PreviewEffectRole Role, IReadOnlyList<PreviewAttrOp> Ops, string Why)
{
    /// <summary>The program checks the held weapon (whatever its role).</summary>
    public bool Held { get; init; }
}

/// <summary>The damage site of a spell, the hits it lands on one target per cast and the effects its hit applies.</summary>
internal sealed record PreviewSite(ImpactProgramModel Program, ImpactCall Call, IReadOnlyDictionary<uint, byte[]?> Configs, string Entity);

internal enum PreviewAppliedKind { Periodic, Debuff, Buff }

internal sealed record PreviewApplied(uint Buff, PreviewAppliedKind Kind, long? DurationNs)
{
    /// <summary>For a periodic effect, why the time between ticks and the damage of one tick have no number (read from the
    /// effect's own program).</summary>
    public string? IntervalWhy { get; init; }

    public string? DamageWhy { get; init; }

    /// <summary>Why the effect is not periodic damage, when that is worth saying (the program deals none, or the hit's calls
    /// disagree and the program is not readable).</summary>
    public string? NotPeriodicWhy { get; init; }
}

internal sealed record SpellShape(PreviewSite? Site, string? SiteWhy, int? Hits, string? HitsWhy, IReadOnlyList<PreviewApplied> Applied);

internal static class SpellAnalysis
{
    // configs (FNV of the config names; docs/re/abilities.md, RE.md section 2)
    internal const uint ChargeTimeConfig = 0x579b2657, FireTimeConfig = 0x41a7d373, WandConfig = 0x1e8302eb;
    // attributes (FNV of their declaration GUIDs; RE.md section 1)
    internal const uint DamageMod = 0xb86636b9, CritChance = 0x67369c1b, CritAdderMelee = 0xaca624c1, CritAdderRanged = 0xf07290d0,
        CritAdderMagic = 0x18f5e41f, CritDamageMod = 0x91b73308, MagicDamageMod = 0x222b02e3, SpellChargeMod = 0x4ecf6f15, SpellFireMod = 0x4cb92eb8;
    /// <summary>The magic helper's per-type attributes, k = 0..6 (cut, pierce, blunt, fire, ice, fog, lightning).</summary>
    internal static readonly uint[] MagicPerType = [0xff58fb8a, 0x5af32410, 0x84dbc34d, 0xa67e2fdc, 0x58522414, 0xacf728fc, 0x1103d389];
    internal const uint FloatAttr = 0xe89f7410, IntAttr = 0x9859f31e;

    // natives the classifier tells apart (tools/impact/data/natives.json)
    private const uint SendBaseHitEvent = 0x6b4da871, ForEachHitEvent = 0x9f34f4ea, ForEachHitEventInStream = 0x72fdd0f5,
        HasWeaponCategory = 0x42c15437, HasWeaponCategoryType = 0xb67b054f, GetWeaponBaseDamage = 0x194ae077, RemoveBuff = 0xca687904,
        ConsumeItem = 0xa0209dda;

    // every native tools/impact knows (107); another hash is a native Kiln has not looked at
    private static readonly HashSet<uint> Known =
    [
        0x01d09759, 0x0294c6df, 0x044e4187, 0x0afc5954, 0x0d3c48b1, 0x0f150d49, 0x19143416, 0x194ae077, 0x1b467fe0, 0x1bed77df,
        0x1c9ae6cf, 0x1f5adf94, 0x22a62ea4, 0x236b6555, 0x265d26d5, 0x283aba15, 0x2d3e3e5f, 0x31fb9991, 0x39ee6f5d, 0x3e1c0b5d,
        0x42c15437, 0x44396293, 0x45dbf538, 0x4adde30c, 0x4b131213, 0x52de54cc, 0x530b5054, 0x53f7fdba, 0x55d4c71d, 0x59edd145,
        0x5fdbd8ee, 0x61946152, 0x61b11b03, 0x63b0d4c7, 0x640f8053, 0x67eed8fe, 0x69190348, 0x695e7565, 0x6b4da871, 0x6e453d91,
        0x72fdd0f5, 0x78244a69, 0x798388df, 0x79b5a97b, 0x79fb429b, 0x7f11f072, 0x7fca1b56, 0x8469973d, 0x84891ee2, 0x866dfbeb,
        0x90cf9818, 0x9127757a, 0x91f30b26, 0x92bf9f5b, 0x93853d29, 0x93e40aa9, 0x947a6bd5, 0x9866d55a, 0x9870a3b4, 0x9aabd181,
        0x9dcb0a66, 0x9f34f4ea, 0xa0209dda, 0xa18f5959, 0xa385dcb9, 0xa5e145f8, 0xa5ff238b, 0xa8787e70, 0xac31b17d, 0xad415283,
        0xaf655170, 0xb04d0e7a, 0xb67b054f, 0xb8329a37, 0xbb6e8623, 0xbd6aa1d0, 0xbe0e869d, 0xbe4ece89, 0xbf5ad13b, 0xc19163a7,
        0xc24cb9bb, 0xc5453cfb, 0xc691c4da, 0xca687904, 0xcf3810a6, 0xd0a532b0, 0xd2d5826e, 0xd367cdeb, 0xd471249f, 0xd6bb2b78,
        0xd8e52c57, 0xda5e432a, 0xdb35d7c9, 0xdb41ca5b, 0xdb4bf324, 0xe27c52c3, 0xe41652a7, 0xe56d6397, 0xe7397efa, 0xe8573fe7,
        0xe8912af0, 0xec2558de, 0xee3b6ad1, 0xf39c6af3, 0xf52a5619, 0xf56c44f1, 0xf976c136,
    ];

    internal static uint IdOf(ReadOnlySpan<byte> guid16) => AbilitiesNative.Fnv(guid16.ToArray());

    private static Guid? GuidOf(byte[]? b) => b is { Length: 16 } ? new Guid(b) : null;

    private static long? TimeOf(byte[]? b) => b is { Length: 8 } ? BinaryPrimitives.ReadInt64LittleEndian(b) : null;

    /// <summary>Configs bound in the game's order (docs/re/abilities.md section 1): the template's, then the used item's
    /// (the staff), then the ammunition's (the spell); a later one overrides an id they share.</summary>
    internal static IReadOnlyDictionary<uint, byte[]?> Bind(params IReadOnlyDictionary<uint, byte[]?>[] layers)
    {
        var d = new Dictionary<uint, byte[]?>();
        foreach (var l in layers)
            foreach (var (k, v) in l) d[k] = v;
        return d;
    }

    // ---- the spell's shape ----

    // one applyBuff call of the spell's entities that can run for the neutral target
    private sealed record BuffCall(uint Id, bool WithDamage, bool OnCaster, long? Life);

    /// <summary>The spell's damage site and its hits per cast on one target: the spell item's placed entity (what a cast
    /// spawns), its program's applyDamage calls and the entities its spawnEntity calls make, with the staff's and the
    /// spell's configs (the spawnEntity helper passes the used items on, docs/re/abilities.md section 2). The calls that can
    /// run for the neutral target are the ones on a path that takes its branches: not blocked, the constant bool configs as
    /// bound. Damage sites of one instance that differ only in where they hit are one site.</summary>
    internal static SpellShape Shape(IPreviewData d, PreviewItemData staff, PreviewItemData spell)
    {
        var buffCalls = new List<BuffCall>();
        List<PreviewApplied> Applied() => buffCalls.GroupBy(c => c.Id).Select(g => AppliedOf(d, g.Key, g.ToList())).ToList();
        if (spell.PlacedEntity == Guid.Empty)
            return new SpellShape(null, spell.ImpactEvents > 0 ? ChannelWhy(spell.ImpactEvents)
                : "the spell spawns no entity of its own (a summon, a totem or an effect on the caster)", null, null, []);
        var sites = new List<(PreviewSite Site, Rerun? Rerun, long? Life, long? Clear)>();
        string? why = null;
        var spawnsAgain = false;
        var unreachable = 0;
        void Walk(Guid g, int depth)
        {
            if (why is not null) return;
            if (depth > 4) { why = "its entities spawn more than four levels deep"; return; }
            var t = d.Template(g);
            if (t is null) { why = $"its template {g} is not loaded"; return; }
            if (t.Program == Guid.Empty) return;
            var p = d.Program(t.Program);
            if (p is null) { why = $"the program {t.Program} of {t.Name} is not loaded"; return; }
            var cfg = Bind(t.Configs, staff.Configs, spell.Configs);
            long? clear = null;
            // this instance's own sites: an entity it spawns is an impact of its own, with a hit set and a re-hit timer of its own
            var first = sites.Count;
            var own = new List<(PreviewSite Site, Rerun? Rerun)>();
            foreach (var c in p.Calls)
            {
                if (c.Shutdown) continue;
                var watched = c.Native is ImpactProgramModel.ApplyDamage or ImpactProgramModel.ApplyBuff or ImpactProgramModel.SpawnEntity
                    or ImpactProgramModel.ClearConsecutiveHits;
                if (!watched) continue;
                if (c.Args.Length == 0) { why = $"{t.Name}: the arguments of a call are not plain variables"; return; }
                if (p.Reachable(c, cfg) == false)
                {
                    if (c.Native == ImpactProgramModel.ApplyDamage) unreachable++;
                    continue;
                }
                switch (c.Native)
                {
                    case ImpactProgramModel.ClearConsecutiveHits:
                        clear = TimeOf(p.Start(c.Args[0], cfg));
                        break;
                    case ImpactProgramModel.ApplyDamage:
                        own.Add((new PreviewSite(p, c, cfg, t.Name), p.Reruns(c, cfg)));
                        break;
                    case ImpactProgramModel.ApplyBuff:
                        if (GuidOf(p.Start(c.Args[0], cfg)) is not { } buff || buff == Guid.Empty) break;
                        var target = p.WrittenBy(c.Args[1])?.Native;
                        buffCalls.Add(new BuffCall(IdOf(buff.ToByteArray()), c.Args[2] >= 0,
                            target is ImpactProgramModel.GetRoot or ImpactProgramModel.GetParent or ImpactProgramModel.GetSelf,
                            c.Args[4] < 0 ? d.Buff(IdOf(buff.ToByteArray()))?.DefaultLifeNs : TimeOf(p.Start(c.Args[4], cfg))));
                        break;
                    case ImpactProgramModel.SpawnEntity:
                        if (GuidOf(p.Start(c.Args[5], cfg)) is not { } child) { why = $"{t.Name} spawns a template its program computes"; return; }
                        if (child == Guid.Empty) break;
                        if (p.OnCycle(c, cfg) != false) spawnsAgain = true;
                        Walk(child, depth + 1);
                        break;
                }
            }
            // the sites of one instance that differ only in where they hit (the target they name, the hit reaction) land the same hit,
            // and the game keeps one hit per target and impact in a step: they are one site (Lightburst: four sites by faction). The
            // merged site runs again when one of them runs again, or one runs after another; in a later step that is another hit
            var groups = new List<List<(PreviewSite Site, Rerun? Rerun)>>();
            foreach (var s in own)
                if (groups.Find(gr => SameHit(gr[0].Site, s.Site)) is { } same) same.Add(s);
                else groups.Add([s]);
            var merged = new List<(PreviewSite, Rerun?, long?, long?)>();
            foreach (var gr in groups)
            {
                Rerun? rerun = Rerun.None;
                foreach (var a in gr)
                {
                    rerun = rerun is { } r0 && a.Rerun is { } ra ? r0 | ra : null;
                    foreach (var b in gr)
                        if (!ReferenceEquals(a.Site.Call, b.Site.Call))
                            rerun = rerun is { } r1 && p.Follows(a.Site.Call, b.Site.Call, cfg) is { } rb ? r1 | rb : null;
                }
                merged.Add((gr[0].Site, rerun, t.LifeNs, clear));
            }
            sites.InsertRange(first, merged);
        }
        Walk(spell.PlacedEntity, 0);
        if (why is not null) return new SpellShape(null, why, null, null, Applied());
        if (sites.Count == 0)
            return new SpellShape(null, unreachable > 0 ? "the spell's damage (applyDamage) sits behind a branch the neutral target does not take (a hit it blocks)"
                : "the spell's entities have no damage site (applyDamage)", null, null, Applied());
        if (sites.Count > 1)
            return new SpellShape(null, $"{sites.Count} damage sites ({string.Join(", ", sites.Select(s => s.Site.Entity).Distinct())}) can hit the neutral target: which of them land on one target is not decoded",
                null, null, Applied());
        var (site, rerun, lifeNs, clearNs) = sites[0];
        if (site.Call.Args[14] != site.Program.FirstDamageVar)
            return new SpellShape(null, $"{site.Entity}'s hit does not take the variable the game writes the items' damage into", null, null, Applied());
        if (site.Program.Written(site.Call.Args[14]))
            return new SpellShape(null, $"{site.Entity}'s program changes the damage its hit takes as it runs", null, null, Applied());
        string? hitsWhy = null;
        if (rerun is null)
            hitsWhy = $"{site.Entity}'s program uses subroutines, whose control flow Kiln does not follow";
        else if ((rerun & Rerun.LaterStep) != 0)
            hitsWhy = ZoneWhy(site, clearNs, lifeNs);
        else if (spawnsAgain)
            hitsWhy = "an entity of the spell can spawn the damage entity more than once";
        else if (spell.SpawnsVary > 0)
            hitsWhy = "how many times one cast spawns the spell's entity depends on its sequence's spawn count range, chance or skill and tag conditions";
        else if (spell.SpawnEvents != 1)
            hitsWhy = spell.SpawnEvents == 0 ? "the spell's sequences do not spawn its entity themselves" : $"one cast spawns the spell's entity {spell.SpawnEvents} times, each its own impact that lands at most one hit on a target; how many land on one target (at most {spell.SpawnEvents}) depends on where they land";
        else if (spell.OtherSpawns > 0 || spell.ImpactEvents > 0)
            hitsWhy = $"the spell's sequences also start {spell.OtherSpawns + spell.ImpactEvents} other entit(ies) or impact(s), whose hits Kiln does not follow";
        // a hit the program makes again in the same step (a pass over the step's collision events) lands once: the game keeps the
        // largest hit of one impact on one target in a step (combat/HitConclusion), so a cast lands one hit on the target
        return new SpellShape(site, null, hitsWhy is null ? 1 : null, hitsWhy, Applied());
    }

    // two applyDamage calls of one program whose arguments are the same variables apart from the target, the hit reaction and the
    // wasBlocked output: the same hit on whichever target they name
    private static bool SameHit(PreviewSite a, PreviewSite b)
    {
        if (a.Program != b.Program || a.Call.Args.Length != b.Call.Args.Length) return false;
        for (var k = 0; k < a.Call.Args.Length; k++)
            if (k is not (0 or 2 or 13) && a.Call.Args[k] != b.Call.Args[k]) return false;
        return true;
    }

    private static string ChannelWhy(int impacts) =>
        $"a channelled spell: its cast sequence starts {impacts} impact(s) of its own inside Loop events that stay alive while the cast is held, so the number "
        + "of hits depends on how long the player channels, and the repeat's period is the sequence loop's timing, which Kiln has not decoded on this build";

    // a damage call that can run in a later step: the zone's re-hit rule bounds the hits, the simulation's steps decide them
    private static string ZoneWhy(PreviewSite site, long? clearNs, long? lifeNs)
    {
        var a = site.Call.Args;
        var ignores = a.Length > 23 && a[23] >= 0 && site.Program.Start(a[23], site.Configs) is { Length: >= 1 } ic && ic[0] != 0;
        var why = $"a zone: {site.Entity} can hit the same target again" + (clearNs is { } cn ? $" (it forgets its hits every {cn / 1e9:0.###} s)" : "")
            + (lifeNs is { } ln ? $" during its lifetime of {ln / 1e9:0.###} s" : "");
        // the hit set forgets an entry once it is a re-hit timer old, so two hits on one target are at least a timer apart: at most
        // lifetime / timer + 1 hits (RE.md "Zones"); which step the next one lands in depends on the simulation step length
        if (ignores && clearNs is > 0 && lifeNs is > 0)
            why += $"; one target takes at most {lifeNs.Value / clearNs.Value + 1} hits from it, and how many depends on when it is in the zone and on the simulation's step length, which are not fixed";
        else why += "; how many hits one target takes is not decoded";
        return why;
    }

    // an effect the hit puts on: its kind from the effect's own program, else from the hit's calls
    private static PreviewApplied AppliedOf(IPreviewData d, uint id, IReadOnlyList<BuffCall> calls)
    {
        var life = calls.Select(c => c.Life).Distinct().Count() == 1 ? calls[0].Life : null;
        var onCaster = calls.All(c => c.OnCaster);
        var buff = d.Buff(id);
        // a buff type with no program of its own (impact empty) has nothing that could hit again: whatever damage the hit hands it,
        // it does not deal damage over time
        if (buff is { Program: var none } && none == Guid.Empty)
            return new PreviewApplied(id, onCaster ? PreviewAppliedKind.Buff : PreviewAppliedKind.Debuff, life)
            {
                NotPeriodicWhy = "the effect runs no program of its own, so it deals no damage over time",
            };
        var program = buff is { } b ? d.Program(b.Program) : null;
        if (buff is not null && program is { Opaque: false })
        {
            // the effect's structure, not the neutral target's: a damage-over-time effect that only ticks on some factions is still one
            var hits = program.Calls.Where(c => !c.Shutdown && c.Native == ImpactProgramModel.ApplyDamage).ToList();
            var loops = hits.Where(c => program.Reruns(c, null) is { } r && (r & Rerun.LaterStep) != 0).ToList();
            if (loops.Count > 0)
                return new PreviewApplied(id, PreviewAppliedKind.Periodic, life) { IntervalWhy = IntervalWhyOf(program), DamageWhy = DamageWhyOf(program, loops[0]) };
            return new PreviewApplied(id, onCaster ? PreviewAppliedKind.Buff : PreviewAppliedKind.Debuff, life)
            {
                NotPeriodicWhy = hits.Count > 0 ? "its own program deals its damage once, not over time" : null,
            };
        }
        // the effect's program is not readable: the hit's own calls decide, when they agree
        var withDamage = calls.Count(c => c.WithDamage);
        if (withDamage == calls.Count)
            return new PreviewApplied(id, PreviewAppliedKind.Periodic, life)
            {
                IntervalWhy = "the effect's own program is not readable, so the time between its ticks is not known",
                DamageWhy = "the effect's own program is not readable, so the damage of a tick is not known",
            };
        return new PreviewApplied(id, onCaster ? PreviewAppliedKind.Buff : PreviewAppliedKind.Debuff, life)
        {
            NotPeriodicWhy = withDamage == 0 ? null : "the effect's own program is not readable, and the hit applies it with and without damage of its own by a branch Kiln cannot decide",
        };
    }

    // a damage-over-time program waits, then hits, in a loop: the gap between two hits is the wait ended at a simulation step
    private static string IntervalWhyOf(ImpactProgramModel p) =>
        $"the effect's own program ({p.Guid.ToString()[..8]}) hits in a loop that waits between hits, and a wait ends at a simulation step, a varying number of the game's 1/60 s clock ticks: the time between two ticks is the wait rounded up to steps, not an exact figure";

    private static string DamageWhyOf(ImpactProgramModel p, ImpactCall hit)
    {
        var who = hit.Args.Length > 1 ? p.WrittenBy(hit.Args[1])?.Native : null;
        var attacker = who switch
        {
            ImpactProgramModel.GetSelf => "the effect's own entity",
            ImpactProgramModel.GetParent => "the effect's parent entity",
            ImpactProgramModel.GetRoot => "the effect's root entity",
            _ => "an entity its program picks",
        };
        return $"the effect's own program ({p.Guid.ToString()[..8]}) deals each tick through the game's hit formula with {attacker} as the attacker, whose attributes (and so the tick's damage) Kiln has not decoded the source of";
    }

    // ---- effects ----

    /// <summary>What an effect's program does to the hit, by the game calls in it. <paramref name="live"/>: the variables of the
    /// running instance (a revert of what it applied); null: the effect is put on (an apply by its start values).</summary>
    internal static PreviewEffectClass Classify(PreviewEffectData e, ImpactProgramModel p, IReadOnlyList<byte[]>? live, Func<uint, bool> read)
    {
        var ops = new List<PreviewAttrOp>();
        bool skill = false, damage = false, hitEvents = false, held = false;
        string? unknown = null;
        uint? AttrAt(int v) => v < 0 ? null : (live is null ? p.Start(v, e.Configs) : v < live.Count ? live[v] : null) is { Length: 16 } b ? IdOf(b) : null;
        foreach (var c in p.Calls)
        {
            switch (c.Native)
            {
                case ImpactProgramModel.ApplyChange when !c.Shutdown:
                {
                    if (c.Args.Length < 7) { unknown ??= "its attribute change does not take plain variables"; break; }
                    var attr = AttrAt(c.Args[5] >= 0 ? c.Args[5] : c.Args[0]);
                    if (attr is not { } a) { unknown ??= "the attribute it changes is computed"; break; }
                    if (!read(a)) break;
                    if (p.HasBranches) { unknown ??= $"it changes the attribute 0x{a:x8} behind a branch or a loop"; break; }
                    if (live is not null)
                    {
                        if (c.Args[2] < 0 || c.Args[3] < 0 || p.Vars[c.Args[2]].Type != ImpactProgramModel.FloatType || live.Count <= Math.Max(c.Args[2], c.Args[3])
                            || live[c.Args[2]] is not { Length: 4 } s || live[c.Args[3]] is not { Length: >= 1 } sign)
                        { unknown ??= $"its stored change of 0x{a:x8} is not a float Kiln can read"; break; }
                        ops.Add(new PreviewAttrOp(e.Name, a, true, 0, BitConverter.ToSingle(s), sign[0] != 0));
                    }
                    else
                    {
                        if (p.Start(c.Args[1], e.Configs) is not { Length: >= 1 } op || c.Args[6] < 0 || p.Vars[c.Args[6]].Type != ImpactProgramModel.FloatType
                            || p.Start(c.Args[6], e.Configs) is not { Length: 4 } v)
                        { unknown ??= $"its change of 0x{a:x8} is not a fixed float"; break; }
                        ops.Add(new PreviewAttrOp(e.Name, a, false, op[0], BitConverter.ToSingle(v), false));
                    }
                    break;
                }
                case ImpactProgramModel.ApplyChange or ImpactProgramModel.RevertChange:
                    break;
                case ImpactProgramModel.ChangeAttribute or ImpactProgramModel.SetAttribute:
                {
                    var over = c.Native == ImpactProgramModel.ChangeAttribute && c.Args.Length == 6 ? c.Args[4] : -1;
                    var attr = c.Args.Length == 0 ? null : AttrAt(over >= 0 ? over : c.Args[0]);
                    if (attr is not { } a || read(a)) unknown ??= attr is { } x ? $"it changes the attribute 0x{x:x8} as it runs" : "the attribute it changes is computed";
                    break;
                }
                case ImpactProgramModel.AddSkillLevel or ImpactProgramModel.RevertAddSkillLevel:
                    skill = true;
                    break;
                case ImpactProgramModel.ApplyDamage or ImpactProgramModel.ApplyBuff or ImpactProgramModel.SpawnEntity or SendBaseHitEvent:
                    damage = true;
                    break;
                case ForEachHitEvent or ForEachHitEventInStream:
                    hitEvents = true;
                    break;
                case HasWeaponCategory or HasWeaponCategoryType or GetWeaponBaseDamage:
                    held = true;
                    break;
                case RemoveBuff or ConsumeItem:
                    unknown ??= "it removes a buff or uses up an item";
                    break;
                default:
                    if (!Known.Contains(c.Native)) unknown ??= $"it calls a native Kiln has not looked at (0x{c.Native:x8})";
                    break;
            }
        }
        PreviewEffectClass R(PreviewEffectRole role, string why) => new(role, ops, why) { Held = held };
        if (unknown is not null) return R(PreviewEffectRole.Unknown, unknown);
        if (skill) return R(PreviewEffectRole.Skill, "it raises a skill's level, whose effects Kiln does not evaluate");
        if (damage && hitEvents) return R(PreviewEffectRole.Proc, "it reacts to hits with damage, a buff or a spawn of its own");
        if (damage) return R(PreviewEffectRole.Unknown, "it deals damage, applies a buff or spawns an entity outside a hit");
        if (held) return R(PreviewEffectRole.ReadsHeld, "it checks the held weapon");
        return ops.Count > 0
            ? R(PreviewEffectRole.Attributes, string.Join(", ", ops.Select(o => $"0x{o.Attribute:x8}")))
            : R(PreviewEffectRole.None, "it does not change the hit or the cast times");
    }
}

/// <summary>The caster's attributes with the swap's changes made the game's way (pure apart from the reader): each change
/// sets one slot, then the group's formulas run from the last slot to the first (0x116480, 0x115bb0); when changes of one
/// group can come in any order, every order must give the same bits.</summary>
internal sealed class PreviewAttrs(IReadOnlyList<PreviewAttrGroup> groups, Func<string, uint, int?> read, IReadOnlyList<PreviewAttrOp> ops,
    IReadOnlyDictionary<uint, string>? blocked = null)
{
    private readonly Dictionary<PreviewAttrGroup, (int[]? Bits, string? Why)> _done = new();

    internal PreviewAttrGroup? GroupOf(uint id) => groups.FirstOrDefault(g => Array.IndexOf(g.Ids, id) >= 0);

    /// <summary>Every slot id of the groups holding these attributes (what a change must touch to matter).</summary>
    internal static HashSet<uint> Slots(IReadOnlyList<PreviewAttrGroup> groups, IEnumerable<uint> ids)
    {
        var set = new HashSet<uint>();
        foreach (var id in ids)
            if (groups.FirstOrDefault(g => Array.IndexOf(g.Ids, id) >= 0) is { } g) set.UnionWith(g.Ids);
            else set.Add(id);
        return set;
    }

    internal (float? Value, string? Why) Float(uint id)
    {
        var (bits, why) = Bits(id);
        return bits is { } b ? (BitConverter.Int32BitsToSingle(b), null) : (null, why);
    }

    internal (int? Value, string? Why) Bits(uint id)
    {
        var g = GroupOf(id);
        if (g is null) return (null, $"the attribute 0x{id:x8} is not in the game's attribute table");
        var i = Array.IndexOf(g.Ids, id);
        if (!_done.TryGetValue(g, out var r)) _done[g] = r = Resolve(g);
        return r.Bits is { } b ? (b[i], null) : (null, r.Why);
    }

    private (int[]? Bits, string? Why) Resolve(PreviewAttrGroup g)
    {
        if (blocked is not null)
            foreach (var id in g.Ids)
                if (blocked.TryGetValue(id, out var no)) return (null, no);
        var live = new int[g.Ids.Length];
        for (var i = 0; i < live.Length; i++)
        {
            if (read(g.Root, g.Ids[i]) is not { } v) return (null, $"the caster's attribute {g.Root} (0x{g.Ids[i]:x8}) is not readable");
            live[i] = v;
        }
        var mine = ops.Where(o => Array.IndexOf(g.Ids, o.Attribute) >= 0).ToArray();
        if (mine.Length == 0) return (live, null);
        var names = string.Join(", ", mine.Select(o => o.Effect).Distinct());
        if (g.Type != SpellAnalysis.FloatAttr) return (null, $"{names} change the whole-number attribute {g.Root}: not evaluated");
        if (mine.Any(o => g.Formulas[Array.IndexOf(g.Ids, o.Attribute)].Length > 0))
            return (null, $"{names} change a computed slot of {g.Root}: not evaluated");
        if (mine.Any(o => !o.Revert && o.Op is not (0 or 1 or 2))) return (null, $"{names} divide {g.Root}: not evaluated");
        if (mine.Length > 6) return (null, $"{mine.Length} changes of {g.Root}: too many orders to check");
        int[]? result = null;
        foreach (var order in Orders(mine.Length))
        {
            var slots = live.Select(BitConverter.Int32BitsToSingle).ToArray();
            foreach (var k in order)
            {
                var o = mine[k];
                var i = Array.IndexOf(g.Ids, o.Attribute);
                var s = slots[i];
                slots[i] = o.Revert ? (o.Added ? s - o.Value : s + o.Value) : o.Op switch { 0 => o.Value + s, 1 => s - o.Value, _ => o.Value * s };
                if (!PreviewMath.Recalc(g.Formulas, slots)) return (null, $"a formula of {g.Root} is one Kiln's interpreter does not run");
            }
            var bits = slots.Select(BitConverter.SingleToInt32Bits).ToArray();
            if (result is null) result = bits;
            else if (!result.AsSpan().SequenceEqual(bits))
                return (null, $"the result depends on the order in which the game takes off and puts on {names} (one rounding step)");
        }
        return (result, null);
    }

    private static IEnumerable<int[]> Orders(int n)
    {
        var a = Enumerable.Range(0, n).ToArray();
        yield return (int[])a.Clone();
        // Heap's algorithm
        var c = new int[n];
        for (var i = 1; i < n;)
        {
            if (c[i] < i)
            {
                var j = i % 2 == 0 ? 0 : c[i];
                (a[j], a[i]) = (a[i], a[j]);
                yield return (int[])a.Clone();
                c[i]++;
                i = 1;
            }
            else
            {
                c[i] = 0;
                i++;
            }
        }
    }
}
