// SPDX-License-Identifier: MIT
// The Spawn page's op, `spawn` (Ops.Spawn.cs): with level, health and damage it makes the creatures as Raids and
// creature_spawn do (a CreatureOrder through the creature host: level and damage in a private variant, health as a factor
// on each hit); without them it is the plain Spawn.Group spawn it always was. The op's rules (SpawnOp) run here over the
// creature host fake; the real mod, in a KilnHarness (which has no Kiln.Creatures) over KAP, covers the plain spawn and the
// refusals, each scenario in its own load context.
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Admin.Tests;

public sealed class SpawnStrengthTests
{
    private static readonly WorldPosition Spot = new(100, 5, -40);

    private static JsonObject Req(int count, params (string Key, JsonNode? Value)[] more)
    {
        var o = new JsonObject { ["count"] = count, ["x"] = Spot.X, ["y"] = Spot.Y, ["z"] = Spot.Z, ["spread"] = 6 };
        foreach (var (k, v) in more) o[k] = v;
        // as the op gets it from KAP: parsed, so its numbers read as any number (a JsonValue made from an int does not)
        return (JsonObject)JsonNode.Parse(o.ToJsonString())!;
    }

    /// <summary>The plain spawn, as a record of what it was asked.</summary>
    private sealed class Plain
    {
        public readonly List<(WorldPosition At, int Count, double Spread)> Calls = [];
        public Task<int> Run(WorldPosition at, int count, double spread)
        {
            Calls.Add((at, count, spread));
            return Task.FromResult(count);
        }
    }

    [Fact]
    public async Task Spawn_with_level_health_and_damage_orders_each_creature_with_them()
    {
        var host = new CreatureHostFake();
        var plain = new Plain();
        var r = await Ops.SpawnOp(Req(3, ("level", 12), ("health", 3.5), ("damage", 1.5)), "Enemy_Wolf", host, plain.Run);
        Assert.Equal((3, 0), (r["spawned"]!.GetValue<int>(), r["failed"]!.GetValue<int>()));
        Assert.Empty(plain.Calls);  // not the plain spawn
        Assert.Equal(3, host.Orders.Count);
        foreach (var o in host.Orders)
        {
            Assert.Equal("Enemy_Wolf", o.What);
            Assert.Equal((12, 3.5, 1.5, "game"), (o.Level, o.Health, o.Damage, o.Loot));
            Assert.Equal("admin", o.Tag);  // despawn_spawned's tag
            Assert.False(o.Transient);
            Assert.False(o.DespawnOnUnload);
            // on the circle of the spread around the spot, as the plain spawn puts them
            Assert.Equal(6, Math.Sqrt(Math.Pow(o.At.X - Spot.X, 2) + Math.Pow(o.At.Z - Spot.Z, 2)), 6);
            Assert.Equal(Spot.Y, o.At.Y);
        }
        Assert.Equal(3, host.Orders.Select(o => (o.At.X, o.At.Z)).Distinct().Count());
        // the answer says what was applied (a Kiln.Admin from before them does not: the Spawn page warns then)
        Assert.Equal((12, 3.5, 1.5), (r["level"]!.GetValue<int>(), r["health"]!.GetValue<double>(), r["damage"]!.GetValue<double>()));
    }

    [Fact]
    public async Task Each_of_the_three_alone_leaves_the_others_the_games_own_and_one_creature_stands_on_the_spot()
    {
        var host = new CreatureHostFake();
        var plain = new Plain();
        await Ops.SpawnOp(Req(1, ("level", 40)), "Enemy_Wolf", host, plain.Run);
        await Ops.SpawnOp(Req(1, ("health", 2)), "Enemy_Wolf", host, plain.Run);
        await Ops.SpawnOp(Req(1, ("damage", 0.5)), "Enemy_Wolf", host, plain.Run);
        // the page sends only what is set; a null is "not given"
        await Ops.SpawnOp(Req(1, ("level", 7), ("health", null)), "Enemy_Wolf", host, plain.Run);
        var expected = new (int? Level, double? Health, double? Damage)[] { (40, null, null), (null, 2.0, null), (null, null, 0.5), (7, null, null) };
        Assert.Equal(expected, host.Orders.Select(o => (o.Level, o.Health, o.Damage)).ToArray());
        Assert.All(host.Orders, o => Assert.Equal(Spot, o.At));
        Assert.Empty(plain.Calls);
    }

    [Fact]
    public async Task Without_them_or_with_the_games_own_values_it_is_the_plain_spawn_and_needs_no_creature_host()
    {
        var plain = new Plain();
        var r = await Ops.SpawnOp(Req(2), "Enemy_Wolf", null, plain.Run);
        Assert.Equal((2, 0, true), (r["spawned"]!.GetValue<int>(), r["failed"]!.GetValue<int>(), r["reason"] is null));
        Assert.Equal((Spot, 2, 6.0), Assert.Single(plain.Calls));
        // the keys are there, empty: the answer of a server that knows the fields
        Assert.All(new[] { "level", "health", "damage" }, k => { Assert.True(r.ContainsKey(k)); Assert.Null(r[k]); });
        // 1 is the game's own health and damage, as in Raids (CreatureOrders keeps it as null); null is not given
        var host = new CreatureHostFake();
        await Ops.SpawnOp(Req(1, ("health", 1), ("damage", 1), ("level", null)), "Enemy_Wolf", host, plain.Run);
        Assert.Equal(2, plain.Calls.Count);
        Assert.Empty(host.Orders);
        // the spread is 4 when not given, as before
        var noSpread = Req(3);
        noSpread.Remove("spread");
        await Ops.SpawnOp(noSpread, "Enemy_Wolf", null, plain.Run);
        Assert.Equal(4.0, plain.Calls[^1].Spread);
    }

