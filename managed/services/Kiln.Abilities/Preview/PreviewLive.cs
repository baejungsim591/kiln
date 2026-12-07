// SPDX-License-Identifier: MIT
// kiln#166: the spell preview's live reads. Game data comes from the game's resources through kiln.assets and kiln.types
// (ReflectedResources, ResourceLayout: the same paths on every build, no per-build tables). The caster comes from
// kiln.abilities (attributes, live impact instances), kiln.world (Equipment), kiln.items and kiln.players. Tick thread.
using System.Buffers.Binary;

namespace Kiln;

/// <summary>The game data the preview reads, from the running game's resources; kept until the content generation changes.</summary>
internal sealed class LivePreviewData : IPreviewData
{
    private static LivePreviewData? _shared;
    private readonly ulong _generation;
    private readonly Dictionary<uint, PreviewItemData?> _items = new();
    private readonly Dictionary<Guid, PreviewTemplate?> _templates = new();
    private readonly Dictionary<Guid, ImpactProgramModel?> _programs = new();
    private readonly Dictionary<Guid, PreviewEffectData?> _perks = new();
    private readonly Dictionary<(Guid Sequence, Guid Placed), int[]> _sequences = new();  // the counts depend on the item's own entity
    private Dictionary<uint, (PreviewBuffData Data, PreviewEffectData Effect)>? _buffs;
    private Dictionary<uint, PreviewEffectData>? _nodes;
    private IReadOnlyList<PreviewAttrGroup>? _groups;
    private Dictionary<Guid, uint>? _categories;
    private float? _perPoint;
    private bool _perPointRead;

    private LivePreviewData(ulong generation) => _generation = generation;

    /// <summary>The reader for the content generation now (a pack that changes data starts a new one).</summary>
    internal static LivePreviewData Now()
    {
        var gen = Content.Status()?.Generation ?? 0;
        if (_shared is { } s && s._generation == gen) return s;
        return _shared = new LivePreviewData(gen);
    }

    private static T? Try<T>(Func<T?> read) where T : class
    {
        try
        {
            return read();
        }
        catch (Exception e) when (e is ArgumentException or InvalidDataException or KeyNotFoundException or NotSupportedException
                                      or InvalidCastException or OverflowException or FormatException or InvalidOperationException)
        {
            return null;
        }
    }

    private static ResourceLayout.Spot At(byte[] d, GameType root, string path) => ResourceLayout.Locate(d, root, path);

    private static byte[] Raw(byte[] d, GameType root, string path)
    {
        var s = At(d, root, path);
        return d.AsSpan(s.Offset, s.Type.Size).ToArray();
    }

    private static uint U32(byte[] d, GameType root, string path)
    {
        var s = At(d, root, path);
        return s.Type.Size switch
        {
            4 => BinaryPrimitives.ReadUInt32LittleEndian(d.AsSpan(s.Offset)),
            2 => BinaryPrimitives.ReadUInt16LittleEndian(d.AsSpan(s.Offset)),
            1 => d[s.Offset],
            _ => throw new InvalidDataException($"{path} is {s.Type.Size} bytes, not a 32-bit value"),
        };
    }

    private static Guid GuidAt(byte[] d, GameType root, string path) => Raw(d, root, path) is { Length: 16 } b ? new Guid(b) : throw new InvalidDataException($"{path} is not a GUID");

    private static int CountAt(byte[] d, GameType root, string path)
    {
        try
        {
            return ResourceLayout.Count(d, At(d, root, path), path);
        }
        catch (ResourcePathMiss)
        {
            return 0;
        }
    }

    /// <summary>A keen::impact::Configurations at <paramref name="path"/>: each simple config's raw value bytes by config id
    /// (what the game copies into a variable bound to it); a scaled config is null (its value depends on a level).</summary>
    internal static Dictionary<uint, byte[]?> ConfigsAt(byte[] d, GameType root, string path)
    {
        var r = new Dictionary<uint, byte[]?>();
        foreach (var (list, scaled) in new[] { ("simple", false), ("scaled", true) })
        {
            var p = $"{path}.{list}";
            var n = CountAt(d, root, p);
            for (var i = 0; i < n; i++)
            {
                var e = $"{p}[{i}]";
                var id = U32(d, root, e + ".configId");
                r[id] = scaled ? null : Raw(d, root, e + ".value");
            }
        }
        return r;
    }

