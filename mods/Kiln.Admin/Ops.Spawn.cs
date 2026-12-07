// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;

namespace Kiln.Admin;

internal static partial class Ops
{
    private const string AdminTag = "admin";
    private static readonly Dictionary<Guid, (string Name, int Seen)> SeenEnemies = [];

    static partial void TemplateOf(EntityId entity, JsonObject enemy)
    {
        if (!Spawn.Available || Spawn.Inspect(entity) is not { Template: { } guid } info) return;
        enemy["guid"] = guid.ToString();
        enemy["name"] = Spawn.Template(guid)?.ToString() ?? info.TemplateName;
    }

    // Enemies seen in the world, grouped by template, so the dashboard can offer them for spawning (as the Lua mod).
    private static partial JsonArray EnemyCatalog(IReadOnlyList<EntityId> enemies)
    {
        if (!Spawn.Available) return [];
        foreach (var e in enemies)
        {
            if (Spawn.Inspect(e) is not { Template: { } guid } info) continue;
            var name = Spawn.Template(guid)?.ToString() ?? info.TemplateName ?? guid.ToString();
            SeenEnemies[guid] = (name, SeenEnemies.TryGetValue(guid, out var s) ? s.Seen + 1 : 1);
        }
        return new JsonArray([.. SeenEnemies.Select(kv => (JsonNode)new JsonObject
        {
            ["guid"] = kv.Key.ToString(), ["name"] = kv.Value.Name, ["seen"] = kv.Value.Seen,
        })]);
    }

    static partial void RegisterSpawn(Bridge bridge, Logger log)
    {
        if (!Spawn.Available) return;
        // Lua contract: {guid, count, x, y, z, spread?} -> {spawned, failed, reason}
        // Since the release after 0.2.0-dev.32.27: level? (a whole number from 1), health? (above 0), damage? (above 0), as creature_spawn takes
        // them (see SpawnOp)
        bridge.RegisterAsync("spawn", async req =>
        {
            if (!Spawn.WorldRunning) throw new AdminError("The world is still loading; try again in a few seconds.");
            var guidText = req["guid"]?.GetValue<string>() ?? throw new AdminError("guid must be a template GUID");
            if (!Guid.TryParse(guidText, out var guid) || Spawn.Template(guid) is not { } template)
                throw new AdminError("guid must be a template GUID");
            return await SpawnOp(req, template.Name, CreatureHost, async (at, count, spread) =>
                (await Spawn.Group(template.Name, at, count, spread, new SpawnOptions { Tag = AdminTag })).Count);
        });
        // Lua contract: {} -> {removed, failed}
        bridge.Register("despawn_spawned", _ =>
        {
            var r = Spawn.CleanupTracked(AdminTag);
            return new JsonObject { ["removed"] = r.Destroyed, ["failed"] = 0, ["missing"] = r.Missing };
        });
        // Kiln: drop an item into the world {item, amount, x, y, z}
        bridge.RegisterAsync("spawn_item", async req =>
        {
            var e = await Spawn.Item((uint)Number(req, "item"), (int)Number(req, "amount"),
                new WorldPosition(Number(req, "x"), Number(req, "y"), Number(req, "z")), 0, new SpawnOptions { Tag = AdminTag });
            return new JsonObject { ["entity"] = e.Value };
        });
    }

    /// <summary>The <c>spawn</c> op once its template is known. Without <c>level</c>, <c>health</c> and <c>damage</c> (or with 1,
    /// the game's own, for health and damage) it is the plain spawn, <paramref name="plain"/> (at, count, spread: how many it
    /// made); given any, the creatures are made as Raids make theirs, through <paramref name="host"/> (null where Kiln.Creatures
    /// is not available: refused, rather than spawning creatures that ignore the fields). The values are checked first, as
    /// <c>creature_spawn</c>'s are, so one that means nothing spawns nothing. The answer is <c>{spawned, failed, reason, level,
    /// health, damage}</c>, the last three what was applied (null: the game's own): a Kiln.Admin from before them ignores the
    /// fields and does not answer them, which is how the Spawn page tells that this server could not do what it was asked.</summary>
    internal static async Task<JsonObject> SpawnOp(JsonObject req, string what, ICreatureHost? host, Func<WorldPosition, int, double, Task<int>> plain)
    {
        var count = CreatureOrders.Count(req);
        var at = new WorldPosition(Number(req, "x"), Number(req, "y"), Number(req, "z"));
        var spread = req["spread"] is null ? 4 : Number(req, "spread");
        var level = CreatureOrders.Level(req);
        var health = CreatureOrders.Health(req);
        var damage = CreatureOrders.Damage(req);
        if (level is null && health is null && damage is null)
        {
            var spawned = await plain(at, count, spread);
            return new JsonObject
            {
                ["spawned"] = spawned, ["failed"] = count - spawned, ["reason"] = null, ["level"] = null, ["health"] = null, ["damage"] = null,
            };
        }
        if (host is null) throw new AdminError("level, health and damage need Kiln.Creatures, which this server does not have");
        return await StrongSpawn(host, what, at, count, spread, level, health, damage);
    }

    /// <summary>The <c>spawn</c> op with a level, health or damage: <paramref name="count"/> creatures on the circle of radius
    /// <paramref name="spread"/> around <paramref name="center"/> (as <c>Spawn.Group</c> places them), each made through the
    /// creature host as a Raids line's and <c>creature_spawn</c>'s are (level and damage in a private variant, health as a
    /// factor on each hit), tagged <see cref="AdminTag"/> so <c>despawn_spawned</c> takes them away too. Like
    /// <c>Spawn.Group</c> it fails only when none could be made; the creatures that were are counted, with the first reason
    /// for the rest.</summary>
    internal static async Task<JsonObject> StrongSpawn(ICreatureHost host, string what, WorldPosition center, int count, double spread,
        int? level, double? health, double? damage)
    {
        var spawned = 0;
        string? why = null;
        for (var i = 0; i < count; i++)
        {
            var a = i * (2 * Math.PI) / count;
            var r = count > 1 ? spread : 0;
            var at = new WorldPosition(center.X + Math.Cos(a) * r, center.Y, center.Z + Math.Sin(a) * r);
            try
            {
                await host.SpawnCreature(new CreatureOrder(what, at, level, health, damage, "game", AdminTag, Transient: false, DespawnOnUnload: false));
                spawned++;
            }
            catch (Exception e) when (e is not OperationCanceledException)
            {
                why ??= e.Message;
            }
        }
        if (spawned == 0 && why is not null) throw new AdminError(why);
        return new JsonObject
        {
            ["spawned"] = spawned, ["failed"] = count - spawned, ["reason"] = why, ["level"] = level, ["health"] = health, ["damage"] = damage,
        };
    }

    static partial void StateSpawn(JsonObject state)
    {
        if (Spawn.Available) state["spawned"] = Spawn.Tracked.Count(t => t.Tag == AdminTag && t.IsLive);
    }
}
