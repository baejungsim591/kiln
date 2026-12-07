// SPDX-License-Identifier: MIT
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text.Json.Nodes;
using Kiln.Registry;
using Xunit;

namespace Kiln.RegistryTests;

/// <summary>A store of cells in a dictionary: what the registry stage gives an entry, with every edit recorded.</summary>
internal sealed class FakeCells : IRegistryCells
{
    public readonly Dictionary<(int, int), object?> Values = new();
    public readonly Dictionary<int, int> Counts = new();
    public readonly List<string> Edits = new();

    public bool TryGet(int field, int index, out object? value) => Values.TryGetValue((field, index), out value);

    public void Set(int field, int index, object? value)
    {
        Values[(field, index)] = value;
        Edits.Add($"set {field:x8}[{index}] = {Show(value)}");
    }

    public int Count(int listField) => Counts.TryGetValue(listField, out var n) ? n : 0;

    public void ListOp(int listField, RegistryListOp op, IReadOnlyList<object?> values)
    {
        Edits.Add($"{op} {listField:x8} [{string.Join(", ", values.Select(Show))}]");
        int n = Count(listField);
        Counts[listField] = op switch
        {
            RegistryListOp.Clear => 0,
            RegistryListOp.Append => n + values.Count,
            RegistryListOp.Remove => n - values.Count,
            _ => values.Count,
        };
    }

    // dev.32 R2d: a raw map's cells by field, and each key edit recorded
    public readonly Dictionary<int, List<RegistryRawValue>> Maps = new();
    public IReadOnlyList<RegistryRawValue> MapCells(int mapField) => Maps.TryGetValue(mapField, out var cells) ? cells : new List<RegistryRawValue>();
    public void SetKey(int mapField, string key, object? value) => Edits.Add($"set {mapField:x8}.{key} = {Show(value)}");

    private static string Show(object? v) => v switch
    {
        null => "null",
        IReadOnlyDictionary<string, object?> d => "{" + string.Join(", ", d.Select(kv => kv.Key + ": " + Show(kv.Value))) + "}",
        string[] a => "{" + string.Join("|", a) + "}",
        double d => d.ToString("R", System.Globalization.CultureInfo.InvariantCulture),
        _ => v.ToString() ?? "",
    };
}

public class RegistryTests
{
    private static readonly Assembly Asm = typeof(RegistrySchema).Assembly;

    // schema/registry/ids.lock.json, copied next to the test assembly by the project file
    private static string LockFile() => Path.Combine(AppContext.BaseDirectory, "ids.lock.json");

    private static IEnumerable<(PropertyInfo Prop, RegistryFieldAttribute Attr)> Attributed() =>
        from t in Asm.GetTypes()
        from p in t.GetProperties(BindingFlags.Public | BindingFlags.Instance)
        let a = p.GetCustomAttribute<RegistryFieldAttribute>()
        where a is not null
        select (p, a);

    [Fact]
    public void EveryCatalogFieldHasExactlyOneProperty()
    {
        var byField = Attributed().GroupBy(x => x.Attr.Field).ToDictionary(g => g.Key, g => g.ToList());
        foreach (var f in RegistrySchema.Fields)
        {
            Assert.True(byField.TryGetValue(f.Field, out var props), $"{f.Field} has no property");
            Assert.Single(props!);
            Assert.Equal(f.Applies, props![0].Attr.Applies);
            Assert.Equal(f.JoinedClient, props[0].Attr.JoinedClient);
            Assert.Contains(f.JoinedClient, new[] { "now", "worldLoad", "rejoin", "restart", "serverOnly", "localOnly", "unknown" });
            // an element's identity (a drop entry's item) is read-only once made, so it has a setter for an appended element; a list
            // and a raw map (dev.32 R2d) are edited through their object, never set whole
            var given = f.ReadOnly && f.Field.Contains("[]", StringComparison.Ordinal) && RegistrySchema.Find(f.Field[..f.Field.IndexOf("[]", StringComparison.Ordinal)])!.ReadOnly == false;
            Assert.Equal((f.ReadOnly && !given) || f.Type is RegistryFieldType.List or RegistryFieldType.Map, props[0].Prop.SetMethod is null);
            if (f.Type == RegistryFieldType.Map)
                Assert.Equal(typeof(RegistryRawMap), props[0].Prop.PropertyType);
            Assert.Equal(f.Raw, props[0].Attr.Raw);
            if (f.Type == RegistryFieldType.List)
            {
                var gen = props[0].Prop.PropertyType.GetGenericTypeDefinition();
                var want = f.Ops == RegistryOps.Indexed ? typeof(RegistryFixedList<>)
                    : f.Element == RegistryFieldType.Struct ? typeof(RegistryEntryList<>) : typeof(RegistryValueList<>);
                Assert.True(f.ReadOnly || gen == want, $"{f.Field} is a {gen.Name}, not a {want.Name}");
            }
            if (f.Type == RegistryFieldType.Ref)
                Assert.Equal(f.Optional, props[0].Prop.PropertyType == typeof(RegistryId?));
        }
        Assert.Equal(RegistrySchema.Fields.Count, byField.Count);
    }