    public PreviewItemData? Item(uint id)
    {
        if (_items.TryGetValue(id, out var known)) return known;
        return _items[id] = Try(() =>
        {
            if (Content.ItemData.Get(id) is not { } entry || ReflectedResources.Get(entry.Guid, "keen::ItemInfo") is not { } r) return null;
            var d = r.Bytes;
            var t = r.Type;
            var placed = GuidAt(d, t, "equipment.placedEntity");
            var perks = new List<Guid>();
            for (var i = 0; i < 5; i++) perks.Add(GuidAt(d, t, $"perkReferences[{i}]"));
            int spawns = 0, impacts = 0, others = 0, vary = 0;
            for (var i = 0; i < CountAt(d, t, "sequences"); i++)
            {
                var (s, im, o, v) = SequenceEvents(GuidAt(d, t, $"sequences[{i}].sequence"), placed);
                spawns += s;
                impacts += im;
                others += o;
                vary += v;
            }
            return new PreviewItemData(id, placed, GuidAt(d, t, "equipment.program"), ConfigsAt(d, t, "impactValues"), perks, spawns, impacts)
            {
                AmmoType = (int)U32(d, t, "ammunitionType"), OtherSpawns = others, SpawnsVary = vary,
            };
        });
    }

    // SpawnEntityEvents of the item's own entity (no template of its own, or the placed entity), SpawnImpact events,
    // SpawnEntityEvents of another template, and the own entity's SpawnEntityEvents that do not spawn exactly one entity each time
    private (int Spawns, int Impacts, int Others, int Vary) SequenceEvents(Guid sequence, Guid placed)
    {
        if (sequence == Guid.Empty) return (0, 0, 0, 0);
        if (!_sequences.TryGetValue((sequence, placed), out var counts))
        {
            counts = [0, 0, 0, 0];
            if (ReflectedResources.Get(sequence, "keen::actor::ActorSequenceResource") is { } r)
            {
                var d = r.Bytes;
                var t = r.Type;
                for (var i = 0; i < CountAt(d, t, "subSequences"); i++)
                    for (var j = 0; j < CountAt(d, t, $"subSequences[{i}].events"); j++)
                    {
                        var e = $"subSequences[{i}].events[{j}]";
                        var name = ResourceLayout.VariantOf(d, At(d, t, e), e)?.QualifiedName ?? "";
                        if (name.EndsWith("::SpawnEntityEvent", StringComparison.Ordinal))
                        {
                            var g = GuidAt(d, t, e + ".templateReference");
                            var own = g == Guid.Empty || g == placed;
                            counts[own ? 0 : 2]++;
                            if (own && !SpawnsOne(d, t, e)) counts[3]++;
                        }
                        else if (name.EndsWith("::SpawnImpact", StringComparison.Ordinal) && GuidAt(d, t, e + ".impact") != Guid.Empty)
                            counts[1]++;
                    }
            }
            _sequences[(sequence, placed)] = counts;
        }
        return (counts[0], counts[1], counts[2], counts[3]);
    }

    // a SpawnEntityEvent that spawns exactly one entity whenever its time comes: a count of 1..1, a chance of 1, no skill or entity
    // tag condition and no cap by the number of enemies (the event's fields on 26430253, 27054986 and 27094742). A field this build
    // does not have: not known to be one
    private static bool SpawnsOne(byte[] d, GameType t, string e)
    {
        try
        {
            if (U32(d, t, e + ".minSpawnCount") != 1 || U32(d, t, e + ".maxSpawnCount") != 1) return false;
            if (Raw(d, t, e + ".chance") is not { Length: 4 } c || !(BitConverter.ToSingle(c) >= 1f)) return false;
            if (GuidAt(d, t, e + ".requiredSkill") != Guid.Empty || GuidAt(d, t, e + ".forbiddenSkill") != Guid.Empty
                || GuidAt(d, t, e + ".requiredEntityTag") != Guid.Empty) return false;
            for (var k = 0; k < 4; k++)
                if (GuidAt(d, t, $"{e}.forbiddenTags[{k}].tag") != Guid.Empty) return false;
            return U32(d, t, e + ".maxSpawnByEnemyAmount") == 0;
        }
        catch (Exception x) when (x is ArgumentException or InvalidDataException)
        {
            return false;
        }
    }

