// SPDX-License-Identifier: MIT
#pragma warning disable KILNX031
using System.Text.Json.Nodes;
using TestMods;
using Xunit;
using DataRegistry = Kiln.Registry.Registries;

namespace Kiln.TestKit.Tests;

public sealed class RegistryAuthoringTests
{
    [Fact]
    public void ASeededAuthorRecordsIrAndExpiresCellsWithoutClaimingNativeAvailability()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkRegistryMod>(new ModManifest("tk-registry")); kiln.Boot();
        kiln.Registry.Seed("items", "game:wood", "maxStack", "10");
        var text = kiln.Registry.Author(mod);
        var ir = JsonNode.Parse(text!)!;
        Assert.Equal("remove", ir["edits"]![0]!["entry"]!.GetValue<string>());
        Assert.Equal("loot", ir["edits"]![0]!["registry"]!.GetValue<string>());
        Assert.Equal(15, ir["edits"]![1]!["op"]!.GetValue<int>());
        Assert.Equal("alter", ir["stage"]!.GetValue<string>());
        var add = JsonNode.Parse(kiln.Registry.Author(mod, phase: RegistryPhase.Add)!)!;
        Assert.Equal("add", add["stage"]!.GetValue<string>());
        Assert.Equal("tk-registry:logs", add["edits"]![0]!["id"]!.GetValue<string>());
        Assert.Equal("game:wood", add["edits"]![0]!["like"]!.GetValue<string>());
        Assert.Equal(17, add["edits"]![0]!["fields"]!["maxStack"]!.GetValue<int>());
        Assert.False(DataRegistry.Available);
        Assert.Contains(Coverage.All, row => row.Area == "Registry authoring" && row.Kind == CoverageKind.RecordingFake && row.Capabilities.Count == 0);
        kiln.Unload(mod); // the mod verifies that a retained cell failed closed and releases it
    }
    // 0.2.0-dev.32: Registries.Reauthor offline is recorded (the test runs the pass itself with Author or RunReauthored)
    // refused as in a game
    [Fact]
    public void ReauthorRequestsAreRecordedNotRun()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkRegistryMod>(new ModManifest("tk-registry")); kiln.Boot();
        Assert.True(kiln.As(mod, () => Kiln.Registry.Registries.Reauthor().Ok));   // only WorldLoad is authored again: the call says so
        Assert.Equal(new[] { "tk-registry" }, kiln.Registry.Reauthors);
        kiln.Unload(mod);
    }
    // dev.32 api-shape: Author holds a call to a registry's cap of edits per call (RegistrySchema.EditsPerCall) as Kiln does:
    // one call over it is refused whole, nothing of it applies (Author gives no IR) and Refused says why, in Kiln's words.
    [Fact]
    public void ACallOverARegistrysCapIsRefusedWhole()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkRegistryMod>(new ModManifest("tk-registry")); kiln.Boot();
        kiln.Registry.Seed("items", "game:wood", "maxStack", "10");
        for (var i = 0; i < 4097; ++i) kiln.Registry.Seed("items", $"game:bulk_{i:d4}", "maxStack", "10");
        Assert.Null(kiln.Registry.Author(mod, phase: RegistryPhase.Final));
        Assert.StartsWith("items: 4098 edits in one call, over this registry's cap of 4096 edits per call", kiln.Registry.Refused);
        Assert.True(kiln.HasLog("over its cap of 4096 edits per call", mod.Id), kiln.DumpLogs());
        Assert.NotNull(kiln.Registry.Author(mod));  // under the cap: taken, Refused cleared
        Assert.Null(kiln.Registry.Refused);
        kiln.Unload(mod);
    }
    // dev.32 api-shape: RunReauthored runs the WorldLoad pass as Kiln runs a re-authored one (Registry.Reauthor): off the tick,
    // on a thread of its own (context.OffTick), where a tick-thread API is refused. A pass that calls one (caught or not) is never
    // landed: Refused says so, as Kiln then runs the mod's passes on the tick; the uncaught refusal is the test's.
    [Fact]
    public void AReauthoredPassRunsOffTheTick()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkRegistryMod>(new ModManifest("tk-registry")); kiln.Boot();
        kiln.Registry.Seed("items", "game:wood", "maxStack", "10");
        var ir = JsonNode.Parse(kiln.Registry.RunReauthored(mod)!)!;    // the mod's Alter pass reads context.OffTick
        Assert.Equal(1, ir["edits"]![1]!["op"]!.GetValue<int>());        // TkRegistryMod: MaxStack = 1 off the tick
        Assert.Null(kiln.Registry.Refused);
        Assert.Contains("re-authored registry pass", OffTickRefusal(kiln, mod));
        Assert.Contains("needs the tick thread", kiln.Registry.Refused);
        Assert.NotNull(kiln.Registry.RunReauthored(mod, offTick: false, phase: RegistryPhase.Final));  // on the tick it is taken
        Assert.Null(kiln.Registry.Refused);
        kiln.Unload(mod);
    }
    // 0.2.0-dev.32 round 2: buffs.magnitude, buffs.tick.interval, abilities.length, the impacts registry and items.launch author
    // offline over seeded values like every registry (a time as seconds, an enum by its Kiln name); R2d: a raw map key (buffs.configs)
    // over a seeded map ({"0x...": {"kind", "value"}})
    [Fact]
    public void SpellFieldsAuthorOverSeededValues()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkSpellRegistryMod>(new ModManifest("tk-spells")); kiln.Boot();
        kiln.Registry.Seed("buffs", "game:buff_748645cd", "magnitude", "3");
        kiln.Registry.Seed("buffs", "game:buff_748645cd", "tick.interval", "0.9");
        kiln.Registry.Seed("buffs", "game:buff_748645cd", "configs", """{"0x33333333": {"kind": "sint32", "value": 7}, "0x765574f2": {"kind": "time", "value": 0.9}}""");
        kiln.Registry.Seed("abilities", "game:attack_player_staff_fixedanim_fireball_fast", "length", "2.083");
        kiln.Registry.Seed("impacts", "game:projectile_player_staff_fireball_1", "kind", "\"projectile\"");
        kiln.Registry.Seed("impacts", "game:projectile_player_staff_fireball_1", "lifetime", "5");
        kiln.Registry.Seed("impacts", "game:projectile_player_staff_fireball_1", "pushBack", "\"small\"");
        kiln.Registry.Seed("items", "game:ammo_t1_spell_fire_ball_lvl10", "launch.speed", "30");
        kiln.Registry.Seed("impacts", "game:projectile_player_staff_fireball_1", "radius", "0.25");
        kiln.Registry.Seed("impacts", "game:projectile_player_staff_fireball_1", "gravity", "0.1");
        kiln.Registry.Seed("items", "game:t1_gem_gemofbleeding", "gem.damage", "8");
        kiln.Registry.Seed("items", "game:t1_gem_gemofbleeding", "gem.debuffDuration", "6");
        kiln.Registry.Seed("items", "game:food_t6_dish_hydration_coffeeblack", "buff.duration", "3300");
        kiln.Registry.Seed("items", "game:food_t6_dish_hydration_coffeeblack", "bonus.stamina", "30");
        kiln.Registry.Seed("items", "game:food_t6_dish_hydration_coffeeblack", "bonus.meleeDamage", "0.06");
        kiln.Registry.Seed("items", "game:consumable_potion_health_t4", "restore.health", "800");
        kiln.Registry.Seed("items", "game:consumable_bandage_t1", "restore.healthShare", "0.04");
        var edits = JsonNode.Parse(kiln.Registry.Author(mod)!)!["edits"]!.AsArray();
        JsonNode? Op(string registry, string field) =>
            edits.FirstOrDefault(e => (string?)e!["registry"] == registry && (string?)e["field"] == field)?["op"];
        Assert.Equal(6.0, Op("buffs", "magnitude")!.GetValue<double>());
        Assert.Equal(0.45, Op("buffs", "tick.interval")!.GetValue<double>(), 6);
        Assert.Equal(1.583, Op("abilities", "length")!.GetValue<double>(), 6);
        Assert.Equal(8.0, Op("impacts", "lifetime")!.GetValue<double>());
        Assert.Equal("big", Op("impacts", "pushBack")!.GetValue<string>());
        Assert.Equal(40.0, Op("items", "launch.speed")!.GetValue<double>());
        Assert.Null(Op("impacts", "kind"));  // read-only: read, never written
        Assert.Equal(8.0, Op("buffs", "configs.0x33333333")!.GetValue<double>());  // R2d: a raw map key over its seeded map
        Assert.Null(Op("buffs", "configs"));
        // dev.32 J1c
        Assert.Equal(0.5, Op("impacts", "radius")!.GetValue<double>(), 6);
        Assert.Equal(0.0, Op("impacts", "gravity")!.GetValue<double>());
        Assert.Equal(14.0, Op("items", "gem.damage")!.GetValue<double>());
        Assert.Equal(9.0, Op("items", "gem.debuffDuration")!.GetValue<double>(), 6);
        Assert.Equal(5400.0, Op("items", "buff.duration")!.GetValue<double>(), 6);
        Assert.Equal(50.0, Op("items", "bonus.stamina")!.GetValue<double>());
        Assert.Equal(0.1, Op("items", "bonus.meleeDamage")!.GetValue<double>(), 6);
        Assert.Equal(1000.0, Op("items", "restore.health")!.GetValue<double>(), 6);
        Assert.Equal(0.1, Op("items", "restore.healthShare")!.GetValue<double>(), 6);
        kiln.Unload(mod);
    }
    // dev.32 R3c: the storage registry and a skill node's amount author offline like any registry (generic by name)
    [Fact]
    public void StorageAndSkillAmountsAuthorOffline()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkStorageMod>(new ModManifest("tk-storage")); kiln.Boot();
        kiln.Registry.Seed("storage", "game:prop_decoration_t1_storage_24", "craftingStock", "false");
        kiln.Registry.Seed("storage", "game:prop_decoration_t1_storage_24", "areaDeposit", "null");
        kiln.Registry.Seed("skills", "game:skill_81d8b64f", "amount", "1");
        kiln.Registry.Seed("storage", "game:lootchest_random_silver_nomultiplayerscaling", "loot.slots.min", "1");
        kiln.Registry.Seed("storage", "game:lootchest_random_silver_nomultiplayerscaling", "loot.slots.max", "4");
        kiln.Registry.Seed("storage", "game:lootcontainer_corpse", "loot.disabled", "false");
        var ir = JsonNode.Parse(kiln.Registry.Author(mod)!)!;
        var edits = ir["edits"]!.AsArray();
        JsonNode? Edit(string registry, string field) =>
            edits.FirstOrDefault(e => e!["registry"]!.GetValue<string>() == registry && e["field"]!.GetValue<string>() == field);
        Assert.True(Edit("storage", "craftingStock")!["op"]!.GetValue<bool>());
        Assert.True(Edit("storage", "areaDeposit")!["op"]!.GetValue<bool>());
        Assert.Equal(2.0, double.Parse(Edit("skills", "amount")!["op"]!.ToJsonString(), System.Globalization.CultureInfo.InvariantCulture));
        Assert.Equal("game:prop_decoration_t1_storage_24", Edit("storage", "craftingStock")!["select"]!.GetValue<string>());  // a typed set selects its id
        // loot-registry: the loot chests' and loot containers' random loot, nested fields of the storage registry
        Assert.Equal(2.0, Edit("storage", "loot.slots.min")!["op"]!.GetValue<double>());
        Assert.Equal(2.0, Edit("storage", "loot.slots.max")!["op"]!.GetValue<double>());
        Assert.True(Edit("storage", "loot.disabled")!["op"]!.GetValue<bool>());
        Assert.Equal("game:lootchest_random_silver_nomultiplayerscaling", Edit("storage", "loot.slots.min")!["select"]!.GetValue<string>());
        kiln.Unload(mod);
    }
    [Fact]
    public void MissingSeedsThrowInsteadOfInventingGameValues()
    {
        using var kiln = new KilnHarness();
        var mod = kiln.Load<TkRegistryMod>(new ModManifest("tk-registry")); kiln.Boot();
        MissingSeed(kiln, mod);
        kiln.Unload(mod);
    }
    // The off-tick refusal the pass did not catch, as its message only: the exception's stack references the collectible mod
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static string OffTickRefusal(KilnHarness kiln, ModHandle mod)
        => Assert.Throws<InvalidOperationException>(() => kiln.Registry.RunReauthored(mod, phase: RegistryPhase.Final)).Message;
    // A caught exception's stack itself references the collectible author's method. Release the assertion's local first.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static void MissingSeed(KilnHarness kiln, ModHandle mod)
        => Assert.Throws<KeyNotFoundException>(() => kiln.Registry.Author(mod));
}