    [Fact]
    public void CatalogFollowsTheIdsLock()
    {
        var lockJson = JsonNode.Parse(File.ReadAllText(LockFile()))!;
        var regs = lockJson["registries"]!.AsObject();
        int n = 0;
        foreach (var (name, reg) in regs)
        {
            // the Gate's registries (instance, assets) are not the catalog's: their binders and Kiln.Gate's fields have them
            if (reg!["kind"]?.GetValue<string>() is "instance" or "assets") continue;
            int rid = reg!["id"]!.GetValue<int>();
            Assert.Equal(reg["version"]!.GetValue<string>(), RegistrySchema.Versions[name]);
            foreach (var (path, field) in reg["fields"]!.AsObject())
            {
                var spec = RegistrySchema.Find(name + "." + path);
                Assert.True(spec is not null, $"{name}.{path} is locked but not in the catalog");
                Assert.Equal((rid << 16) | field!["id"]!.GetValue<int>(), spec!.Id);
                Assert.Equal(field["since"]!.GetValue<string>(), spec.Since);
                n++;
            }
        }
        Assert.Equal(n, RegistrySchema.Fields.Count);
    }

    [Fact]
    public void CatalogRowsAreKilnNames()
    {
        foreach (var f in RegistrySchema.Fields)
        {
            Assert.Matches("^[a-z][A-Za-z0-9]*\\.[a-z][A-Za-z0-9.\\[\\]]*$", f.Field);
            Assert.DoesNotContain("0x", f.Field);
            Assert.InRange((int)f.Applies, 1, 3);
        }
        // R1's five and dev.32's creatures, arsenals, perks, skills, stations, buffs, abilities, world, difficulty, limits, lootRules
        // and randomLoot (later waves add theirs)
        Assert.Superset(new HashSet<string> { "balance", "drops", "items", "loot", "recipes", "creatures", "arsenals", "perks", "skills", "stations",
                                              "buffs", "abilities", "world", "difficulty", "limits", "lootRules", "randomLoot", "impacts" },
                        RegistrySchema.Versions.Keys.ToHashSet());
    }