    public PreviewTemplate? Template(Guid guid)
    {
        if (_templates.TryGetValue(guid, out var known)) return known;
        return _templates[guid] = Try(() =>
        {
            if (ReflectedResources.Get(guid, "keen::ecs::TemplateResource") is not { } r) return null;
            var d = r.Bytes;
            var t = r.Type;
            var program = Guid.Empty;
            long? life = null;
            IReadOnlyDictionary<uint, byte[]?> configs = new Dictionary<uint, byte[]?>();
            for (var i = 0; i < CountAt(d, t, "components"); i++)
            {
                var c = $"components[{i}]";
                var name = ResourceLayout.VariantOf(d, At(d, t, c), c)?.QualifiedName ?? "";
                if (name.EndsWith("ecs::Impact", StringComparison.Ordinal)) program = GuidAt(d, t, c + ".program");
                else if (name.EndsWith("ecs::LifeTime", StringComparison.Ordinal)) life = BinaryPrimitives.ReadInt64LittleEndian(Raw(d, t, c + ".lifeTime"));
                else if (name.EndsWith("ecs::ImpactConfiguration", StringComparison.Ordinal)) configs = ConfigsAt(d, t, c + ".configValues");
            }
            return new PreviewTemplate(guid, ResourceLayout.Read(d, At(d, t, "name"), "name") as string ?? guid.ToString(), program, life, configs);
        });
    }

    public ImpactProgramModel? Program(Guid guid)
    {
        if (guid == Guid.Empty) return null;
        if (_programs.TryGetValue(guid, out var known)) return known;
        return _programs[guid] = Try(() => ReflectedResources.Get(guid, "keen::ImpactProgram") is { } r ? ImpactProgramModel.Decode(r.Bytes) : null);
    }

    public PreviewEffectData? Perk(Guid guid)
    {
        if (guid == Guid.Empty) return null;
        if (_perks.TryGetValue(guid, out var known)) return known;
        return _perks[guid] = Try(() =>
        {
            if (ReflectedResources.Get(guid, "keen::Perk") is not { } r) return null;
            var d = r.Bytes;
            var id = Abilities.IdOf(guid);
            var entry = Content.Perks.Get(id);
            var (name, source) = entry is null ? (DisplayNames.FromDebugName(guid.ToString()), DisplayNameSource.Derived) : (entry.DisplayName, entry.DisplayNameSource);
            return new PreviewEffectData(entry is null ? $"0x{id:x8}" : "game:" + entry.Name.ToLowerInvariant(), name, source, PreviewEffectKind.Perk,
                GuidAt(d, r.Type, "impact"), ConfigsAt(d, r.Type, "impactValues"));
        });
    }