    [Theory]
    [InlineData("level", 0, "level: a whole number, at least 1")]
    [InlineData("level", -3, "level: a whole number, at least 1")]
    [InlineData("level", 2.5, "level: a whole number, at least 1")]
    [InlineData("health", 0, "health: a factor above 0")]
    [InlineData("health", -1, "health: a factor above 0")]
    [InlineData("damage", 0, "damage: a factor above 0")]
    [InlineData("damage", -0.5, "damage: a factor above 0")]
    public async Task Values_that_mean_nothing_are_refused_as_everywhere_else_before_the_first_creature(string key, double value, string message)
    {
        var host = new CreatureHostFake();
        var plain = new Plain();
        var e = await Assert.ThrowsAsync<AdminError>(() => Ops.SpawnOp(Req(2, (key, value)), "Enemy_Wolf", host, plain.Run));
        Assert.Contains(message, e.Message);
        Assert.Empty(host.Orders);
        Assert.Empty(plain.Calls);
        // a good value beside a bad one: still nothing
        await Assert.ThrowsAsync<AdminError>(() => Ops.SpawnOp(Req(2, key == "level" ? ("damage", 2) : ("level", 9), (key, value)), "Enemy_Wolf", host, plain.Run));
        Assert.Empty(host.Orders);
    }

    [Fact]
    public async Task A_server_without_Kiln_Creatures_refuses_the_fields_instead_of_ignoring_them()
    {
        var plain = new Plain();
        var e = await Assert.ThrowsAsync<AdminError>(() => Ops.SpawnOp(Req(2, ("level", 5)), "Enemy_Wolf", null, plain.Run));
        Assert.Contains("Kiln.Creatures", e.Message);
        Assert.Empty(plain.Calls);
    }

    [Fact]
    public async Task A_refusal_of_every_creature_is_the_ops_error_and_a_partial_one_is_counted()
    {
        // every creature refused: the op's error, as Spawn.Group's task fails when none could be spawned
        var none = new CreatureHostFake { Refuse = "the game refused it" };
        var e = await Assert.ThrowsAsync<AdminError>(() => Ops.SpawnOp(Req(2, ("level", 5)), "Enemy_Wolf", none, new Plain().Run));
        Assert.Equal("the game refused it", e.Message);
        // some refused: counted, with the first reason; the loop goes on past a refusal
        var some = new CreatureHostFake { RefuseEvery = 2 };
        var r = await Ops.SpawnOp(Req(4, ("level", 5)), "Enemy_Wolf", some, new Plain().Run);
        Assert.Equal((2, 2, "the game refused it"), (r["spawned"]!.GetValue<int>(), r["failed"]!.GetValue<int>(), r["reason"]!.GetValue<string>()));
        Assert.Equal(2, some.Orders.Count);
    }

    [Fact]
    public void The_real_op_still_makes_the_plain_spawn_with_no_fields_or_the_games_own_values() =>
        GodReleaseTests.RunIsolated(nameof(SpawnStrengthScenarios.Unchanged), typeof(SpawnStrengthScenarios));

    [Fact]
    public void The_real_op_refuses_nonsense_and_a_server_without_Kiln_Creatures_before_anything_spawns() =>
        GodReleaseTests.RunIsolated(nameof(SpawnStrengthScenarios.Refused), typeof(SpawnStrengthScenarios));
}

public static class SpawnStrengthScenarios
{
    private static JsonObject Args(Guid guid, int count, params (string Key, JsonNode? Value)[] more)
    {
        var o = new JsonObject { ["guid"] = guid.ToString(), ["count"] = count, ["x"] = 100, ["y"] = 5, ["z"] = -40, ["spread"] = 6 };
        foreach (var (k, v) in more) o[k] = v;
        return o;
    }

    private static string Error(GodReleaseScenarios.Server s, JsonObject args)
    {
        var r = s.Kap.Call("spawn", args, () => s.K.Step());
        Assert.False(r["ok"]!.GetValue<bool>(), r.ToJsonString());
        return r["error"]!.GetValue<string>();
    }

    public static void Unchanged()
    {
        using var s = new GodReleaseScenarios.Server();
        var guid = s.K.Spawned.AddTemplate("Enemy_Wolf");
        var r = s.Ok("spawn", Args(guid, 2));
        Assert.Equal((2, 0), (r["spawned"]!.GetValue<int>(), r["failed"]!.GetValue<int>()));
        Assert.Equal(2, s.K.Spawned.All.Count);
        Assert.All(s.K.Spawned.All, e => Assert.Equal("admin", e.Tag));
        // 1 is the game's own health and damage: not a strength, so no creature host is needed (this server has none)
        Assert.Equal(1, s.Ok("spawn", Args(guid, 1, ("health", 1), ("damage", 1)))["spawned"]!.GetValue<int>());
        Assert.Equal(3, s.K.Spawned.All.Count);
    }

    public static void Refused()
    {
        using var s = new GodReleaseScenarios.Server();
        var guid = s.K.Spawned.AddTemplate("Enemy_Wolf");
        Assert.Contains("level: a whole number, at least 1", Error(s, Args(guid, 2, ("level", 0))));
        Assert.Contains("health: a factor above 0", Error(s, Args(guid, 2, ("health", -1))));
        Assert.Contains("damage: a factor above 0", Error(s, Args(guid, 2, ("damage", 0))));
        Assert.Contains("level must be a number", Error(s, Args(guid, 2, ("level", "high"))));
        // the harness has no Kiln.Creatures, as a server without it: the fields are refused, not ignored
        Assert.Contains("Kiln.Creatures", Error(s, Args(guid, 2, ("level", 5), ("health", 2))));
        Assert.Empty(s.K.Spawned.All);
    }
}
