// SPDX-License-Identifier: MIT
// kiln#166 offline: the spell preview's game arithmetic (PreviewMath), the impact program reader (ImpactProgramModel, on
// program blobs built here the way tools/impact writes them), the spell's shape, the perk classifier, the attribute swap
// and the whole evaluation on game data made by hand: a Fireball-like projectile that ends in an explosion, a zone, a
// random bolt and a channel; A -> B -> A gives each staff its own numbers; a perk Kiln cannot evaluate is a gap that
// names it. Real game data: SpellPreviewHostTests (KILN_ATTR_JSON).
using System.Buffers.Binary;
using System.Runtime.CompilerServices;
using System.Text.Json;
using Kiln;
using Xunit;

namespace Kiln.AbilitiesTests;

public sealed class SpellPreviewTests
{
    // ---- program blobs (docs/re/impact.md section 3: a 64-byte root, BlobArrays of {s32 offset from the field, u32 count}) ----

    private const uint IConst = 11, IConst0 = 12, Ecall = 19, Pop = 27, Rvm = 28, DSelf = 29, Halt = 30, Br = 8;

    internal sealed record V(uint Config, uint Type, int Size, byte[]? Init = null);

    private static uint[] Call(uint native, params int[] args)
    {
        var w = new List<uint>();
        for (var k = args.Length - 1; k >= 0; k--)
            if (args[k] < 0) w.Add(IConst0);
            else w.AddRange([IConst, 0xffff0000u | (uint)args[k]]);
        w.AddRange([Ecall, 0x5173u, native, Pop]);  // ECALL site, hash (docs/re/impact.md section 4)
        return [.. w];
    }

    private static int[] Args(int n, params (int Index, int Var)[] set)
    {
        var a = Enumerable.Repeat(-1, n).ToArray();
        foreach (var (i, v) in set) a[i] = v;
        return a;
    }