    private Dictionary<uint, (PreviewBuffData, PreviewEffectData)> Buffs() => _buffs ??= Try(() =>
    {
        var map = new Dictionary<uint, (PreviewBuffData, PreviewEffectData)>();
        foreach (var r in ReflectedResources.All("keen::BuffTypeCollectionResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "buffs"); i++)
            {
                var b = $"buffs[{i}]";
                var id = U32(d, t, b + ".buffTypeId");
                var (name, source) = DisplayNames.Buff(id);
                var impact = GuidAt(d, t, b + ".impact");
                var values = ConfigsAt(d, t, b + ".impactValues");
                map[id] = (new PreviewBuffData(id, BinaryPrimitives.ReadInt64LittleEndian(Raw(d, t, b + ".defaultLifeTime")), name, source) { Program = impact, Configs = values },
                    new PreviewEffectData($"0x{id:x8}", name, source, PreviewEffectKind.Buff, impact, values));
            }
        }
        return map;
    }) ?? new Dictionary<uint, (PreviewBuffData, PreviewEffectData)>();

    public PreviewBuffData? Buff(uint id) => Buffs().TryGetValue(id, out var b) ? b.Item1 : null;

    internal PreviewEffectData? BuffEffect(uint id) => Buffs().TryGetValue(id, out var b) ? b.Item2 : null;

    internal PreviewEffectData? Node(uint id) => (_nodes ??= Try(() =>
    {
        var map = new Dictionary<uint, PreviewEffectData>();
        foreach (var r in ReflectedResources.All("keen::SkillTreeResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "nodes"); i++)
            {
                var n = $"nodes[{i}]";
                var nid = U32(d, t, n + ".id");
                var (name, source) = DisplayNames.SkillNode(nid);
                map[nid] = new PreviewEffectData($"0x{nid:x8}", name, source, PreviewEffectKind.Talent, GuidAt(d, t, n + ".impactReference"),
                    ConfigsAt(d, t, n + ".configValues"));
            }
        }
        return map;
    }) ?? new Dictionary<uint, PreviewEffectData>()).GetValueOrDefault(id);

    public IReadOnlyList<PreviewAttrGroup> Groups => _groups ??= Try<IReadOnlyList<PreviewAttrGroup>>(() =>
    {
        var list = new List<PreviewAttrGroup>();
        foreach (var r in ReflectedResources.All("keen::AttributeContainerResource"))
        {
            var d = r.Bytes;
            var t = r.Type;
            for (var i = 0; i < CountAt(d, t, "attributes"); i++)
            {
                var a = $"attributes[{i}]";
                var ids = new uint[CountAt(d, t, a + ".ids")];
                for (var j = 0; j < ids.Length; j++) ids[j] = U32(d, t, $"{a}.ids[{j}]");
                var formulas = new uint[CountAt(d, t, a + ".structure")][];
                for (var j = 0; j < formulas.Length; j++)
                {
                    formulas[j] = new uint[CountAt(d, t, $"{a}.structure[{j}].calculation")];
                    for (var k = 0; k < formulas[j].Length; k++) formulas[j][k] = U32(d, t, $"{a}.structure[{j}].calculation[{k}]");
                }
                var root = CountAt(d, t, a + ".debugNames") > 0 ? ResourceLayout.Read(d, At(d, t, a + ".debugNames[0]"), a) as string : null;
                if (ids.Length > 0 && formulas.Length == ids.Length && root is { Length: > 0 }) list.Add(new PreviewAttrGroup(U32(d, t, a + ".type"), ids, formulas, root));
            }
        }
        return list;
    }) ?? [];

    public float? PerPoint
    {
        get
        {
            if (_perPointRead) return _perPoint;
            _perPointRead = true;
            try
            {
                if (Content.GameData(GameDataSection.Balance).Get("Balance") is { } b) _perPoint = (float)b.GetNumber("damageScalePerAttributePoint");
            }
            catch (Exception e) when (e is KeyNotFoundException or ArgumentException or InvalidOperationException or KilnUnavailableException)
            {
            }
            return _perPoint;
        }
    }

    public uint? CategoryMod(Guid category)
    {
        _categories ??= Try(() =>
        {
            var map = new Dictionary<Guid, uint>();
            foreach (var r in ReflectedResources.All("keen::ItemRegistryResource"))
            {
                var d = r.Bytes;
                var t = r.Type;
                for (var i = 0; i < CountAt(d, t, "weaponCategories"); i++)
                    map[GuidAt(d, t, $"weaponCategories[{i}].guid")] = Abilities.IdOf(GuidAt(d, t, $"weaponCategories[{i}].weaponCategory.damageMod"));
            }
            return map;
        }) ?? new Dictionary<Guid, uint>();
        return _categories.TryGetValue(category, out var id) ? id : null;
    }

    /// <summary>Every weapon category's damageMod attribute (the context revision hashes them).</summary>
    internal IEnumerable<uint> CategoryMods()
    {
        CategoryMod(Guid.Empty);
        return _categories!.Values;
    }
}

/// <summary>The caster as the preview needs it, read live.</summary>
internal static class PreviewCasterReader
{
    // the attributes a context revision covers besides every weapon category's damage mod: the hit's, the crit's, the
    // magic helper's, the cast times' and the spells' stat (Intelligence)
    internal const uint Intelligence = 0xf49706f0;

    internal static IEnumerable<uint> ContextAttributes(LivePreviewData data) =>
        new[] { SpellAnalysis.DamageMod, SpellAnalysis.CritChance, SpellAnalysis.CritDamageMod, SpellAnalysis.MagicDamageMod, SpellAnalysis.SpellChargeMod,
            SpellAnalysis.SpellFireMod, Intelligence }.Concat(SpellAnalysis.MagicPerType).Concat(data.CategoryMods());

    /// <summary>The raw bits of every slot of the groups holding the context's attributes, sorted by id; null when the
    /// attribute table is not readable.</summary>
    internal static IReadOnlyList<(uint Id, int Bits)>? ContextBits(EntityId actor, LivePreviewData data)
    {
        if (data.Groups.Count == 0) return null;
        var list = new List<(uint, int)>();
        foreach (var id in PreviewAttrs.Slots(data.Groups, ContextAttributes(data)).Order())
            if (data.Groups.FirstOrDefault(g => Array.IndexOf(g.Ids, id) >= 0) is { } g)
                list.Add((id, Abilities.Attributes.Get(actor, g.Root, id) ?? unchecked((int)0xdeadbeef)));
        return list;
    }

    /// <summary>One equipment impact slot: the item in it with its entity (pide), its own impact entity, its perk entities and
    /// ids, its gem's impact entity.</summary>
    internal sealed record Slot(ItemId Item, uint Pide, uint Own, uint[] Perks, uint[] PerkIds, uint Gem);

    // Equipment.equipmentImpacts (keen::ecs::ItemImpact): the item, its own impact entity, its perk entities and ids, its gem's
    internal static IReadOnlyList<Slot>? Slots(EntityId actor)
    {
        if (GameTypes.Find("Equipment")?.Field("equipmentImpacts") is not { } impacts || impacts.Type.Resolved is not { Kind: GameTypeKind.StaticArray, Inner: { } inner } arr)
            return null;
        var el = inner.Resolved;
        if (el.Field("itemInstance") is not { } inst || inst.Type.Resolved.Field("itemId") is not { } item || inst.Type.Resolved.Field("pide") is not { } pide
            || el.Field("entityId") is not { } own
            || el.Field("perkEntities") is not { } perks || el.Field("perkIds") is not { } perkIds || el.Field("weaponGemImpactEntityId") is not { } gem)
            return null;
        if (Kiln.World.ReadBytes(actor, "Equipment") is not { } b) return null;
        var list = new List<Slot>();
        for (var i = 0; i < arr.ArrayLength; i++)
        {
            var at = impacts.Offset + i * el.Size;
            if (at + el.Size > b.Length) break;
            uint U(int o) => BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(at + o));
            var n = perks.Type.Resolved.ArrayLength;
            list.Add(new Slot(new ItemId(U(inst.Offset + item.Offset)), U(inst.Offset + pide.Offset), U(own.Offset),
                Enumerable.Range(0, n).Select(k => U(perks.Offset + 4 * k)).ToArray(),
                Enumerable.Range(0, n).Select(k => U(perkIds.Offset + 4 * k)).ToArray(), U(gem.Offset)));
        }
        return list;
    }

    // the running impacts of one equipment slot: its own program, its perks, its gem, each with its instance's variables
    // (a worn item's perks and gem are the caster's gear, not the staff's: partKind names their rows)
    private static IEnumerable<PreviewRunning> Running(Slot s, string itemName, PreviewEffectKind ownKind, PreviewEffectKind? partKind = null)
    {
        IEnumerable<(uint Entity, string Id, string Name, DisplayNameSource Source, PreviewEffectKind Kind)> parts()
        {
            yield return (s.Own, $"{s.Item}", itemName, DisplayNameSource.Derived, ownKind);
            for (var i = 0; i < s.Perks.Length; i++)
            {
                var entry = Content.Perks.Get(s.PerkIds[i]);
                yield return (s.Perks[i], entry is null ? $"0x{s.PerkIds[i]:x8}" : "game:" + entry.Name.ToLowerInvariant(),
                    entry?.DisplayName ?? $"Perk 0x{s.PerkIds[i]:x8}", entry?.DisplayNameSource ?? DisplayNameSource.Derived, partKind ?? PreviewEffectKind.Perk);
            }
            yield return (s.Gem, $"{s.Item}.gem", $"{itemName}'s gem", DisplayNameSource.Derived, partKind ?? PreviewEffectKind.Gem);
        }
        foreach (var (entity, id, name, source, kind) in parts())
        {
            if (entity == 0 || Abilities.ImpactOf(new EntityId(entity)) is not { } impact || Abilities.Instance(impact.ImpactId) is not { } inst) continue;
            var vars = inst.Variables.OrderBy(v => v.Index).Select(v => inst.Read(v) ?? []).ToArray();
            yield return new PreviewRunning(new PreviewEffectData(id, name, source, kind, impact.Program, new Dictionary<uint, byte[]?>()), vars);
        }
    }

    /// <summary>Where the held item and the equipped spell are in the equipment's impact slots, each found by its item entity, not
    /// assumed. The game's slot 0 is the held item's (it follows the selection, docs/re/abilities.md "Perks"): a held item that is
    /// not in slot 0, or an item in slot 0 while none is held, is a reason (which running effects are the held item's is not
    /// known), not a guess. A slot of -1: none. The equipped spell not being found is a reason only when it is not the spell
    /// previewed (its running effects are the ones the swap takes off).</summary>
    internal static (int Held, int Spell, string? Why) Locate(IReadOnlyList<Slot> slots, ItemInstanceRef held, ItemInstanceRef equipped, bool spellEquipped)
    {
        static bool Is(Slot s, ItemInstanceRef r) => !r.IsNone && !s.Item.IsNone && s.Pide == r.Entity.Id.Value && s.Item == r.Item;
        var heldAt = -1;
        if (slots.Count > 0)
        {
            if (!held.IsNone && !Is(slots[0], held))
                return (-1, -1, $"the held item {held.Item} is not in the equipment's held impact slot (slot 0 holds {(slots[0].Item.IsNone ? "no item" : slots[0].Item.ToString())}), so which running effects are its is not known");
            if (held.IsNone && !slots[0].Item.IsNone)
                return (-1, -1, $"the equipment's held impact slot holds {slots[0].Item} while no held item is reported, so which running effects are the held item's is not known");
            if (!held.IsNone) heldAt = 0;
        }
        var spellAt = -1;
        for (var i = 1; i < slots.Count && !equipped.IsNone && spellAt < 0; i++)
            if (Is(slots[i], equipped)) spellAt = i;
        if (spellAt < 0 && !equipped.IsNone && !spellEquipped)
            return (-1, -1, $"the equipped spell {equipped.Item} is not in the equipment's impact slots, so which running effects are its is not known");
        return (heldAt, spellAt, null);
    }

    /// <summary>The caster for a preview of <paramref name="staff"/> and <paramref name="spell"/>; the second value is why
    /// it could not be read (then the first is null).</summary>
    internal static (PreviewCaster? Caster, string? Why) Read(EntityId actor, ItemInstanceRef staff, ItemId spell, LivePreviewData data)
    {
        var held = Items.Held(actor);
        var heldChanges = held.IsNone || held.Entity != staff.Entity || held.Item != staff.Item;
        var equipped = Items.Equipped(actor, EquipmentSlot.Spell);
        var spellEquipped = !equipped.IsNone && equipped.Item == spell;
        var off = new List<PreviewRunning>();
        var worn = new List<PreviewRunning>();
        if (Slots(actor) is not { } slots) return (null, "the caster's Equipment (equipmentImpacts) is not readable on this build");
        // the held item's and the equipped spell's impact slots, found by their item entities; the other slots are the worn gear's,
        // whose running effects stay (a proc or a held-weapon check among them is named)
        var (heldAt, spellAt, why) = Locate(slots, held, equipped, spellEquipped);
        if (why is not null) return (null, why);
        if (heldAt >= 0 && heldChanges)
            off.AddRange(Running(slots[heldAt], Content.Items.Get(held.Item)?.DisplayName ?? held.Item.ToString(), PreviewEffectKind.Staff));
        if (spellAt >= 0 && !spellEquipped)
            off.AddRange(Running(slots[spellAt], Content.Items.Get(equipped.Item)?.DisplayName ?? equipped.Item.ToString(), PreviewEffectKind.Spell));
        for (var i = 0; i < slots.Count; i++)
            if (i != heldAt && i != spellAt && i != 0 && !slots[i].Item.IsNone)
                worn.AddRange(Running(slots[i], Content.Items.Get(slots[i].Item)?.DisplayName ?? slots[i].Item.ToString(), PreviewEffectKind.CasterAttributes,
                    PreviewEffectKind.CasterAttributes));
        var standing = new List<PreviewEffectData>();
        try
        {
            foreach (var n in Progression.UnlockedNodes(actor))
                if (data.Node(n.Id) is { } e) standing.Add(e);
        }
        catch (KilnUnavailableException)
        {
            return (null, "the caster's talents are not readable");
        }
        try
        {
            foreach (var b in Abilities.BuffsOf(actor))
                if (data.BuffEffect(b.Id) is { } e && standing.All(x => x.Id != e.Id)) standing.Add(e);
        }
        catch (KilnUnavailableException)
        {
            return (null, "the caster's effects are not readable");
        }
        return (new PreviewCaster((component, id) => Abilities.Attributes.Get(actor, component, id), off, standing, heldChanges, spellEquipped) { Worn = worn }, null);
    }
}
