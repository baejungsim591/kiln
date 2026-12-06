// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;
using Kiln;
using Kiln.Registry;
using DataRegistry = Kiln.Registry.Registries;
using Xunit;
namespace Kiln.RegistryTests;
public sealed class RegistryEntryTests
{
    private static RegistryContext Frame(RegistryPhase phase, RegistryEntryPoint point = RegistryEntryPoint.GameStart, bool readOnly = false)
        => new(HostAccess.CreateContext(new ModInfo("test", "Test", "1", "."), 77, "."), point, phase, null, "entries",
            (_, _, field) => field switch
            {
                "inputs" or "outputs" => "[{\"item\":\"game:wood\",\"count\":1}]", "perks" => "[]",
                "impulses" => """[{"time":0.25,"duration":0.5,"upright.y":2},{"time":0.75,"duration":0.2,"upright.y":7}]""",
                "releases" => """[{"time":0.65},{"time":0.9}]""", _ => "10",
            }, (_, _) => ["game:wood"]) { ReadOnly = readOnly };
    [Fact]
    public void AddLikeBuffersOneStableDefinitionAndProjectsItsOwnTypedFields()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter();
        var view = DataRegistry.For(context); ItemEntry? retained = null;
        view.Add(stage => stage.Items.AddLike(new("test:logs"), new("game:wood"), item => { retained = item; Assert.Equal(10, item.MaxStack); item.MaxStack = 500; }));
        var ir = JsonNode.Parse(context.CaptureIr()!)!;
        Assert.Equal("add", ir["stage"]!.GetValue<string>()); Assert.Single(ir["edits"]!.AsArray());
        Assert.Equal("test:logs", ir["edits"]![0]!["id"]!.GetValue<string>());
        Assert.Equal("game:wood", ir["edits"]![0]!["like"]!.GetValue<string>());
        Assert.Equal(500, ir["edits"]![0]!["fields"]!["maxStack"]!.GetValue<int>());
        context.Close(); Assert.Equal(RegistryContextError.Closed, Assert.Throws<RegistryContextException>(() => retained!.MaxStack).Code);
    }
    // dev.32 round 3 (G6): entry add for every registry with an entry back-end; read-only definition fields given at the add
    [Fact]
    public void AddLikeReachesEveryRegistryWithAnEntryBackEnd()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter(); var view = DataRegistry.For(context);
        view.Add(stage =>
        {
            stage.Creatures.AddLike(new("test:wolf"), new("game:wolf"), _ => { });
            stage.Impacts.AddLike(new("test:bolt"), new("game:bolt"), _ => { });
            stage.Buffs.AddLike(new("test:chill"), new("game:buff_5f5d2f5c"), _ => { });
            stage.Perks.AddLike(new("test:venom"), new("game:perk_poison"), _ => { });
            stage.Abilities.AddLike(new("test:throw"), new("game:attack_throwstone"), _ => { });
            stage.Skills.AddLike(new("test:node"), new("game:skill_cfa5985b"), _ => { });
            stage.Loot.AddLike(new("test:logs"), new("game:wood"), _ => { });
            stage.Drops.AddLike(new("test:lily_seedling"), new("game:t5_plant_growth_yellow_gentian_seedling_0"), _ => { });  // kiln#198
        });
        var edits = JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray();
        Assert.Equal(["creatures", "impacts", "buffs", "perks", "abilities", "skills", "loot", "drops"], edits.Select(e => e!["registry"]!.GetValue<string>()));
        Assert.Equal("game:t5_plant_growth_yellow_gentian_seedling_0", edits[7]!["like"]!.GetValue<string>());
        Assert.All(edits, e => Assert.Equal("add", e!["entry"]!.GetValue<string>()));
        context.Close();
    }
    [Fact]
    public void AddLikeGivesReadOnlyDefinitionFieldsAtTheAdd()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter(); var view = DataRegistry.For(context);
        view.Add(stage =>
        {
            stage.Skills.AddLike(new("test:node"), new("game:skill_cfa5985b"), [new("game:skill_cfa5985b"), new("test:other")], _ => { });
            stage.Stations.AddLike(new("test:bench"), new("game:craftingstation_workbench"), new RegistryId("test:bench_item"), _ => { });
            stage.Recipes.AddLike(new("test:plank"), new("game:recipe"), new RegistryId("test:bench"), _ => { });
        });
        var edits = JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray();
        Assert.Equal(["game:skill_cfa5985b", "test:other"], edits[0]!["fields"]!["links"]!.AsArray().Select(l => l!.GetValue<string>()));
        Assert.Equal("test:bench_item", edits[1]!["fields"]!["item"]!.GetValue<string>());
        Assert.Equal("test:bench", edits[2]!["fields"]!["station"]!.GetValue<string>());
        Assert.Throws<ArgumentException>(() => view.Add(stage => stage.Skills.AddLike(new("test:lonely"), new("game:skill_cfa5985b"), [], _ => { })));
        context.Close();
    }
    [Fact]
    public void AddConfigureListsAreFoldedIntoTheDefinitionAndFaultsPublishNothing()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter(); var view = DataRegistry.For(context);
        Assert.Throws<InvalidOperationException>(() => view.Add(stage => stage.Items.AddLike(new("test:fault"), new("game:wood"), _ => throw new InvalidOperationException("fault"))));
        Assert.Null(context.CaptureIr());
        view.Add(stage => stage.Recipes.AddLike(new("test:recipe"), new("game:recipe"), recipe => {
            recipe.Inputs.Clear(); var input = recipe.Inputs.AppendNew(); input.Item = new RegistryId("game:wood"); input.Count = 2;
        }));
        var ir = JsonNode.Parse(context.CaptureIr()!)!; Assert.Single(ir["edits"]!.AsArray());
        Assert.Equal(2, ir["edits"]![0]!["fields"]!["inputs"]![0]!["count"]!.GetValue<int>()); context.Close();
    }
    [Fact]
    public void AddNamespacesAndReadOnlyContextsFailBeforeRecording()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter(); var view = DataRegistry.For(context);
        Assert.Throws<ArgumentException>(() => view.Add(stage => stage.Items.AddLike(new("other:logs"), new("game:wood"), _ => { })));
        Assert.Null(context.CaptureIr()); context.Close();
        var readOnly = Frame(RegistryPhase.Add, readOnly: true); using var readScope = readOnly.Enter();
        var resolved = DataRegistry.For(readOnly);
        Assert.Equal(RegistryContextError.ReadOnly, Assert.Throws<RegistryContextException>(() => resolved.Add(stage => stage.Items.AddLike(new("test:logs"), new("game:wood"), _ => { }))).Code);
        Assert.Null(readOnly.CaptureIr()); readOnly.Close();
    }
    [Fact]
    public void LocalCloneCyclesFailBeforeConfigureCanRecursivelyReadThem()
    {
        var context = Frame(RegistryPhase.Add); using var scope = context.Enter(); var view = DataRegistry.For(context);
        view.Add(stage => stage.Items.AddLike(new("test:a"), new("test:b"), _ => { }));
        var configured = false;
        Assert.Throws<ArgumentException>(() => view.Add(stage => stage.Items.AddLike(new("test:b"), new("test:a"), _ => configured = true)));
        Assert.False(configured); Assert.Single(JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray()); context.Close();
    }
    [Fact]
    public void RemoveUsesHiddenEntryIrAndFinalKeepsItsPhase()
    {
        var context = Frame(RegistryPhase.Final); using var scope = context.Enter(); var view = DataRegistry.For(context);
        view.Final(stage => { stage.Items.Remove("game:wood"); stage.Recipes.Remove("game:recipe"); stage.Loot.Remove("game:wood"); });
        var ir = JsonNode.Parse(context.CaptureIr()!)!; Assert.Equal("final", ir["stage"]!.GetValue<string>());
        Assert.Equal(3, ir["edits"]!.AsArray().Count);
        Assert.All(ir["edits"]!.AsArray(), edit => Assert.Equal("remove", edit!["entry"]!.GetValue<string>())); context.Close();
    }
    [Fact]
    public void LaterPointsRecordEntryIntentSoNativeCanReturnRestartRequired()
    {
        var context = Frame(RegistryPhase.Alter, RegistryEntryPoint.Manual); using var scope = context.Enter(); var view = DataRegistry.For(context);
        view.Add(stage => stage.Items.AddLike(new("test:logs"), new("game:wood"), item => item.MaxStack = 50));
        view.Items.Remove("game:wood");
        Assert.Equal(2, JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray().Count); context.Close();
    }
    // Abilities 0.1.2: nested impulse leaves and later events retain their index and serialize times as seconds.
    [Fact]
    public void AbilityEventListsReadAndWriteTypedLeavesThroughTheStage()
    {
        var context = Frame(RegistryPhase.Alter);
        using var scope = context.Enter();
        RegistryAbilityPushUpright? retained = null;
        DataRegistry.For(context).Alter(stage =>
        {
            var cast = stage.Abilities["game:test_ability"];
            Assert.Equal(2, cast.Impulses.Count);
            Assert.Equal(2, cast.Releases.Count);
            retained = cast.Impulses[0].Upright;
            Assert.Equal(2.0, retained.Y);
            Assert.Equal(TimeSpan.FromSeconds(0.25), cast.Impulses[0].Time);
            Assert.Equal(TimeSpan.FromSeconds(0.9), cast.Releases[1].Time);
            retained.Y = 4.5;
            cast.Impulses[1].Duration = TimeSpan.FromSeconds(0.8);
            cast.Releases[1].Time = TimeSpan.FromSeconds(0.8);
            Assert.Equal(4.5, cast.Impulses[0].Upright.Y);
            Assert.Equal(7.0, cast.Impulses[1].Upright.Y);
            Assert.Equal(TimeSpan.FromSeconds(0.8), cast.Impulses[1].Duration);
            Assert.Equal(TimeSpan.FromSeconds(0.8), cast.Releases[1].Time);
            Assert.Equal(TimeSpan.FromSeconds(0.65), cast.Releases[0].Time);
        });
        var edits = JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray();
        Assert.Equal(new[] { "impulses[0].upright.y", "impulses[1].duration", "releases[1].time" },
            edits.Select(e => e!["field"]!.GetValue<string>()));
        Assert.Equal(new[] { 4.5, 0.8, 0.8 }, edits.Select(e => e!["op"]!.GetValue<double>()));
        Assert.All(edits, e =>
        {
            Assert.Equal("abilities", e!["registry"]!.GetValue<string>());
            Assert.Equal("game:test_ability", e["select"]!.GetValue<string>());
        });
        context.Close();
        Assert.Equal(RegistryContextError.Closed, Assert.Throws<RegistryContextException>(() => retained!.Y).Code);
    }

    // abil-range (abilities 0.1.3, owner: no arbitrary caps): timing.<kind> and length take any duration the game's keen::Time holds,
    // 0 to 9223372036 s as the event lists' times (was 600), and the stage records a long one as its seconds
    [Fact]
    public void AbilityTimingAndLengthTakeAnyGameDuration()
    {
        var scalars = RegistrySchema.Fields.Where(f => f.Field == "abilities.length" || f.Field.StartsWith("abilities.timing.", StringComparison.Ordinal)).ToList();
        Assert.Equal(9, scalars.Count);
        Assert.All(scalars, f => Assert.True(f.Type == RegistryFieldType.Time && f.Min == 0.0 && f.Max == 9223372036.0, $"{f.Field}: {f.Min}..{f.Max}"));
        Assert.Equal("0.1.3", RegistrySchema.Versions["abilities"]);
        var context = Frame(RegistryPhase.Alter);
        using var scope = context.Enter();
        DataRegistry.For(context).Alter(stage =>
        {
            var cast = stage.Abilities["game:test_ability"];
            cast.Length = TimeSpan.FromSeconds(86400);
            cast.Timing.Release = TimeSpan.FromSeconds(9223372036);
            Assert.Equal(TimeSpan.FromSeconds(86400), cast.Length);
            Assert.Equal(TimeSpan.FromSeconds(9223372036), cast.Timing.Release);
        });
        var edits = JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray();
        Assert.Equal(new[] { ("length", 86400.0), ("timing.release", 9223372036.0) },
            edits.Select(e => (e!["field"]!.GetValue<string>(), e["op"]!.GetValue<double>())));
        context.Close();
    }

    // dev.32: the buffs and abilities registries through the stage: typed entries, a time as seconds, an enum as its Kiln name,
    // read-only fields without a setter.
    [Fact]
    public void BuffsAndAbilitiesAreTypedRegistriesOfTheStage()
    {
        var context = new RegistryContext(HostAccess.CreateContext(new ModInfo("test", "Test", "1", "."), 77, "."), RegistryEntryPoint.GameStart,
            RegistryPhase.Alter, null, "entries", (_, _, field) => field switch
            {
                "duration" => "10.0", "stacking" => "\"refresh\"", "kind" => "\"debuff\"", "saved" => "false", _ => "0.65",
            }, (_, _) => ["game:buff_5f425faf"]);
        using var scope = context.Enter();
        var view = DataRegistry.For(context);
        view.Alter(stage =>
        {
            var poison = stage.Buffs["game:buff_5f425faf"];
            Assert.Equal(TimeSpan.FromSeconds(10), poison.Duration);
            Assert.Equal(BuffStacking.Refresh, poison.Stacking);
            Assert.Equal(BuffKind.Debuff, poison.Kind);
            Assert.False(poison.Saved);
            poison.Duration = TimeSpan.FromSeconds(30);
            poison.Stacking = BuffStacking.Replace;
            var cast = stage.Abilities["game:attack_player_staff_fixedanim_fireball_fast"];
            Assert.Equal(TimeSpan.FromSeconds(0.65), cast.Timing.Release);
            cast.Timing.Release = TimeSpan.FromSeconds(0.45);
        });
        var edits = JsonNode.Parse(context.CaptureIr()!)!["edits"]!.AsArray();
        Assert.Equal(3, edits.Count);
        Assert.Equal(("buffs", "duration", 30.0), (edits[0]!["registry"]!.GetValue<string>(), edits[0]!["field"]!.GetValue<string>(), edits[0]!["op"]!.GetValue<double>()));
        Assert.Equal("replace", edits[1]!["op"]!.GetValue<string>());
        Assert.Equal(("abilities", "timing.release", 0.45), (edits[2]!["registry"]!.GetValue<string>(), edits[2]!["field"]!.GetValue<string>(), edits[2]!["op"]!.GetValue<double>()));
        Assert.Null(typeof(BuffEntry).GetProperty(nameof(BuffEntry.Kind))!.SetMethod);
        Assert.Null(typeof(BuffEntry).GetProperty(nameof(BuffEntry.Saved))!.SetMethod);
        context.Close();
    }
}