    internal static byte[] Blob(Guid guid, V[] vars, uint[] code, uint[]? shutdown = null)
    {
        shutdown ??= [Halt];
        var data = new List<byte>();
        var offsets = new int[vars.Length];
        for (var i = 0; i < vars.Length; i++)
        {
            while (data.Count % 16 != 0) data.Add(0);
            offsets[i] = data.Count;
            var init = vars[i].Init ?? new byte[vars[i].Size];
            data.AddRange(init.Take(vars[i].Size));
            for (var k = init.Length; k < vars[i].Size; k++) data.Add(0);
        }
        var b = new byte[64 + 4 * code.Length + 4 * shutdown.Length + 24 * vars.Length + data.Count];
        guid.ToByteArray().CopyTo(b, 4);
        var at = 64;
        void Arr(int field, int count, int size)
        {
            BinaryPrimitives.WriteInt32LittleEndian(b.AsSpan(field), at - field);
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(field + 4), (uint)count);
            at += count * size;
        }
        var codeAt = at;
        Arr(0x18, code.Length, 4);
        var shutAt = at;
        Arr(0x20, shutdown.Length, 4);
        var varAt = at;
        Arr(0x28, vars.Length, 24);
        var dataAt = at;
        Arr(0x30, data.Count, 1);
        for (var i = 0; i < code.Length; i++) BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(codeAt + 4 * i), code[i]);
        for (var i = 0; i < shutdown.Length; i++) BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(shutAt + 4 * i), shutdown[i]);
        for (var i = 0; i < vars.Length; i++)
        {
            var e = b.AsSpan(varAt + 24 * i);
            BinaryPrimitives.WriteUInt32LittleEndian(e, 0x1000u + (uint)i);
            BinaryPrimitives.WriteUInt32LittleEndian(e[4..], vars[i].Config);
            BinaryPrimitives.WriteUInt32LittleEndian(e[8..], vars[i].Type);
            BinaryPrimitives.WriteUInt16LittleEndian(e[12..], (ushort)vars[i].Size);
            BinaryPrimitives.WriteUInt16LittleEndian(e[14..], (ushort)offsets[i]);
        }
        data.ToArray().CopyTo(b, dataAt);
        return b;
    }

    private static byte[] F(float f) => BitConverter.GetBytes(f);
    private static byte[] U(uint v) => BitConverter.GetBytes(v);
    private static byte[] T(double seconds) => BitConverter.GetBytes((long)(seconds * 1e9));

    // ---- the game data ----

    private const uint FloatT = ImpactProgramModel.FloatType, GuidT = 0xa1a1a1a1, EntityT = 0xe0e0e0e0, OpT = 0x0b0b0b0b, CatT = 0xcacacaca,
        DamageT = ImpactProgramModel.DamageSetupType, TimeT = ImpactProgramModel.TimeType, BoolT = ImpactProgramModel.BoolType;
    private const uint AttackCfg = 0xa77ac000, CategoryCfg = 0x242c6bbe, ScaleAttrCfg = 0x5333fdf6, WeaponCatCfg = 0xf6b26932, AttrCfg = 0x36f0ee47,
        ValueCfg = 0x0a0c87e7;
    private const uint StaffItem = 0x11110001, FireballItem = 0x22220001, StaffCatMod = 0xf4669dfe;
    private const uint DmBase = 0xd0000001, DmMult = 0xd0000002, DmAdder = 0xd0000003, CcBase = 0xc0000001;

    private static readonly Guid IntGuid = new("11111111-0000-0000-0000-000000000001"), AdderGuid = new("11111111-0000-0000-0000-000000000002"),
        StaffCat = new("15ab545f-a83d-4a59-b3d5-a65b0fba0614"), BurnGuid = new("11111111-0000-0000-0000-000000000003"),
        Projectile = new("22222222-0000-0000-0000-000000000001"), Explosion = new("22222222-0000-0000-0000-000000000002"),
        Zone = new("22222222-0000-0000-0000-000000000003"), Bolt = new("22222222-0000-0000-0000-000000000004"),
        CritPerk = new("33333333-0000-0000-0000-000000000001"), SkillPerk = new("33333333-0000-0000-0000-000000000002"),
        MagicCritPerk = new("33333333-0000-0000-0000-000000000003");

    private static readonly uint IntAttr = SpellAnalysis.IdOf(IntGuid.ToByteArray()), CritAdder = SpellAnalysis.IdOf(AdderGuid.ToByteArray()),
        BurnId = SpellAnalysis.IdOf(BurnGuid.ToByteArray());

    private static uint W(uint op, int arg = 0) => op << 16 | (uint)arg;

    private sealed class Data : IPreviewData
    {
        public readonly Dictionary<uint, PreviewItemData> Items = new();
        public readonly Dictionary<Guid, PreviewTemplate> Templates = new();
        public readonly Dictionary<Guid, ImpactProgramModel> Programs = new();
        public readonly Dictionary<Guid, PreviewEffectData> Perks = new();
        public readonly Dictionary<uint, PreviewBuffData> Buffs = new();
        public PreviewItemData? Item(uint id) => Items.GetValueOrDefault(id);
        public PreviewTemplate? Template(Guid guid) => Templates.GetValueOrDefault(guid);
        public ImpactProgramModel? Program(Guid guid) => Programs.GetValueOrDefault(guid);
        public PreviewEffectData? Perk(Guid guid) => Perks.GetValueOrDefault(guid);
        public PreviewBuffData? Buff(uint id) => Buffs.GetValueOrDefault(id);
        public IReadOnlyList<PreviewAttrGroup> Groups { get; } =
        [
            new(SpellAnalysis.IntAttr, [IntAttr], [[]], "Intelligence"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.DamageMod, DmBase, DmMult, DmAdder], [[W(2, 1), W(2, 2), W(8), W(2, 3), W(6)], [], [], []], "DamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.CritChance, CcBase, CritAdder, SpellAnalysis.CritAdderMagic, SpellAnalysis.CritDamageMod],
                [[W(2, 1), W(2, 2), W(6)], [], [], [], []], "CritChance"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.MagicDamageMod, .. SpellAnalysis.MagicPerType], Enumerable.Repeat(Array.Empty<uint>(), 8).ToArray(), "MagicDamageMod"),
            new(SpellAnalysis.FloatAttr, [SpellAnalysis.SpellChargeMod, SpellAnalysis.SpellFireMod], [[], []], "RangedCombat"),
            new(SpellAnalysis.FloatAttr, [StaffCatMod], [[]], "WeaponCategoryDamageMod_Staff"),
        ];
        public float? PerPoint => 0.05f;
        public uint? CategoryMod(Guid category) => category == StaffCat ? StaffCatMod : null;

        public void Add(Guid g, byte[] blob) => Programs[g] = ImpactProgramModel.Decode(blob);
    }

    // the generic attribute perk (8607b130 on 27094742): getParent; applyAttributeValue(attributeRef, operation, valueStorage,
    // valueStorageSign, entity, Attribute (config 0x36f0ee47), Value (config 0x0a0c87e7)); the revert in shutdown
    private static readonly Guid AttrPerkProgram = new("8607b130-e64b-49a7-99c7-91e5c126e3ab");
    private static readonly V[] AttrPerkVars =
    [
        new(AttrCfg, GuidT, 16), new(ValueCfg, FloatT, 4), new(0, EntityT, 4), new(0, BoolT, 1), new(0, FloatT, 4), new(0, OpT, 4),
        new(0, GuidT, 16, new Guid("332b1328-ff95-42ee-b84d-f2476c99e35f").ToByteArray()),
    ];
    private static readonly int[] ApplyArgs = [6, 5, 4, 3, 2, 0, 1];

    private static byte[] AttrPerkBlob() => Blob(AttrPerkProgram, AttrPerkVars,
        [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, ApplyArgs), Halt],
        [.. Call(ImpactProgramModel.RevertChange, ApplyArgs), Halt]);

    private static Dictionary<uint, byte[]?> Cfg(params (uint Id, byte[]? Value)[] c) => c.ToDictionary(x => x.Id, x => x.Value);

    // the explosion's applyDamage (damage v0, attackMod v1, category v2, scale attribute v3, weapon category v4) and its burn
    private static readonly V[] HitVars =
    [
        new(0, DamageT, 52), new(AttackCfg, FloatT, 4, F(1f)), new(CategoryCfg, CatT, 4, U(0x10)), new(ScaleAttrCfg, GuidT, 16), new(WeaponCatCfg, GuidT, 16),
        new(0, GuidT, 16, BurnGuid.ToByteArray()), new(0, EntityT, 4), new(0, TimeT, 8, T(12)),
    ];
    private static uint[] HitCall(int attack = 1) => Call(ImpactProgramModel.ApplyDamage, Args(25, (6, attack), (11, 3), (14, 0), (15, 2), (16, 4)));
    private static uint[] BurnCall() => Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 6), (4, 7)));

    private static Data Game()
    {
        var d = new Data();
        // Fireball: a projectile that spawns its explosion once, then destroys itself
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), .. BurnCall(), DSelf, Rvm]));
        d.Templates[Projectile] = new PreviewTemplate(Projectile, "Fireball_Projectile", Projectile, 3_000_000_000, Cfg());
        d.Templates[Explosion] = new PreviewTemplate(Explosion, "Fireball_Explosion", Explosion, null, Cfg());
        d.Items[FireballItem] = new PreviewItemData(FireballItem, Projectile, Guid.Empty,
            Cfg((ScaleAttrCfg, IntGuid.ToByteArray()), (CategoryCfg, U(0x24)), (SpellAnalysis.ChargeTimeConfig, F(2.5f)), (SpellAnalysis.FireTimeConfig, F(1f))),
            [Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty], 1, 0) { AmmoType = 2 };
        d.Items[StaffItem] = new PreviewItemData(StaffItem, Guid.Empty, Guid.Empty,
            Cfg((WeaponCatCfg, StaffCat.ToByteArray()), (SpellAnalysis.ChargeTimeConfig, F(0f)), (SpellAnalysis.FireTimeConfig, F(0f))),
            [CritPerk, SkillPerk, Guid.Empty, Guid.Empty, Guid.Empty], 0, 0) { AmmoType = 2 };
        d.Add(AttrPerkProgram, AttrPerkBlob());
        d.Perks[CritPerk] = new PreviewEffectData("game:perk_critchance", "Critical Chance", DisplayNameSource.Catalog, PreviewEffectKind.Perk, AttrPerkProgram,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.1f))));
        d.Perks[MagicCritPerk] = new PreviewEffectData("game:perk_magiccrit", "Magic Critical Chance", DisplayNameSource.Catalog, PreviewEffectKind.Perk, AttrPerkProgram,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.05f))));
        var skill = new Guid("44444444-0000-0000-0000-000000000001");
        d.Add(skill, Blob(skill, [new(0xb4b12090, 0x5c5c5c5c, 4), new(0, 0x5c5c5c5c, 4)], [.. Call(ImpactProgramModel.AddSkillLevel, 0, 1), Halt]));
        d.Perks[SkillPerk] = new PreviewEffectData("game:perk_manacurrents", "Mana Currents", DisplayNameSource.Catalog, PreviewEffectKind.Perk, skill, Cfg());
        d.Buffs[BurnId] = new PreviewBuffData(BurnId, 9_000_000_000, "Burning", DisplayNameSource.Catalog);
        return d;
    }

    // the caster with staff A held (its critical perk running: it added 0.1 to CritChance_Adder) and Fireball equipped
    private static Dictionary<uint, int> Live() => new()
    {
        [IntAttr] = 20,
        [SpellAnalysis.DamageMod] = Bits(1f), [DmBase] = Bits(1f), [DmMult] = Bits(1f), [DmAdder] = Bits(0f),
        [SpellAnalysis.CritChance] = Bits(0.05f + 0.1f), [CcBase] = Bits(0.05f), [CritAdder] = Bits(0.1f), [SpellAnalysis.CritAdderMagic] = Bits(0.05f),
        [SpellAnalysis.CritDamageMod] = Bits(1.5f), [SpellAnalysis.MagicDamageMod] = Bits(1.1f),
        [SpellAnalysis.SpellChargeMod] = Bits(0.8f), [SpellAnalysis.SpellFireMod] = Bits(1f), [StaffCatMod] = Bits(1.25f),
    };

    private static int Bits(float f) => BitConverter.SingleToInt32Bits(f);

    private static PreviewCaster Caster(Dictionary<uint, int> live, bool heldChanges, bool spellEquipped = true, params PreviewRunning[] off) =>
        new((_, id) => live.TryGetValue(id, out var b) ? b : SpellAnalysis.MagicPerType.Contains(id) ? Bits(1f) : null, off, [], heldChanges, spellEquipped);

    // staff A's running critical perk: its instance's variables in program order (storage 0.1, added)
    private static PreviewRunning RunningCritPerk(Data d) => new(d.Perks[CritPerk] with { Name = "Critical Chance (held staff)" },
        [AdderGuid.ToByteArray(), F(0.1f), U(77), [1], F(0.1f), U(0), new byte[16]]);

    private static readonly ItemInstanceRef StaffA = new(new EntityRef(new EntityId(5101), IdentitySources.Stamp(EntitySourceOrder.Items, 7)), new ItemId(StaffItem)),
        StaffB = new(new EntityRef(new EntityId(5102), IdentitySources.Stamp(EntitySourceOrder.Items, 8)), new ItemId(StaffItem));

    private static SpellPreviewInput Input(Data d, ItemInstanceRef staff, int unlocked, PreviewCaster? caster) => new(
        new EntityId(1), 0xFEEDul, staff, "Apprentice Staff", DisplayNameSource.Catalog, 12, unlocked, ItemId.None,
        new PreviewItemDamage(14, new Dictionary<GearDamageKind, double>()),
        new ItemId(FireballItem), "Fireball I", DisplayNameSource.Catalog, 10, new PreviewItemDamage(94, new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 1 }),
        [], SpellTargetProfile.Neutral, 2, 0, 0)
    {
        Data = d, Caster = caster,
    };

    // ---- the game's arithmetic ----

    [Fact]
    public void TheHitFollowsTheGamesStepsAndRounding()
    {
        var raw = new float[PreviewMath.Kinds];
        raw[3] = 108f;
        Span<float> perType = [1f, 1f, 1f, 1f, 1f, 1f, 1f];
        // 108 x 2 (20 Intelligence at 0.05) x 1.25 (the staff category) = 270; magic 1.1: + 0.1 x 270 = 297; crit 1.5: + 0.5 x 270
        var (hit, crit) = PreviewMath.Hit(raw, PreviewMath.StatScale(20, 0.05f), 1.25f, null, 1f, true, 1.1f, perType, 1.5f);
        Assert.Equal(297, hit);
        Assert.Equal(432, crit);
        // the sum rounds half away from zero: 100.5 is 101
        raw[3] = 100.5f;
        Assert.Equal(101, PreviewMath.Hit(raw, null, null, null, 1f, false, 1f, perType, 1f).Hit);
    }

    [Fact]
    public void TheFormulaInterpreterAndTheCastTimeMatchTheGame()
    {
        // Clamp(Base x Mult + Adder, 0, Max): Load 1, Load 2, Multiply, Load 3, Add, Load0, Load 4, Clamp
        uint[] calc = [W(2, 1), W(2, 2), W(8), W(2, 3), W(6), W(1), W(2, 4), W(12)];
        Assert.Equal(0.5f, PreviewMath.Run(calc, [0f, 0.25f, 2f, 0.25f, 0.5f]));
        Assert.Equal(0.75f, PreviewMath.Run(calc, [0f, 0.25f, 2f, 0.25f, 1f]));
        Assert.Null(PreviewMath.Run([W(5, 0xffff), 0], [0f]));  // Push: not one Kiln runs
        // the larger time, through float seconds times the attribute: 2.5 s x 0.8 = 2 s
        Assert.Equal(2_000_000_000L, PreviewMath.CastTime(0, 2_500_000_000, 0.8f));
        Assert.Equal(2_500_000_000L, PreviewMath.CastTime(2_500_000_000, 1_000_000_000, 1f));
    }

    // ---- the program reader and the shape ----

    [Fact]
    public void AProgramIsReadBackWithItsCallsAndStartValues()
    {
        var p = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), .. BurnCall(), DSelf, Rvm]));
        var hit = Assert.Single(p.Calls, c => c.Native == ImpactProgramModel.ApplyDamage);
        Assert.Equal(25, hit.Args.Length);
        Assert.Equal(0, hit.Args[14]);
        Assert.Equal(-1, hit.Args[20]);
        Assert.Equal(0, p.FirstDamageVar);
        Assert.Equal(Rerun.None, p.Reruns(hit, Cfg()));
        // a bound config wins over the initial data
        Assert.Equal(F(1.5f), p.Start(1, Cfg((AttackCfg, F(1.5f)))));
        Assert.Equal(F(1f), p.Start(1, Cfg()));
        Assert.Equal((1f, 1f, false), p.FloatRange(1, Cfg()));
    }

    [Fact]
    public void ARandomBoltGivesTheRangeOfItsAttackModifier()
    {
        // attackMod = 1 + random x 0.2 (vars 8..12: out, op, a, b; random)
        V[] vars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0.2f))];
        uint[] code = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        var p = ImpactProgramModel.Decode(Blob(Bolt, vars, code));
        Assert.Equal((1f, 1.2f, true), p.FloatRange(8, Cfg()));

        var d = Game();
        d.Programs[Bolt] = p;
        d.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Bolt };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.True(r.HitMax.Value > r.Hit.Value);
        Assert.True(r.CritDamageMax.Value > r.CritDamage.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        Assert.Contains("random", r.ExpectedDamagePerCycle.Why);
    }

    [Fact]
    public void ARandomFactorWithoutSpreadIsNoRandomFactor()
    {
        // Fire Bolt's attackMod is AttackMod x (random x AttackVariation + 1) with AttackVariation 0: the same value for every
        // random number, so the hit has no range and its expected damage is a number
        V[] vars = [.. HitVars, new(0, FloatT, 4), new(0, OpT, 4, U(0)), new(0, FloatT, 4, F(1f)), new(0, FloatT, 4), new(0, OpT, 4, U(2)),
            new(0, FloatT, 4), new(0, FloatT, 4, F(0f))];
        uint[] code = [.. Call(ImpactProgramModel.RandomValue, 13), .. Call(ImpactProgramModel.MulValues, 11, 12, 13, 14),
            .. Call(ImpactProgramModel.AddValues, 8, 9, 10, 11), .. HitCall(8), DSelf, Rvm];
        var d = Game();
        d.Add(Bolt, Blob(Bolt, vars, code));
        d.Templates[Bolt] = new PreviewTemplate(Bolt, "Fire_Bolt", Bolt, null, Cfg());
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Bolt };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(r.Hit.Value, r.HitMax.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void AZoneThatCanHitAgainIsAGapWithItsLifetimeAndTimer()
    {
        var d = Game();
        SpellCombatPreview Zoned(byte ignore)
        {
            // vars 8: the re-hit timer (1 s), 9: ignoreConsecutiveHits
            V[] vars = [.. HitVars, new(0, TimeT, 8, T(1)), new(0, BoolT, 1, [ignore])];
            d.Add(Zone, Blob(Zone, vars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
                .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
            d.Templates[Zone] = new PreviewTemplate(Zone, "Ice_Blizzard_Zone", Zone, 12_000_000_000, Cfg());
            d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Zone };
            return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        }
        var r = Zoned(1);
        Assert.Equal(297.0, r.Hit.Value);  // one hit is known
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("zone", r.HitsPerCast.Why);
        Assert.Contains("every 1 s", r.HitsPerCast.Why);
        Assert.Contains("12 s", r.HitsPerCast.Why);
        // the zone's hit set forgets a hit once a timer old (IgnoreConsecutiveHits on), so a target takes at most lifetime / timer + 1 hits
        Assert.Contains("at most 13 hits", r.HitsPerCast.Why);
        Assert.Contains("step length", r.HitsPerCast.Why);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        // a hit that does not ignore consecutive hits can land every step: the timer bounds nothing
        var every = Zoned(0);
        Assert.DoesNotContain("at most", every.HitsPerCast.Why);
        Assert.Contains("not decoded", every.HitsPerCast.Why);
    }

    [Fact]
    public void AChannelledSpellNamesItsLoopAsTheGap()
    {
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { PlacedEntity = Guid.Empty, ImpactEvents = 2 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.Hit.Value);
        Assert.Contains("channelled", r.DamagePerSecond.Why);
        Assert.Contains("channelled", r.Hit.Why);
    }

    // ---- the whole preview ----

    [Fact]
    public void FireballOnTheHeldStaffGivesEveryNumber()
    {
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(108.0, r.BaseHitDamage.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Equal(297.0, r.HitMax.Value);
        Assert.Equal(432.0, r.CritDamage.Value);
        Assert.Equal(1.5, r.CritFactor.Value);
        var p = (double)(0.05f + 0.1f + 0.05f);
        Assert.Equal(p, r.CritProbability.Value!.Value, 6);
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal((1 - p) * 297 + p * 432, r.ExpectedDamagePerCycle.Value!.Value, 6);
        Assert.Equal(2.0, r.ChargeTime.Value);
        Assert.Equal(1.0, r.FireTime.Value);
        Assert.Null(r.CastInterval.Value);
        Assert.Null(r.DamagePerSecond.Value);
        var burn = Assert.Single(r.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, burn.Kind);
        Assert.Equal($"game:buff_{BurnId:x8}", burn.Id);
        Assert.Equal("Burning", burn.DisplayName);
        Assert.Equal(12.0, burn.Duration.Value);
        Assert.Equal(PreviewGap.NotApplicable, burn.TickInterval.Gap);
        Assert.Contains(r.Effects, e => e.Kind == PreviewEffectKind.CasterAttributes && e.Included);
    }

    [Fact]
    public void ABToAGivesEachStaffItsOwnNumbers()
    {
        var d = Game();
        var live = Live();
        // A held: its critical perk runs (CritChance 0.15); B has no perk unlocked: the swap takes A's 0.1 off
        var a = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(live, false)));
        var b = CombatPreview.Evaluate(Input(d, StaffB, 0, Caster(live, true, true, RunningCritPerk(d))));
        var again = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(live, false)));
        Assert.Equal((double)(0.05f + 0.1f + 0.05f), a.CritProbability.Value!.Value, 6);
        Assert.Equal((double)(0.05f + 0.05f), b.CritProbability.Value!.Value, 6);
        Assert.Equal(a.CritProbability, again.CritProbability);
        Assert.Equal(a.ExpectedDamagePerCycle, again.ExpectedDamagePerCycle);
        Assert.NotEqual(a.ExpectedDamagePerCycle, b.ExpectedDamagePerCycle);
        // B with the same perk unlocked: A's perk off, B's on, in either order the same bits as A
        var b1 = CombatPreview.Evaluate(Input(d, StaffB, 1, Caster(live, true, true, RunningCritPerk(d))));
        Assert.Equal(a.CritProbability, b1.CritProbability);
        Assert.Contains(b1.Effects, e => e.Id == "game:perk_critchance" && e.Included);
    }

    [Fact]
    public void APerkKilnCannotEvaluateIsAGapThatNamesIt()
    {
        var d = Game();
        // B with two perks unlocked: the second raises a skill's level
        var r = CombatPreview.Evaluate(Input(d, StaffB, 2, Caster(Live(), true, true, RunningCritPerk(d))));
        Assert.Null(r.Hit.Value);
        Assert.Equal(PreviewGap.NotMapped, r.Hit.Gap);
        Assert.Contains("Mana Currents", r.Hit.Why);
        Assert.Contains("Mana Currents", r.CritProbability.Why);
        Assert.Contains(r.Effects, e => e.Id == "game:perk_manacurrents" && !e.Included);
        Assert.Equal(108.0, r.BaseHitDamage.Value);  // the damage config does not depend on it
    }

    [Fact]
    public void AnUnequippedSpellsAttributePerkIsAGapThatNamesIt()
    {
        var d = Game();
        // a perk of the spell that changes an attribute of the critical chance's group: which perks of a spell that is not
        // equipped are unlocked is not known, so the numbers that read that group are gaps naming it
        d.Items[FireballItem] = d.Items[FireballItem] with { Perks = [MagicCritPerk, Guid.Empty, Guid.Empty, Guid.Empty, Guid.Empty] };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false, spellEquipped: false)));
        Assert.Null(r.CritProbability.Value);
        Assert.Contains("Magic Critical Chance", r.CritProbability.Why);
        Assert.Contains("Magic Critical Chance", r.CritDamage.Why);
        Assert.Equal(297.0, r.Hit.Value);  // the hit does not read that group
        Assert.Contains(r.Effects, e => e.Id == "game:perk_magiccrit" && !e.Included);
        // equipped, it runs now: in the caster's attributes as they are
        var equipped = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.NotNull(equipped.CritProbability.Value);
    }

    [Fact]
    public void TheCastTimesAreGapsWhenTheBuildOrTheItemsSaySo()
    {
        var d = Game();
        d.Items[StaffItem] = d.Items[StaffItem] with { Configs = Cfg((WeaponCatCfg, StaffCat.ToByteArray()), (SpellAnalysis.WandConfig, F(1f))) };
        var wand = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Contains("wand", wand.ChargeTime.Why);
        var noCode = CombatPreview.Evaluate(Input(Game(), StaffA, 1, Caster(Live(), false)) with { CastCodeWhy = "not verified (capability combat.preview_cast)", HitCodeWhy = "not verified (capability combat.preview_hit)" });
        Assert.Contains("combat.preview_cast", noCode.ChargeTime.Why);
        Assert.Contains("combat.preview_hit", noCode.Hit.Why);
        Assert.Contains("combat.preview_hit", noCode.CritProbability.Why);
    }

    [Fact]
    public void TheAttributeSwapNeedsEveryOrderToAgree()
    {
        PreviewAttrGroup g = new(SpellAnalysis.FloatAttr, [0xa0, 0xa1], [[], []], "Test");
        Func<string, uint, int?> read = (_, id) => id == 0xa0 ? Bits(1f) : Bits(0f);
        // add 0.5 and multiply by 2: (1 + 0.5) x 2 is not 1 x 2 + 0.5
        var mixed = new PreviewAttrs([g], read, [new("Plus", 0xa0, false, 0, 0.5f, false), new("Twice", 0xa0, false, 2, 2f, false)]);
        Assert.Null(mixed.Float(0xa0).Value);
        Assert.Contains("order", mixed.Float(0xa0).Why);
        // take 0.25 off and add 0.5: any order gives 1.25
        var adds = new PreviewAttrs([g], read, [new("Off", 0xa0, true, 0, 0.25f, true), new("On", 0xa0, false, 0, 0.5f, false)]);
        Assert.Equal(1.25f, adds.Float(0xa0).Value);
        // a group a blocked attribute is in is a gap with its reason
        var blocked = new PreviewAttrs([g], read, [], new Dictionary<uint, string> { [0xa1] = "Perk X changes it" });
        Assert.Equal("Perk X changes it", blocked.Float(0xa0).Why);
    }

    [Fact]
    public void TheClassifierReadsTheGenericPerkBothWays()
    {
        var d = Game();
        var p = d.Programs[AttrPerkProgram];
        var on = SpellAnalysis.Classify(d.Perks[CritPerk], p, null, id => id == CritAdder);
        Assert.Equal(PreviewEffectRole.Attributes, on.Role);
        var op = Assert.Single(on.Ops);
        Assert.Equal((CritAdder, false, 0, 0.1f), (op.Attribute, op.Revert, op.Op, op.Value));
        var off = SpellAnalysis.Classify(d.Perks[CritPerk], p, RunningCritPerk(d).Vars, id => id == CritAdder);
        var rev = Assert.Single(off.Ops);
        Assert.Equal((CritAdder, true, 0.1f, true), (rev.Attribute, rev.Revert, rev.Value, rev.Added));
        // an attribute the preview does not read changes nothing
        Assert.Equal(PreviewEffectRole.None, SpellAnalysis.Classify(d.Perks[CritPerk], p, null, _ => false).Role);
    }

    // ---- review-166: inputs that would have shown a number the game does not compute ----

    private const uint CreateDamageSetup = 0x947a6bd5, FetchAttribute = 0xdb35d7c9, HasWeaponCategory = 0x42c15437, ForEachHitEvent = 0x9f34f4ea;

    [Fact]
    public void AHealingShareMakesTheHitAGap()
    {
        // applyDamage drops every kind of damage of a hit whose damage config has healing: a fire spell with a healing share heals
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            SpellDamage = new PreviewItemDamage(94, new Dictionary<GearDamageKind, double> { [GearDamageKind.Fire] = 1, [GearDamageKind.Healing] = 0.5 }),
        });
        Assert.Null(r.Hit.Value);
        Assert.Contains("healing", r.Hit.Why);
        Assert.Null(r.CritDamage.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void WholeNumberDamageOfTheItemsMakesTheHitAGap()
    {
        // the game's sum takes the wood, stone, metal and explosion numbers the damage writer puts in
        var d = Game();
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)) with
        {
            StaffDamage = new PreviewItemDamage(14, new Dictionary<GearDamageKind, double> { [GearDamageKind.Explosion] = 20 }),
        });
        Assert.Null(r.Hit.Value);
        Assert.Contains("explosion", r.Hit.Why);
        Assert.Equal(108.0, r.BaseHitDamage.Value);
    }

    [Fact]
    public void AVariableTheProgramWritesIsNotAStartValue()
    {
        // createDamageSetup into the first DamageSetup variable: the hit takes the program's damage, not the items'
        var d = Game();
        d.Add(Explosion, Blob(Explosion, HitVars, [.. Call(CreateDamageSetup, Args(14, (0, 0))), .. HitCall(), .. BurnCall(), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.Hit.Value);
        Assert.Contains("changes the damage", r.Hit.Why);
        // an attack modifier fetchAttribute writes
        var fetched = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. Call(FetchAttribute, 1, -1, 6), .. HitCall(), DSelf, Rvm]));
        Assert.Null(fetched.Start(1, Cfg()));
        Assert.Null(fetched.FloatRange(1, Cfg()));
        Assert.NotNull(fetched.Start(3, Cfg()));
        // a COPY's destination (found by name), and a variable a native Kiln does not know takes
        V[] vars = [.. HitVars, new(0, FloatT, 4, F(2f))];
        var copied = ImpactProgramModel.Decode(Blob(Explosion, vars, [16, 0x1008, 0x1001, .. HitCall(), DSelf, Rvm]));
        Assert.Null(copied.Start(1, Cfg()));
        var unknown = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. Call(0xdeadbeef, 4), .. HitCall(), DSelf, Rvm]));
        Assert.Null(unknown.Start(4, Cfg()));
        Assert.NotNull(unknown.Start(3, Cfg()));
        // a frame opcode (LOAD): the control flow is not followed
        var framed = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), DSelf, Rvm, 21, 0]));
        Assert.True(framed.HasBranches);
        Assert.Null(framed.Reruns(framed.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage), Cfg()));
    }

    [Fact]
    public void AVisceralHitIsAGap()
    {
        var d = Game();
        SpellCombatPreview With(uint type)
        {
            V[] vars = [.. HitVars, new(0, OpT, 4, U(type))];
            d.Add(Explosion, Blob(Explosion, vars, [.. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (22, 8))), DSelf, Rvm]));
            return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        }
        var visceral = With(1);
        Assert.Null(visceral.Hit.Value);
        Assert.Contains("visceral", visceral.Hit.Why);
        Assert.Equal(297.0, With(0).Hit.Value);  // None: no step
    }

    [Fact]
    public void AStayingEffectThatChecksTheHeldWeaponIsAGapWhenTheWeaponChanges()
    {
        // a talent that adds to the critical chance behind a held-weapon check: what it does with the previewed staff is not
        // known, so the numbers that read the caster's attributes are gaps naming it
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000001");
        V[] vars = [.. AttrPerkVars, new(0, BoolT, 1), new(0, GuidT, 16, StaffCat.ToByteArray())];
        uint[] head = [.. Call(HasWeaponCategory, 7, 8)[..^1], 10];  // BRF over the change
        uint[] body = [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, ApplyArgs)];
        d.Add(g, Blob(g, vars, [.. head, (uint)(head.Length + 1 + body.Length), .. body, Halt]));
        var talent = new PreviewEffectData("game:talent_staffcrit", "Staff Focus", DisplayNameSource.Catalog, PreviewEffectKind.Talent, g,
            Cfg((AttrCfg, AdderGuid.ToByteArray()), (ValueCfg, F(0.1f))));
        var b = CombatPreview.Evaluate(Input(d, StaffB, 1, Caster(Live(), true, true, RunningCritPerk(d)) with { Standing = [talent] }));
        Assert.Null(b.CritProbability.Value);
        Assert.Contains("Staff Focus", b.CritProbability.Why);
        Assert.Contains(b.Effects, e => e.Id == "game:talent_staffcrit" && !e.Included);
        // the held staff stays: the talent is in the caster's attributes as they are
        Assert.NotNull(CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false) with { Standing = [talent] })).CritProbability.Value);
    }

    [Fact]
    public void ARunningChangeWithoutItsStorageIsAGapNotAnError()
    {
        // applyAttributeValue with its stored amount and sign unconnected: the running instance's change cannot be read back
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000003");
        d.Add(g, Blob(g, AttrPerkVars, [.. Call(ImpactProgramModel.GetParent, 2), .. Call(ImpactProgramModel.ApplyChange, 6, 5, -1, -1, 2, 0, 1), Halt]));
        var c = SpellAnalysis.Classify(d.Perks[CritPerk], d.Programs[g], RunningCritPerk(d).Vars, id => id == CritAdder);
        Assert.Equal(PreviewEffectRole.Unknown, c.Role);
    }

    [Fact]
    public void OtherEntitiesOrImpactsOfTheCastMakeTheHitsPerCastAGap()
    {
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { ImpactEvents = 1 };
        var impact = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, impact.Hit.Value);
        Assert.Null(impact.HitsPerCast.Value);
        Assert.Null(impact.ExpectedDamagePerCycle.Value);
        d.Items[FireballItem] = d.Items[FireballItem] with { ImpactEvents = 0, OtherSpawns = 2 };
        var spawns = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(spawns.HitsPerCast.Value);
        Assert.Contains("other", spawns.HitsPerCast.Why);
    }

    [Fact]
    public void SeveralSpawnsOfOneCastBoundTheHitsOnOneTarget()
    {
        // Meteor: ten explosions, each its own impact (a hit set of its own) that lands at most one hit on a target
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { SpawnEvents = 10 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("at most 10", r.HitsPerCast.Why);
    }

    [Fact]
    public void ASpawnThatIsNotExactlyOneMakesTheHitsPerCastAGap()
    {
        // a SpawnEntityEvent of the spell's entity with a count range, a chance under 1 or a skill or tag condition: how many entities
        // one cast spawns is not one for sure (review-166-m2)
        var d = Game();
        d.Items[FireballItem] = d.Items[FireballItem] with { SpawnsVary = 1 };
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("chance", r.HitsPerCast.Why);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void AProcOfTheWornGearMakesTheExpectedDamageAGap()
    {
        var d = Game();
        var g = new Guid("55555555-0000-0000-0000-000000000002");
        d.Add(g, Blob(g, [new(0, EntityT, 4)], [.. Call(ForEachHitEvent, Args(25)), .. Call(ImpactProgramModel.ApplyDamage, Args(25)), Halt]));
        var ring = new PreviewRunning(new PreviewEffectData("0x77", "Venom Ring", DisplayNameSource.Derived, PreviewEffectKind.CasterAttributes, g, Cfg()), [new byte[4]]);
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false) with { Worn = [ring] }));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        Assert.Contains("Venom Ring", r.ExpectedDamagePerCycle.Why);
    }

    // ---- M2: the control flow of the real programs (out/spell-preview-166-m2/RE.md) ----

    private const uint GLoad = 22, LTime = 25, IAdd = 1, ILeq = 7, Dup = 17, BrT = 9, BrF = 10;
    private const uint ForEachCollision = 0xd0a532b0, HasFaction = 0x695e7565;

    /// <summary>A program's code with labels (a branch's operand is the word index of its label).</summary>
    private sealed class Asm
    {
        private readonly List<uint> _w = [];
        private readonly Dictionary<string, int> _at = new();
        private readonly List<(int Slot, string Label)> _fix = [];
        public Asm Raw(params uint[] w) { _w.AddRange(w); return this; }
        public Asm Label(string l) { _at[l] = _w.Count; return this; }
        public Asm Jump(uint op, string l) { _w.Add(op); _fix.Add((_w.Count, l)); _w.Add(0); return this; }
        public Asm Call(uint native, params int[] args) => Raw(SpellPreviewTests.Call(native, args));
        /// <summary>A call whose result is branched on (the ECALL's result stays on the stack).</summary>
        public Asm CallKeep(uint native, params int[] args) => Raw(SpellPreviewTests.Call(native, args)[..^1]);
        public Asm GLoadVar(int v) => Raw(GLoad, 0xffff0000u | (uint)v);
        /// <summary>The game's wait loop (80a2448f): gload t; ltime; iadd; L: dup; ltime; ileq; brt done; rvm; br L; done: pop.</summary>
        public Asm Wait(int timeVar, string id) => GLoadVar(timeVar).Raw(LTime, IAdd).Label("w" + id).Raw(Dup, LTime, ILeq).Jump(BrT, "d" + id).Raw(Rvm)
            .Jump(Br, "w" + id).Label("d" + id).Raw(Pop);
        public uint[] Done()
        {
            foreach (var (slot, label) in _fix) _w[slot] = (uint)_at[label];
            return [.. _w];
        }
    }

    // 80a2448f's shape: a wait, then one pass over the collision stream (applyDamage per event, a buff by DebuffCanBeBlocked and
    // wasBlocked), a wait, the spawn, DSELF. vars: HitVars (0-7), wasBlocked 8, WaitTime 9, PostWaitTime 10, DebuffCanBeBlocked 11
    // (config 0x6489a096), the collision's entity 12 and root 13
    private static readonly V[] ExplosionVars =
    [
        .. HitVars, new(0, BoolT, 1), new(0, TimeT, 8, T(0)), new(0, TimeT, 8, T(0.15)), new(0x6489a096, BoolT, 1), new(0, EntityT, 4), new(0, EntityT, 4),
    ];

    private static byte[] ExplosionBlob(bool damageToBuff = true) => Blob(Explosion, ExplosionVars, new Asm()
        .Wait(9, "a")
        .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 12), (1, 13))).Jump(BrT, "body")
        .Wait(10, "b").Raw(DSelf, Halt)
        .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (0, 8), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit")
        .Label("back").Jump(Br, "loop")
        .Label("hit").GLoadVar(11).Jump(BrT, "blockable").Jump(Br, "plain")
        .Label("blockable").GLoadVar(8).Jump(BrF, "notBlocked").Jump(Br, "back")
        .Label("notBlocked").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (2, damageToBuff ? 0 : -1), (4, 7))).Jump(Br, "back")
        .Label("plain").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (4, 7))).Jump(Br, "back")
        .Done());

    private static SpellCombatPreview ExplosionPreview(Action<Data>? setup = null)
    {
        var d = Game();
        d.Add(Explosion, ExplosionBlob());
        setup?.Invoke(d);
        return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
    }

    [Fact]
    public void TheRealExplosionsCollisionLoopHitsOneTargetOnceNotAZone()
    {
        // one pass over the collisions with no RVM between a call and the loop back: every call of a step lands in one step, and the
        // game keeps one hit per target and impact in a step (HitConclusion), so a cast lands one hit; not "a zone"
        var r = ExplosionPreview();
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    private static SpellCombatPreview FactionSites(int attackModOfTheSecond)
    {
        // Lightburst (d9021d36): hasFaction on the hit root picks the site; a target may or may not be in the mask, so both sites can
        // run for it, and what they hit with decides whether they are one hit
        const uint Fogger = 0xf00d;
        V[] vars = [.. HitVars, new(0, 0xfa17fa17, 4, U(Fogger)), new(0, EntityT, 4), new(0, EntityT, 4), new(AttackCfg, FloatT, 4, F(2f))];
        var code = new Asm()
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 9), (1, 10))).Jump(BrT, "body").Raw(Halt)
            .Label("body").CallKeep(0x695e7565, 8, 10, -1).Jump(BrT, "fog").Jump(Br, "plain")
            .Label("fog").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 9), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Label("plain").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 9), (2, 10), (6, attackModOfTheSecond), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop")
            .Done();
        var d = Game();
        d.Add(Explosion, Blob(Explosion, vars, code));
        return CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
    }

    [Fact]
    public void DamageSitesThatOnlyDifferInWhereTheyHitAreOneHit()
    {
        // the two sites name another target variable (the collider, its root) and nothing else: whichever runs, a cast lands the
        // same one hit on a target (the game keeps one hit per target and impact in a step)
        var r = FactionSites(1);
        Assert.Equal(1.0, r.HitsPerCast.Value);
        Assert.Equal(297.0, r.Hit.Value);
        Assert.NotNull(r.ExpectedDamagePerCycle.Value);
    }

    [Fact]
    public void DamageSitesThatDifferInTheirHitAreSeveral()
    {
        // the second site hits with another attack modifier (a variable of its own): which runs decides the number
        var r = FactionSites(11);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("2 damage sites", r.HitsPerCast.Why);
        Assert.Null(r.Hit.Value);
    }

    [Fact]
    public void ACallRunsAgainInTheSameStepOrALaterOne()
    {
        var cfg = Cfg();
        var hit = (ImpactProgramModel p) => p.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage);
        // a pass over the collisions, then the end (80a2448f): the loop repeats the call, but never across an RVM
        var explosion = ImpactProgramModel.Decode(ExplosionBlob());
        Assert.Equal(Rerun.SameStep, explosion.Reruns(hit(explosion), cfg));
        // a zone (62b4d50e): the same pass, then an RVM and the next step's pass
        V[] vars = [.. HitVars, new(0, EntityT, 4)];
        var zone = ImpactProgramModel.Decode(Blob(Zone, vars, new Asm()
            .Label("top").Label("loop").CallKeep(ForEachCollision, Args(11, (0, 8))).Jump(BrT, "body").Raw(Rvm).Jump(Br, "top")
            .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit")
            .Label("back").Jump(Br, "loop").Label("hit").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 8), (4, 7))).Jump(Br, "back").Done()));
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, zone.Reruns(hit(zone), cfg));
        // after a DSELF an RVM ends the path: a loop that destroys itself before it yields does not come back
        var dead = ImpactProgramModel.Decode(Blob(Explosion, HitVars,
            new Asm().Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(DSelf, Rvm).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.None, dead.Reruns(hit(dead), cfg));
        // without the DSELF the same loop comes back a step later
        var alive = ImpactProgramModel.Decode(Blob(Explosion, HitVars,
            new Asm().Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(Rvm).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.LaterStep, alive.Reruns(hit(alive), cfg));
    }

    [Fact]
    public void DamageSitesOfTwoEntitiesAreTwoHitsNotOne()
    {
        // each spawned entity is an impact of its own, and the game keeps one hit per target AND impact in a step: two explosions
        // with the same program land two hits, so their sites are not one hit (review-166-m2)
        var second = new Guid("22222222-0000-0000-0000-000000000005");
        var d = Game();
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray()), new(0, GuidT, 16, second.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), .. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 2))), DSelf, Rvm]));
        d.Templates[second] = new PreviewTemplate(second, "Fireball_Explosion_Echo", Explosion, null, Cfg());
        var two = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(two.HitsPerCast.Value);
        Assert.Contains("2 damage sites", two.HitsPerCast.Why);
        Assert.Null(two.ExpectedDamagePerCycle.Value);
        // the same template spawned twice: two entities as well
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Explosion.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), .. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        var twice = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(twice.HitsPerCast.Value);
        Assert.Contains("2 damage sites", twice.HitsPerCast.Why);
    }

    [Fact]
    public void AZoneSpawnedByAnotherEntityKeepsItsOwnTimer()
    {
        // the projectile clears no hits; the zone it spawns forgets its hits every second: the zone's timer bounds the zone's hits
        var d = Game();
        V[] vars = [.. HitVars, new(0, TimeT, 8, T(1)), new(0, BoolT, 1, [1])];
        d.Add(Zone, Blob(Zone, vars, [.. Call(ImpactProgramModel.ClearConsecutiveHits, 8),
            .. Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4), (23, 9))), Rvm, Br, 0]));
        d.Templates[Zone] = new PreviewTemplate(Zone, "Ice_Blizzard_Zone", Zone, 12_000_000_000, Cfg());
        d.Add(Projectile, Blob(Projectile, [new(0, EntityT, 4), new(0, GuidT, 16, Zone.ToByteArray())],
            [.. Call(ImpactProgramModel.SpawnEntity, Args(13, (0, 0), (5, 1))), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
        Assert.Contains("every 1 s", r.HitsPerCast.Why);
        Assert.Contains("at most 13 hits", r.HitsPerCast.Why);
    }

    [Fact]
    public void OneHitAtTwoPlacesInTwoStepsIsNotOneHit()
    {
        // the same hit before and after an RVM: each call runs once, but the second lands in a later step, where the first
        // step's hit is no longer there to be merged with: not one hit per cast
        var d = Game();
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), Rvm, .. HitCall(), DSelf, Rvm]));
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Equal(297.0, r.Hit.Value);
        Assert.Null(r.HitsPerCast.Value);
        Assert.Null(r.ExpectedDamagePerCycle.Value);
        // the same two calls in one step are one hit (the game keeps the larger)
        d.Add(Explosion, Blob(Explosion, HitVars, [.. HitCall(), .. HitCall(), DSelf, Rvm]));
        Assert.Equal(1.0, CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false))).HitsPerCast.Value);
    }

    [Fact]
    public void ANativeThatCanWaitMakesItsLoopCrossSteps()
    {
        // a suspending native (destroyEntity) or one Kiln does not know (a mod's, which may answer a step later) runs again in the next
        // step: a collision loop through one is not one step, even without an RVM
        var cfg = Cfg();
        V[] vars = [.. HitVars, new(0, EntityT, 4)];
        ImpactProgramModel Loop(uint native) => ImpactProgramModel.Decode(Blob(Explosion, vars, new Asm()
            .Label("loop").CallKeep(ForEachCollision, Args(11, (0, 8))).Jump(BrT, "body").Raw(DSelf, Halt)
            .Label("body").Call(native, 8).Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(Br, "loop").Done()));
        var hit = (ImpactProgramModel p) => p.Calls.First(c => c.Native == ImpactProgramModel.ApplyDamage);
        var known = Loop(ImpactProgramModel.GetSelf);
        Assert.Equal(Rerun.SameStep, known.Reruns(hit(known), cfg));
        var destroys = Loop(0xc691c4da);
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, destroys.Reruns(hit(destroys), cfg));
        var unknown = Loop(0xdeadbeef);
        Assert.Equal(Rerun.SameStep | Rerun.LaterStep, unknown.Reruns(hit(unknown), cfg));
        // after a DSELF the entity ends with the step, so a wait there does not come back
        var dead = ImpactProgramModel.Decode(Blob(Explosion, vars, new Asm()
            .Label("top").Call(ImpactProgramModel.ApplyDamage, Args(25, (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Raw(DSelf).Call(0xdeadbeef, 8).Jump(Br, "top").Done()));
        Assert.Equal(Rerun.SameStep, dead.Reruns(hit(dead), cfg));
        // the preview: the hits per cast are a gap
        var d = Game();
        d.Programs[Explosion] = unknown;
        var r = CombatPreview.Evaluate(Input(d, StaffA, 1, Caster(Live(), false)));
        Assert.Null(r.HitsPerCast.Value);
    }

    [Fact]
    public void TheNeutralTargetsBranchesDecideWhichCallsCanRun()
    {
        var p = ImpactProgramModel.Decode(ExplosionBlob());
        var buffs = p.Calls.Where(c => c.Native == ImpactProgramModel.ApplyBuff).ToList();
        var withDamage = buffs.Single(c => c.Args[2] >= 0);
        var plain = buffs.Single(c => c.Args[2] < 0);
        // DebuffCanBeBlocked unbound is its start value (false): the hit puts the plain buff on; the neutral target does not block
        Assert.True(p.Reachable(plain, Cfg()));
        Assert.False(p.Reachable(withDamage, Cfg()));
        // bound true: the branch on wasBlocked is decided by the neutral target (not blocked), so the buff with damage runs
        var blockable = Cfg((0x6489a096, [1]));
        Assert.True(p.Reachable(withDamage, blockable));
        Assert.False(p.Reachable(plain, blockable));
        // a scaled (unknown) config decides nothing: both can run
        var scaled = Cfg((0x6489a096, null));
        Assert.True(p.Reachable(withDamage, scaled));
        Assert.True(p.Reachable(plain, scaled));
        // a program with frame opcodes is not followed
        var framed = ImpactProgramModel.Decode(Blob(Explosion, HitVars, [.. HitCall(), DSelf, Rvm, 21, 0]));
        Assert.Null(framed.Reachable(framed.Calls.First(), Cfg()));
    }

    // ---- M2: the kind of an effect comes from its own program ----

    private static readonly Guid DotProgram = new("51a10f44-8a11-46e4-90a1-ff5abd0b8b9b"), SlowProgram = new("7273aee2-0000-0000-0000-000000000001");

    private static void WithBuffPrograms(Data d)
    {
        // Burning (51a10f44): its own entity is the attacker; a wait, then a flat hit, in a loop
        V[] dot = [new(0, DamageT, 52), new(0, EntityT, 4), new(0, TimeT, 8, T(1)), new(0, TimeT, 8)];
        d.Add(DotProgram, Blob(DotProgram, dot, new Asm().Call(ImpactProgramModel.GetSelf, 1)
            .Label("top").Wait(2, "t").Call(ImpactProgramModel.ApplyDamage, Args(25, (1, 1), (14, 0))).Jump(Br, "top").Done()));
        d.Add(SlowProgram, Blob(SlowProgram, [new(0, FloatT, 4, F(0.5f))], [.. Call(ImpactProgramModel.AddSkillLevel, 0, -1), Rvm, Br, 0]));
    }

    [Fact]
    public void AnEffectsKindAndItsTickGapsComeFromItsOwnProgram()
    {
        // Burning deals its damage itself in a wait loop: periodic, whatever the hit passes it; its ticks are gaps with the reasons
        var burning = ExplosionPreview(d =>
        {
            WithBuffPrograms(d);
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = DotProgram };
        });
        var dot = Assert.Single(burning.Applied);
        Assert.Equal(SpellAppliedEffectKind.Periodic, dot.Kind);
        Assert.Equal(PreviewGap.NotMapped, dot.TickInterval.Gap);
        Assert.Contains("simulation step", dot.TickInterval.Why);
        Assert.Contains("51a10f44", dot.TickInterval.Why);
        Assert.Equal(PreviewGap.NotMapped, dot.DamagePerTick.Gap);
        Assert.Contains("own entity", dot.DamagePerTick.Why);
        // a slow has no damage in it: a debuff, even when the hit hands it a damage
        var slowed = ExplosionPreview(d =>
        {
            WithBuffPrograms(d);
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = SlowProgram };
            d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) };
        });
        var slow = Assert.Single(slowed.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, slow.Kind);
        Assert.Equal(PreviewGap.NotApplicable, slow.TickInterval.Gap);
    }

    [Fact]
    public void WithoutTheEffectsProgramTheHitsCallsDecideWhenTheyAgree()
    {
        // DebuffCanBeBlocked unbound: only the plain buff runs (no damage): a debuff
        Assert.Equal(SpellAppliedEffectKind.Debuff, Assert.Single(ExplosionPreview().Applied).Kind);
        // bound true: only the buff with the hit's damage runs: periodic, its ticks unknown as its program is not readable
        var unloaded = new Guid("51a10f44-0000-0000-0000-00000000dead");
        var blockable = ExplosionPreview(d =>
        {
            d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) };
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = unloaded };
        });
        var periodic = Assert.Single(blockable.Applied);
        Assert.Equal(SpellAppliedEffectKind.Periodic, periodic.Kind);
        Assert.Contains("not readable", periodic.TickInterval.Why);
        // an effect with no program of its own cannot deal damage over time, whatever the hit hands it (review-166-m2)
        var none = Assert.Single(ExplosionPreview(d => d.Templates[Explosion] = d.Templates[Explosion] with { Configs = Cfg((0x6489a096, [1])) }).Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, none.Kind);
        Assert.Contains("no program", none.TickInterval.Why);
        // a branch Kiln cannot decide leaves both calls: they disagree, so it is not called periodic, and the reason says why
        var mixed = ExplosionPreview(d =>
        {
            d.Buffs[BurnId] = d.Buffs[BurnId] with { Program = unloaded };
            d.Add(Explosion, Blob(Explosion, ExplosionVars, new Asm()
                .CallKeep(ForEachCollision, Args(11, (0, 12), (1, 13))).Jump(BrT, "body").Raw(DSelf, Halt)
                .Label("body").CallKeep(ImpactProgramModel.ApplyDamage, Args(25, (0, 8), (6, 1), (11, 3), (14, 0), (15, 2), (16, 4))).Jump(BrT, "hit").Raw(Halt)
                .Label("hit").CallKeep(FetchAttribute, Args(3, (0, 12))).Jump(BrT, "with")
                .Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (4, 7))).Raw(Halt)
                .Label("with").Call(ImpactProgramModel.ApplyBuff, Args(5, (0, 5), (1, 13), (2, 0), (4, 7))).Raw(Halt).Done()));
        });
        var unsure = Assert.Single(mixed.Applied);
        Assert.Equal(SpellAppliedEffectKind.Debuff, unsure.Kind);
        Assert.Contains("branch", unsure.TickInterval.Why);
    }

    [Fact]
    public void TheHeldAndSpellSlotsAreFoundByTheirItemEntities()
    {
        PreviewCasterReader.Slot S(uint item, uint pide) => new(new ItemId(item), pide, 0, [], [], 0);
        ItemInstanceRef R(uint item, uint pide) => new(new EntityRef(new EntityId(pide), 5), new ItemId(item));
        var none = ItemInstanceRef.None;
        IReadOnlyList<PreviewCasterReader.Slot> slots = [S(StaffItem, 5101), S(0, 0), S(0x5, 6001), S(FireballItem, 7001)];
        // the held staff is slot 0's by its entity; the equipped spell is another slot's
        Assert.Equal((0, 3, (string?)null), PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7001), false));
        // an empty hand and an empty held slot: nothing to take off
        Assert.Equal((-1, -1, (string?)null), PreviewCasterReader.Locate([S(0, 0), S(0, 0)], none, none, false));
        // the same item type with another entity is not the held item: a reason, not slot 0's effects taken off
        var other = PreviewCasterReader.Locate(slots, R(StaffItem, 5999), R(FireballItem, 7001), false);
        Assert.Equal(-1, other.Held);
        Assert.Contains("not in the equipment's held impact slot", other.Why);
        // an item in slot 0 while none is held
        Assert.Contains("while no held item is reported", PreviewCasterReader.Locate(slots, none, none, false).Why);
        // the equipped spell that is not found is a reason only when its effects are to be taken off
        Assert.Contains("equipped spell", PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7999), false).Why);
        Assert.Null(PreviewCasterReader.Locate(slots, R(StaffItem, 5101), R(FireballItem, 7999), true).Why);
    }

    [Fact]
    public void TheNativeTableMatchesTheSurvey()
    {
        using var doc = JsonDocument.Parse(File.ReadAllText(NativesPath()));
        var natives = doc.RootElement.GetProperty("natives");
        Assert.Equal(natives.GetArrayLength(), ImpactProgramModel.NativeTable.Count);
        foreach (var n in natives.EnumerateArray())
        {
            var name = n.GetProperty("name").GetString();
            Assert.True(ImpactProgramModel.NativeTable.TryGetValue(Convert.ToUInt32(n.GetProperty("hash").GetString(), 16), out var t), name);
            var args = n.GetProperty("args");
            Assert.Equal(args.GetArrayLength(), t.Argc);
            for (var k = 0; k < t.Argc; k++)
                if (args[k].GetProperty("dir").GetString() != "in") Assert.True((t.Writes >> k & 1) != 0, $"{name} args[{k}]");
        }
    }

    private static string NativesPath([CallerFilePath] string self = "") =>
        Path.GetFullPath(Path.Combine(Path.GetDirectoryName(self)!, "../../../tools/impact/data/natives.json"));
}