    [Fact]
    public void Dev32RoundTwoSpellFieldsAreTyped()
    {
        // buffs: magnitude (a number) and tick.interval (a time); abilities.length; the impacts registry over templates; items.launch
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("buffs.magnitude")!.Applies);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("buffs.tick.interval")!.Applies);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("abilities.length")!.Applies);
        Assert.True(RegistrySchema.Find("impacts.kind")!.ReadOnly);
        Assert.False(RegistrySchema.Find("impacts.lifetime")!.ReadOnly);
        Assert.False(RegistrySchema.Find("items.launch.speed")!.ReadOnly);
        Assert.Equal("0.1.2", RegistrySchema.Versions["buffs"]);  // R2d: the raw map (buffs.configs) added within 0.1
        Assert.Equal("0.1.1", RegistrySchema.Versions["impacts"]);  // dev.32 J1c: radius and gravity
        Assert.Equal(typeof(RegistryEntries<ImpactEntry>), typeof(RegistryStage).GetProperty("Impacts")!.PropertyType);
        Assert.Equal(typeof(TimeSpan), typeof(BuffTick).GetProperty("Interval")!.PropertyType);
        Assert.Equal(typeof(double), typeof(BuffEntry).GetProperty("Magnitude")!.PropertyType);
        Assert.Equal(typeof(TimeSpan), typeof(AbilityEntry).GetProperty("Length")!.PropertyType);
        Assert.Equal(typeof(ImpactPushBack), typeof(ImpactEntry).GetProperty("PushBack")!.PropertyType);
        Assert.Equal(typeof(double), typeof(ItemLaunch).GetProperty("Speed")!.PropertyType);
    }

    [Fact]
    public void Dev32BuffConfigsAreTheRawTier()
    {
        // R2d: buffs.configs, a raw map by config id: the only raw-tier field; its typed property is a RegistryRawMap
        var configs = RegistrySchema.Find("buffs.configs")!;
        Assert.Equal(RegistryFieldType.Map, configs.Type);
        Assert.True(configs.Raw);
        Assert.Equal(RegistryOps.Number, configs.Ops);
        Assert.Same(configs, RegistrySchema.Find("buffs.configs.0x765574f2"));  // a key reads as its map
        // review: a key place belongs to a raw map only; after a named field it is no field (never that named field)
        Assert.Null(RegistrySchema.Find("buffs.magnitude.0xfe2ff8bc"));
        Assert.Null(RegistrySchema.Find("buffs.tick.interval.0x765574f2"));
        Assert.Null(RegistrySchema.Find("buffs.duration.0x12345678"));
        Assert.Equal(new[] { "buffs.configs" }, RegistrySchema.Fields.Where(f => f.Raw).Select(f => f.Field).ToArray());
        var prop = typeof(BuffEntry).GetProperty("Configs")!;
        Assert.Equal(typeof(RegistryRawMap), prop.PropertyType);
        var attr = (RegistryFieldAttribute)Attribute.GetCustomAttribute(prop, typeof(RegistryFieldAttribute))!;
        Assert.True(attr.Raw);
        Assert.Equal("buffs.configs", attr.Field);
        Assert.Equal("0x765574f2", RegistryRawMap.KeyText(0x765574f2));
        Assert.True(RegistryRawMap.TryParseKey("0x765574F2", out var key) && key == 0x765574f2);
        Assert.False(RegistryRawMap.TryParseKey("0x7655", out _));
        Assert.False(RegistryRawMap.TryParseKey("WaitTime", out _));
    }

    [Fact]
    public void Dev32ItemConfigsAndImpactShapesAreTyped()
    {
        // dev.32 J1c: an item's impact configs as items fields (a gem's damage and debuff duration, the buff a food gives, the bonus
        // of food and gear, a potion's restore), items 0.1.3; an impact's sphere radius and gravity factor, impacts 0.1.1
        Assert.Equal("0.1.9", RegistrySchema.Versions["items"]);  // 0.1.4: the amounts of the buffs items apply; 0.1.5: bonus.fellDamage (TM2); 0.1.6: G11's read-only fields; 0.1.7: toolWear (G11b); 0.1.8: EMBER Q1a (glider, altarSlot, placed materials); 0.1.9: EMBER #10 (ammunition)
        foreach (var f in new[] { "items.gem.damage", "items.gem.debuffDuration", "items.buff.duration", "items.bonus.health", "items.bonus.stamina",
                                  "items.bonus.mana", "items.bonus.healthRegen", "items.bonus.staminaRegen", "items.bonus.manaRegen",
                                  "items.bonus.meleeDamage", "items.bonus.rangedDamage", "items.bonus.magicDamage", "items.restore.health",
                                  "items.restore.mana", "items.gem.debuffDamageMod", "items.bonus.movement", "items.bonus.attribute",
                                  "items.restore.healthShare", "items.restore.manaGain", "items.bonus.fellDamage", "impacts.radius", "impacts.gravity" })
        {
            var field = RegistrySchema.Find(f)!;
            Assert.Equal(RegistryApplies.Now, field.Applies);
            Assert.False(field.ReadOnly);
        }
        Assert.Equal(typeof(double), typeof(ItemGem).GetProperty("Damage")!.PropertyType);
        Assert.Equal(typeof(TimeSpan), typeof(ItemGem).GetProperty("DebuffDuration")!.PropertyType);
        Assert.Equal(typeof(TimeSpan), typeof(ItemBuff).GetProperty("Duration")!.PropertyType);
        Assert.Equal(typeof(double), typeof(ItemBonus).GetProperty("MeleeDamage")!.PropertyType);
        Assert.Equal(typeof(double), typeof(ItemRestore).GetProperty("Health")!.PropertyType);
        Assert.Equal(typeof(ItemGem), typeof(ItemEntry).GetProperty("Gem")!.PropertyType);
        Assert.Equal(typeof(double), typeof(ImpactEntry).GetProperty("Radius")!.PropertyType);
        Assert.Equal(typeof(double), typeof(ImpactEntry).GetProperty("Gravity")!.PropertyType);
    }

    // 0.2.0-dev.32.2 (client-looks): every field of a registry a player's own game owns is restart, client-side and localOnly (never
    // in the join check), writable; its one or every entry's DisplayName is never empty
    private static void ClientLook(string registry, int fields)
    {
        Assert.Equal("0.1.0", RegistrySchema.Versions[registry]);
        var specs = RegistrySchema.Fields.Where(f => f.Registry == registry).ToList();
        Assert.Equal(fields, specs.Count);
        foreach (var spec in specs)
            Assert.Equal((RegistryApplies.Restart, "localOnly", "client", false), (spec.Applies, spec.JoinedClient, spec.Side, spec.ReadOnly));
    }

    [Fact]
    public void DifficultyUiRegistryIsTyped()
    {
        // 47: the world settings menu's slider steps (one entry, 29 ordered lists of any length; day, night and starving in minutes)
        Assert.Equal(typeof(DifficultyUiEntry), typeof(RegistryStage).GetProperty("DifficultyUi")!.PropertyType);
        ClientLook("difficultyUi", 29);
        Assert.Equal("min", RegistrySchema.Find("difficultyUi.dayTime")!.Unit);
        Assert.Null(RegistrySchema.Find("difficultyUi.enemyDamage")!.Unit);
        Assert.Equal(RegistryFieldType.List, RegistrySchema.Find("difficultyUi.enemyDamage")!.Type);
        Assert.Equal(RegistryFieldType.Float, RegistrySchema.Find("difficultyUi.enemyDamage")!.Element);
        var cells = new FakeCells();
        var entry = new DifficultyUiEntry(RegistryId.Game("difficulty_ui"), cells);
        Assert.Equal(("difficultyUi", "Difficulty Sliders", DisplayNameSource.Derived), (entry.Registry, entry.DisplayName, entry.DisplayNameSource));
        entry.EnemyDamage.Replace([0.5, 1.0, 2.0]);
        Assert.Equal([$"Replace {DifficultyUiFields.EnemyDamage:x8} [0.5, 1, 2]"], cells.Edits);
    }

    [Fact]
    public void FogRegistryIsTyped()
    {
        // 48: the world's volumetric fog on each player's own game: five named materials, the weather's and the barriers' extinctions,
        // the height fog's two values (refused: the game overwrites them)
        Assert.Equal(typeof(FogEntry), typeof(RegistryStage).GetProperty("Fog")!.PropertyType);
        ClientLook("fog", 17);
        Assert.Equal(typeof(FogDeadly), typeof(FogEntry).GetProperty("Deadly")!.PropertyType);
        Assert.Equal(typeof(double), typeof(FogDeadly).GetProperty("Density")!.PropertyType);
        var cells = new FakeCells();
        var fog = new FogEntry(RegistryId.Game("fog"), cells);
        Assert.Equal(("fog", "Fog", DisplayNameSource.Derived), (fog.Registry, fog.DisplayName, fog.DisplayNameSource));
        fog.Deadly.Density = 0.8;
        fog.Barrier.Dangerous = 0.5;
        Assert.Equal([$"set {FogFields.DeadlyDensity:x8}[-1] = 0.8", $"set {FogFields.BarrierDangerous:x8}[-1] = 0.5"], cells.Edits);
    }

    [Fact]
    public void MapZoomRegistryIsTyped()
    {
        // 49: the map's zoom levels on each player's own game (a list of levels, each its scale; written in place)
        Assert.Equal(typeof(MapZoomEntry), typeof(RegistryStage).GetProperty("MapZoom")!.PropertyType);
        ClientLook("mapZoom", 2);
        Assert.Equal(typeof(RegistryEntryList<MapZoomLevel>), typeof(MapZoomEntry).GetProperty("Levels")!.PropertyType);
        Assert.Equal(typeof(double), typeof(MapZoomLevel).GetProperty("Scale")!.PropertyType);
        var cells = new FakeCells();
        cells.Counts[MapZoomFields.Levels] = 5;
        var zoom = new MapZoomEntry(RegistryId.Game("map_zoom"), cells);
        Assert.Equal(("mapZoom", "Map Zoom", DisplayNameSource.Derived), (zoom.Registry, zoom.DisplayName, zoom.DisplayNameSource));
        zoom.Levels[2].Scale = 3.5;
        Assert.Equal([$"set {MapZoomFields.LevelsScale:x8}[2] = 3.5"], cells.Edits);
    }

    [Fact]
    public void IntroRegistryIsTyped()
    {
        // 50: the start-up sequence's timing on each player's own game (times in seconds)
        Assert.Equal(typeof(IntroEntry), typeof(RegistryStage).GetProperty("Intro")!.PropertyType);
        ClientLook("intro", 4);
        foreach (var name in new[] { "LogoFade", "LogoHold", "AfterLogos", "MenuFade" })
            Assert.Equal(typeof(TimeSpan), typeof(IntroEntry).GetProperty(name)!.PropertyType);
        Assert.Equal("s", RegistrySchema.Find("intro.logoFade")!.Unit);
        var cells = new FakeCells();
        var intro = new IntroEntry(RegistryId.Game("intro"), cells);
        Assert.Equal(("intro", "Intro", DisplayNameSource.Derived), (intro.Registry, intro.DisplayName, intro.DisplayNameSource));
        intro.LogoFade = TimeSpan.FromSeconds(0.5);
        Assert.Equal([$"set {IntroFields.LogoFade:x8}[-1] = 00:00:00.5000000"], cells.Edits);
    }

    [Fact]
    public void MapMarkerLooksRegistryIsTyped()
    {
        // 51: how the map treats each kind of marker on each player's own game, by the kind's own id; its fast-travel action flag
        Assert.Equal(typeof(RegistryEntries<MapMarkerLookEntry>), typeof(RegistryStage).GetProperty("MapMarkerLooks")!.PropertyType);
        ClientLook("mapMarkerLooks", 1);
        Assert.Equal(typeof(bool), typeof(MapMarkerLookEntry).GetProperty("FastTravelAction")!.PropertyType);
        var cells = new FakeCells();
        var altar = new MapMarkerLookEntry(RegistryId.Game("marker_1095684e"), cells);
        Assert.Equal("mapMarkerLooks", altar.Registry);
        altar.FastTravelAction = false;
        Assert.Equal([$"set {MapMarkerLookFields.FastTravelAction:x8}[-1] = False"], cells.Edits);
        // its names: RegistryDisplayNameTests.A_map_marker_look_is_named_by_its_kind (the "registry views" collection, which owns
        // Kiln.Api's process-wide DisplayNames table: resetting it here raced that collection's tests)
    }

    [Fact]
    public void DifficultyPresetsRegistryIsTyped()
    {
        Assert.Equal(typeof(RegistryEntries<DifficultyPresetEntry>), typeof(RegistryStage).GetProperty("DifficultyPresets")!.PropertyType);
        Assert.Equal("0.1.0", RegistrySchema.Versions["difficultyPresets"]);
        var cells = new FakeCells();
        cells.Values[(DifficultyPresetFields.PresetId, -1)] = "hard";
        var hard = new DifficultyPresetEntry(RegistryId.Game("hard"), cells);
        hard.PlayerHealthFactor = 2.5;
        hard.TombstoneMode = DifficultyPresetTombstoneMode.NoTombstone;
        hard.DayTimeDuration = TimeSpan.FromSeconds(90);
        Assert.Equal(RegistryId.Game("hard"), hard.Id);
        Assert.Equal("difficultyPresets", hard.Registry);
        Assert.Equal("Hard", hard.DisplayName);
        Assert.Equal(DifficultyPresetIdentity.Hard, hard.PresetId);
        Assert.Null(typeof(DifficultyPresetEntry).GetProperty("PresetId")!.SetMethod);
        Assert.True(RegistrySchema.Find("difficultyPresets.presetId")!.ReadOnly);
        Assert.Equal(2.5, hard.PlayerHealthFactor);
        Assert.Equal(DifficultyPresetTombstoneMode.NoTombstone, hard.TombstoneMode);
        Assert.Equal(TimeSpan.FromSeconds(90), hard.DayTimeDuration);
        Assert.Equal(new[]
        {
            $"set {DifficultyPresetFields.PlayerHealthFactor:x8}[-1] = 2.5",
            $"set {DifficultyPresetFields.TombstoneMode:x8}[-1] = noTombstone",
            $"set {DifficultyPresetFields.DayTimeDuration:x8}[-1] = 00:01:30",
        }, cells.Edits);
        foreach (var field in new[] { "playerHealthFactor", "tombstoneMode", "dayTimeDuration" })
        {
            var spec = RegistrySchema.Find("difficultyPresets." + field)!;
            Assert.Equal(RegistryApplies.Restart, spec.Applies);
            Assert.Equal("serverOnly", spec.JoinedClient);
            Assert.False(spec.ReadOnly);
        }
    }

    [Fact]
    public void MovementRegistryIsTyped()
    {
        // 0.2.0-dev.32.1: the player templates' movement values (Jace's report, Appendix A "Player"): the step heights, the fall
        // damage distances and the discovery range now (read at use from the template), the slope angles at restart (taken when a
        // character is made), the steep floor angle and the slide values cautious (no game code reads them)
        Assert.Equal(typeof(RegistryEntries<MovementEntry>), typeof(RegistryStage).GetProperty("Movement")!.PropertyType);
        Assert.Equal("0.1.0", RegistrySchema.Versions["movement"]);
        foreach (var f in new[] { "movement.stepHeight.voxels", "movement.stepHeight.props", "movement.fallDamage.start", "movement.fallDamage.lethal",
                                  "movement.discoveryRange" })
            Assert.Equal(RegistryApplies.Now, RegistrySchema.Find(f)!.Applies);
        foreach (var f in new[] { "movement.slope.steepFloor", "movement.slope.sliding", "movement.slope.fallDamage", "movement.slope.slidingMaterial" })
            Assert.Equal(RegistryApplies.Restart, RegistrySchema.Find(f)!.Applies);
        Assert.Equal(RegistryApplies.WorldLoad, RegistrySchema.Find("movement.slide.maxUphillSpeed")!.Applies);
        Assert.Equal(typeof(double), typeof(MovementStepHeight).GetProperty("Voxels")!.PropertyType);
        Assert.Equal(typeof(double), typeof(MovementEntry).GetProperty("DiscoveryRange")!.PropertyType);
        Assert.NotNull(typeof(MovementSlope).GetProperty("Sliding")!.SetMethod);
        Assert.Equal(typeof(MovementFallDamage), typeof(MovementEntry).GetProperty("FallDamage")!.PropertyType);
        Assert.False(RegistrySchema.Find("movement.fallDamage.start")!.ReadOnly);
    }

    [Fact]
    public void Round3G11RegistriesAreTyped()
    {
        // the Gate, G11: the materials registries (restart, server-only, the loot item read-only), the spawns registry (now),
        // and the new fields of items (read-only), balance and creatures
        Assert.Equal(typeof(RegistryEntries<BuildingMaterialEntry>), typeof(RegistryStage).GetProperty("Materials")!.PropertyType);
        Assert.Equal(typeof(RegistryEntries<TerrainMaterialEntry>), typeof(RegistryStage).GetProperty("TerrainMaterials")!.PropertyType);
        Assert.Equal(typeof(RegistryEntries<SpawnerEntry>), typeof(RegistryStage).GetProperty("Spawns")!.PropertyType);
        Assert.Equal(RegistryApplies.Restart, RegistrySchema.Find("materials.hardness")!.Applies);
        Assert.True(RegistrySchema.Find("terrainMaterials.loot")!.ReadOnly);
        Assert.Null(typeof(BuildingMaterialEntry).GetProperty("Loot")!.SetMethod);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("spawns.maxAlive")!.Applies);
        Assert.Equal(typeof(System.TimeSpan), typeof(SpawnerTimeout).GetProperty("Min")!.PropertyType);
        Assert.True(RegistrySchema.Find("items.equipSlot")!.ReadOnly);
        Assert.Null(typeof(ItemEntry).GetProperty("Category")!.SetMethod);
        Assert.True(RegistrySchema.Find("balance.unlockCost.item")!.ReadOnly);
        Assert.False(RegistrySchema.Find("balance.salvage.start")!.ReadOnly);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("creatures.sight.coneAngle")!.Applies);
        Assert.Equal("0.1.0", RegistrySchema.Versions["materials"]);
        Assert.Equal("0.1.0", RegistrySchema.Versions["spawns"]);
    }

    [Fact]
    public void Dev32CreaturesArsenalsAndPerksAreTyped()
    {
        // pets and taming read a creature's kind (read-only), level and faction; its arsenal is a read-only reference
        Assert.True(RegistrySchema.Find("creatures.kind")!.ReadOnly);
        Assert.True(RegistrySchema.Find("creatures.arsenal")!.ReadOnly);
        Assert.False(RegistrySchema.Find("creatures.level")!.ReadOnly);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("creatures.faction")!.Applies);
        Assert.Equal(RegistryApplies.Now, RegistrySchema.Find("perks.damage.ice")!.Applies);  // round 3 (G11): traced, read at each hit's start
        Assert.Equal(RegistryApplies.WorldLoad, RegistrySchema.Find("perks.damage.healing")!.Applies);  // never read from a perk: cautious
        Assert.Equal(typeof(RegistryEntries<CreatureEntry>), typeof(RegistryStage).GetProperty("Creatures")!.PropertyType);
        Assert.Equal(typeof(RegistryEntries<ArsenalEntry>), typeof(RegistryStage).GetProperty("Arsenals")!.PropertyType);
        Assert.Equal(typeof(RegistryEntries<PerkEntry>), typeof(RegistryStage).GetProperty("Perks")!.PropertyType);
    }

    [Fact]
    public void EveryPublicTypeIsExperimental()
    {
        foreach (var t in Asm.GetExportedTypes())
        {
            var a = t.GetCustomAttribute<System.Diagnostics.CodeAnalysis.ExperimentalAttribute>();
            Assert.True(a is not null, $"{t.FullName} is not [Experimental]");
            Assert.Equal("KILNX031", a!.DiagnosticId);
        }
    }

    [Fact]
    public void SettingAPropertyRecordsAnAbsoluteEditInKilnShapes()
    {
        var c = new FakeCells();
        var item = new ItemEntry(RegistryId.Game("material_t1_wood_logs"), c);
        item.MaxStack = 500;
        item.Rarity = RegistryRarity.Epic;
        item.Damage.Fire = 0.5;
        item.Levels.Min = 3;
        item.Fuel.BurnTime = TimeSpan.FromSeconds(120);
        Assert.Equal(new[]
        {
            $"set {ItemFields.MaxStack:x8}[-1] = 500",
            $"set {ItemFields.Rarity:x8}[-1] = epic",
            $"set {ItemFields.DamageFire:x8}[-1] = 0.5",
            $"set {ItemFields.LevelsMin:x8}[-1] = 3",
            $"set {ItemFields.FuelBurnTime:x8}[-1] = 00:02:00",
        }, c.Edits);
        Assert.Equal(500, item.MaxStack);
        Assert.Equal(RegistryRarity.Epic, item.Rarity);
        Assert.Equal(0.5, item.Damage.Fire);
        Assert.Equal(RegistrySchema.Find("items.maxStack")!.Id, ItemFields.MaxStack);
    }

    [Fact]
    public void FlagsAreKilnNameSets()
    {
        var c = new FakeCells();
        var loot = new ItemLootEntry(RegistryId.Game("material_t1_wood_logs"), c);
        loot.Rarities = RegistryRarities.Rare | RegistryRarities.Legendary;
        Assert.Equal($"set {ItemLootFields.Rarities:x8}[-1] = {{rare|legendary}}", c.Edits.Single());
        Assert.Equal(RegistryRarities.Rare | RegistryRarities.Legendary, loot.Rarities);
        Assert.Throws<ArgumentException>(() => loot.Rarities = (RegistryRarities)(1u << 9));
    }

    [Fact]
    public void ReadsOfAWrongShapeAreNotSilent()
    {
        var c = new FakeCells();
        c.Values[(ItemFields.Rarity, -1)] = "mythic";
        var item = new ItemEntry(RegistryId.Game("x"), c);
        Assert.Throws<InvalidOperationException>(() => item.Rarity);
        Assert.Throws<ArgumentException>(() => item.Rarity = (RegistryRarity)42);
        Assert.Throws<ArgumentException>(() => item.Speed = double.NaN);
    }

    [Fact]
    public void ListsRecordEditsByValue()
    {
        var c = new FakeCells();
        var recipe = new RecipeEntry(RegistryId.Game("ammo_arrow_t1_flint"), c);
        var input = recipe.Inputs.AppendNew();
        input.Item = RegistryId.Game("material_t1_wood_logs");
        input.Count = 2;
        Assert.Equal(0, input.Index);
        Assert.Equal(1, recipe.Inputs.Count);
        Assert.Equal(1, recipe.Inputs.RemoveWhere(x => x.Item == RegistryId.Game("material_t1_wood_logs")));
        var item = new ItemEntry(RegistryId.Game("weapon_x"), c);
        item.Perks.Append(new RegistryId("game:perk_fire"));
        item.Perks.Remove(new RegistryId("game:perk_fire"));
        item.Perks.Clear();
        Assert.Equal(new[]
        {
            $"Append {RecipeFields.Inputs:x8} [null]",
            $"set {RecipeFields.InputsItem:x8}[0] = game:material_t1_wood_logs",
            $"set {RecipeFields.InputsCount:x8}[0] = 2",
            $"Remove {RecipeFields.Inputs:x8} [{{category: null, count: 2, item: game:material_t1_wood_logs}}]",
            $"Append {ItemFields.Perks:x8} [game:perk_fire]",
            $"Remove {ItemFields.Perks:x8} [game:perk_fire]",
            $"Clear {ItemFields.Perks:x8} []",
        }, c.Edits);
        Assert.Throws<ArgumentOutOfRangeException>(() => recipe.Inputs[5]);
    }

    [Fact]
    public void OnlyComposableListEditsExist()
    {
        // no insert or removal by index (those never compose): values are appended to value lists, new entries (their fields in
        // the append) to entry lists; an element is set by index as a data pack's "perks[0]" is
        foreach (var t in new[] { typeof(RegistryValueList<>), typeof(RegistryEntryList<>), typeof(RegistryFixedList<>) })
            Assert.DoesNotContain(t.GetMethods(), m => m.Name is "RemoveAt" or "Insert");
        Assert.DoesNotContain(typeof(RegistryValueList<>).GetMethods(), m => m.Name == "AppendNew");
        Assert.DoesNotContain(typeof(RegistryEntryList<>).GetMethods(), m => m.Name is "Append" or "Replace");
        Assert.DoesNotContain(typeof(RegistryFixedList<>).GetMethods(), m => m.Name is "Append" or "AppendNew" or "Clear" or "Remove" or "Replace");
    }

    [Fact]
    public void OptionalRefsClear()
    {
        var c = new FakeCells();
        var recipe = new RecipeEntry(RegistryId.Game("x"), c);
        var input = recipe.Inputs.AppendNew();
        input.Category = RegistryId.Game("wood");
        input.Item = null;
        Assert.Null(input.Item);
        Assert.Equal(RegistryId.Game("wood"), input.Category);
        Assert.Equal($"set {RecipeFields.InputsItem:x8}[0] = null", c.Edits.Last());
        Assert.False(RegistrySchema.Find("recipes.outputs[].item")!.Optional);
        Assert.True(RegistrySchema.Find("recipes.inputs[].category")!.Optional);
    }

    [Fact]
    public void FixedListsAreSetPerElement()
    {
        var c = new FakeCells();
        c.Counts[BalanceFields.XpPerLevel] = 5;
        var b = new BalanceEntry(RegistryId.Game("balance"), c);
        b.XpPerLevel[2] = 1500;
        Assert.Equal(1500, b.XpPerLevel[2]);
        Assert.Equal($"set {BalanceFields.XpPerLevel:x8}[2] = 1500", c.Edits.Single());
        Assert.Throws<ArgumentOutOfRangeException>(() => b.XpPerLevel[5] = 1);
        Assert.Equal(5, RegistrySchema.Find("balance.xpPerLevel")!.FixedLength);
        Assert.Equal("flameLevelMax", RegistrySchema.Find("balance.altarsPerFlameLevel")!.LengthField);
        Assert.Equal(RegistryOps.Indexed, RegistrySchema.Find("balance.altarsPerFlameLevel")!.Ops);
        Assert.True(RegistrySchema.Find("balance.flameLevelMax")!.ReadOnly);
    }

    // EMBER Q2: balance's other names (its page's "Other names"): playerLevelMax is xpCurve.levelMax, shroudTime is fogResistance;
    // both names reach the same cells, and RegistrySchema.Find reads the other name as the field
    [Fact]
    public void BalanceAliasesAreTheSameFields()
    {
        var c = new FakeCells();
        var b = new BalanceEntry(RegistryId.Game("balance"), c);
        b.PlayerLevelMax = 120;
        b.ShroudTime.Base = 300;
        b.ShroudTime.PerFlameLevel = 30;
        Assert.Equal(new[]
        {
            $"set {BalanceFields.XpCurveLevelMax:x8}[-1] = 120",
            $"set {BalanceFields.FogResistanceBase:x8}[-1] = 300",
            $"set {BalanceFields.FogResistancePerFlameLevel:x8}[-1] = 30",
        }, c.Edits);
        Assert.Equal(120, b.XpCurve.LevelMax);
        Assert.Equal(300, b.FogResistance.Base);
        Assert.Same(RegistrySchema.Find("balance.xpCurve.levelMax"), RegistrySchema.Find("balance.playerLevelMax"));
        Assert.Same(RegistrySchema.Find("balance.fogResistance.base"), RegistrySchema.Find("balance.shroudTime.base"));
        Assert.Same(RegistrySchema.Find("balance.fogResistance.perFlameLevel"), RegistrySchema.Find("balance.shroudTime.perFlameLevel"));
        Assert.Null(RegistrySchema.Find("balance.shroudTime"));  // a struct is no field, under either name
        Assert.Equal("0.1.5", RegistrySchema.Versions["balance"]);  // 0.1.5: knowledge reward family controls
        // one property per field carries its [RegistryField]: the other name's property does not
        Assert.Null(typeof(BalanceEntry).GetProperty(nameof(BalanceEntry.PlayerLevelMax))!.GetCustomAttribute<RegistryFieldAttribute>());
    }

    // loot-registry: the random loot of loot chests and loot containers (storage 0.1.2) with the container's slot count read-only on
    // storage and creatures (creatures 0.1.3): whole numbers 0 to 255 and no other limit of Kiln's, applied now, the server's alone
    [Fact]
    public void StorageLootFieldsAndTheSlotCount()
    {
        Assert.Equal("0.1.2", RegistrySchema.Versions["storage"]);
        Assert.Equal("0.1.3", RegistrySchema.Versions["creatures"]);
        foreach (var field in new[] { "storage.loot.slots.min", "storage.loot.slots.max" })
        {
            var spec = RegistrySchema.Find(field)!;
            Assert.Equal((RegistryFieldType.Int, RegistryApplies.Now, false, "serverOnly"), (spec.Type, spec.Applies, spec.ReadOnly, spec.JoinedClient));
            Assert.Equal(0.0, spec.Min);
            Assert.Equal(255.0, spec.Max);
        }
        var held = RegistrySchema.Find("storage.loot.disabled")!;  // held: the open fill never reads the flag, so the cautious applies
        Assert.Equal((RegistryFieldType.Bool, RegistryApplies.WorldLoad), (held.Type, held.Applies));
        foreach (var field in new[] { "storage.loot.slotsCap", "creatures.loot.slotsCap" })
        {
            var spec = RegistrySchema.Find(field)!;
            Assert.True(spec.ReadOnly, field);
            Assert.Equal((RegistryFieldType.Int, "serverOnly"), (spec.Type, spec.JoinedClient));
        }
        Assert.Null(typeof(StorageLoot).GetProperty(nameof(StorageLoot.SlotsCap))!.SetMethod);  // read-only: no setter
        Assert.Null(typeof(CreatureLoot).GetProperty(nameof(CreatureLoot.SlotsCap))!.SetMethod);
        Assert.NotNull(typeof(StorageLootSlots).GetProperty(nameof(StorageLootSlots.Min))!.SetMethod);
        Assert.NotNull(typeof(StorageLoot).GetProperty(nameof(StorageLoot.Disabled))!.SetMethod);
    }

    [Fact]
    public void ReadOnlyFieldsHaveNoSetter()
    {
        Assert.Null(typeof(ItemEntry).GetProperty(nameof(ItemEntry.HasDamage))!.SetMethod);
        Assert.Null(typeof(RecipeEntry).GetProperty(nameof(RecipeEntry.Station))!.SetMethod);
        Assert.Null(typeof(BalanceGear).GetProperty(nameof(BalanceGear.Seed))!.SetMethod);
        Assert.NotNull(typeof(ItemEntry).GetProperty(nameof(ItemEntry.MaxStack))!.SetMethod);
    }

    [Fact]
    public void FindNormalisesIndexes()
    {
        Assert.Equal("recipes.inputs[].count", RegistrySchema.Find("recipes.inputs[2].count")!.Field);
        Assert.Equal("drops.entries[].count.min", RegistrySchema.Find("drops.entries[*].count.min")!.Field);
        Assert.Equal(RegistryApplies.WorldLoad, RegistrySchema.Find("items.maxStack")!.Applies);
        Assert.Equal(RegistryApplies.Restart, RegistrySchema.Find("balance.levelCap")!.Applies);
        Assert.Equal("gear.power", RegistrySchema.Find("items.power")!.Formula);
        Assert.Equal("gear.armor", RegistrySchema.Find("items.armor.fire")!.Formula);
        Assert.Null(RegistrySchema.Find("items.maxStackSize"));
    }

    [Theory]
    [InlineData("game:material_t1_wood_logs", true, "game", "material_t1_wood_logs")]
    [InlineData("bigstacks:crate", false, "bigstacks", "crate")]
    [InlineData("game:template_x~1a2b3c4d", true, "game", "template_x~1a2b3c4d")]
    [InlineData("game:_hidden_thing", true, "game", "_hidden_thing")]
    public void Ids(string text, bool game, string mod, string name)
    {
        Assert.True(RegistryId.TryParse(text, out var id));
        Assert.Equal(game, id.IsGame);
        Assert.Equal(mod, id.Mod);
        Assert.Equal(name, id.Name);
        Assert.Equal(text, id.ToString());
    }

    [Theory]
    [InlineData("")]
    [InlineData("Material_T1")]
    [InlineData("game:Material_T1")]
    [InlineData("game:")]
    [InlineData(":x")]
    [InlineData("a:b:c")]
    [InlineData("game:x~zz")]
    [InlineData("game:x~1a2b")]
    [InlineData("game:a b")]
    [InlineData("game:x~1a2b3c4d~1a2b3c4d")]
    [InlineData("_mod:x")]
    public void BadIds(string text)
    {
        Assert.False(RegistryId.TryParse(text, out _));
        Assert.Throws<ArgumentException>(() => new RegistryId(text));
    }
}
