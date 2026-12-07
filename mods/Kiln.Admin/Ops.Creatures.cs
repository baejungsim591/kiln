// SPDX-License-Identifier: MIT
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text.Json.Nodes;

namespace Kiln.Admin;

/// <summary>Creature and NPC ops over Kiln.Creatures (docs/kiln/services/creatures.md): status, catalog, nearby
/// creatures, inspect, per-creature values and AI settings, reset, spawn, variants, commands. Changes are layers of
/// Kiln.Admin (ops run inside its tick handler), so they revert when Kiln.Admin unloads. Field names and value parsing
/// follow the `creature` console command.</summary>
internal static partial class Ops
{
    private static readonly string[] CreatureFields =
        ["level", "faction", "scale", "xp", "speed", "damage", "home", "loot-labels", "loot-slots", "loot-off", "feature-on", "feature-off", "arsenal"];

    /// <summary>Registers the creature ops when Kiln.Creatures is on this server (false otherwise).</summary>
    internal static bool RegisterCreaturesSafe(Bridge bridge, Logger log)
    {
        RegisterPlaces(bridge, log);  // plain data: there with or without Kiln.Creatures
        try
        {
            return RegisterCreatures(bridge, log);
        }
        catch (Exception e) when (e is FileNotFoundException or FileLoadException or TypeLoadException or MissingMethodException)
        {
            log.Info($"creature ops off: Kiln.Creatures is not available ({e.GetType().Name})");
            return false;
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool RegisterCreatures(Bridge bridge, Logger log)
    {
        if (!Creatures.Available) return false;
        var host = new GameCreatureHost(log, LabPlayerCharacters(log));
        var budget = new CreatureBudget();
        CreatureHost = host;
        RegisterSpawners(bridge, log, host, budget);
        RegisterRaids(bridge, log, host, budget);
        // after the saved spawners and raids are in: a template a mod registers later must not drop them at load
        CreatureOrders.CheckWhat = GameCreatureHost.CheckWhat;
        CreatureOrders.CheckHealth = GameCreatureHost.CheckHealth;
        _loops = new CreatureLoops(host, budget, log);
        try
        {
            RegisterCreatureStats(bridge);  // creature_stats (Ops.CreatureStats.cs): also kiln.gamedata and Kiln.Settings
        }
        catch (Exception e) when (e is FileNotFoundException or FileLoadException or TypeLoadException or MissingMethodException)
        {
            log.Info($"creature_stats off: {e.GetType().Name}");
        }
        bridge.Register("creature_status", _ => CreatureStatusJson());
        // {filter?, kind?: enemy|wildlife|animal|villager}
        bridge.Register("creature_catalog", req =>
        {
            var filter = Str(req, "filter");
            CreatureKind? kind = Str(req, "kind") is { Length: > 0 } k
                ? Enum.TryParse<CreatureKind>(k, true, out var kk) ? kk : throw new AdminError("kind: enemy, wildlife, animal or villager")
                : null;
            var list = Creatures.Templates.Where(t => (kind is null || t.Kind == kind) &&
                (filter is null || t.Name.Contains(filter, StringComparison.OrdinalIgnoreCase) || t.DisplayName.Contains(filter, StringComparison.OrdinalIgnoreCase)));
            return new JsonArray([.. list.Select(t => (JsonNode)new JsonObject
            {
                // "display" keeps its meaning (the catalog's name or ""): CreatureTemplate.DisplayName is never empty since 0.2.0-dev.31.35
                ["guid"] = t.Id.ToString(), ["name"] = t.Name, ["display"] = t.DisplayNameSource != DisplayNameSource.Derived ? t.DisplayName : "",
                ["kind"] = t.Kind.ToString().ToLowerInvariant(),
                ["faction"] = t.Faction.ToString(), ["level"] = t.Level, ["levelMax"] = t.LevelMax, ["boss"] = t.IsBoss,
                ["arsenal"] = t.Arsenal == Guid.Empty ? null : t.Arsenal.ToString(), ["runtime"] = t.IsRuntime, ["loaded"] = t.IsLoaded,
                ["displayName"] = t.DisplayName,  // since 0.2.0-dev.31.35: never empty
            })]);
        });
        // {x, y, z, radius}
        bridge.Register("creature_near", req =>
        {
            var at = new WorldPosition(Number(req, "x"), Number(req, "y"), Number(req, "z"));
            var r = Number(req, "radius");
            if (r <= 0 || r > 2000) throw new AdminError("radius: 0 to 2000 m");
            return new JsonArray([.. Creatures.Near(at, r).Take(200).Select(e => (JsonNode?)CreatureJson(Creatures.Of(e).Inspect())).Where(n => n is not null)]);
        });
        bridge.Register("creature_inspect", req => CreatureJson(Creatures.Of(new EntityId(Entity(req))).Inspect()) ?? throw new AdminError("not a creature"));
        // {entity, field, value}: the console command's fields, resist:<kind>
        bridge.Register("creature_set", req =>
        {
            var e = new EntityId(Entity(req));
            var cr = Creatures.Of(e);
            if (!cr.Exists) throw new AdminError("not a creature");
            var field = (Str(req, "field") ?? throw new AdminError("field required")).ToLowerInvariant();
            var value = ValueText(req["value"]) ?? throw new AdminError("value required");
            try
            {
                switch (field)
                {
                    case "level": cr.Level = int.Parse(value, CultureInfo.InvariantCulture); break;
                    case "faction": cr.Faction = Enum.TryParse<Faction>(value, true, out var f) ? f : throw new AdminError($"unknown faction '{value}'"); break;
                    case "scale": cr.Scale = F(value); break;
                    case "xp": cr.XpFactor = F(value); break;
                    case "speed": cr.SpeedFactor = F(value); break;
                    case "damage": cr.DamageFactor = F(value); break;
                    case "home": cr.Home = Position(value); break;
                    case "loot-labels": cr.Loot.Labels = Guid.Parse(value); break;
                    case "loot-slots":
                    {
                        var p = value.Split([' ', ',', '-'], StringSplitOptions.RemoveEmptyEntries);
                        cr.Loot.Slots = (int.Parse(p[0], CultureInfo.InvariantCulture), int.Parse(p[^1], CultureInfo.InvariantCulture));
                        break;
                    }
                    case "loot-off": cr.Loot.Disabled = value is "1" or "true" or "on" or "yes"; break;
                    case "feature-on": cr.Features.Enable(EnemyFeatureSet(value)); break;
                    case "feature-off": cr.Features.Disable(EnemyFeatureSet(value)); break;
                    case "arsenal": cr.Arsenal = Guid.Parse(value); break;
                    default:
                        if (field.StartsWith("resist:", StringComparison.Ordinal) && Enum.TryParse<DamageKind>(field[7..], true, out var k))
                        {
                            cr.Resistance[k] = F(value);
                            break;
                        }
                        throw new AdminError($"unknown field '{field}' ({string.Join(", ", CreatureFields)}, resist:<kind>)");
                }
            }
            catch (Exception ex) when (ex is ArgumentException or FormatException or NotSupportedException or KeyNotFoundException or IndexOutOfRangeException or OverflowException)
            {
                throw new AdminError(ex.Message);
            }
            log.Info($"dashboard creature {e}: {field} = {value}");
            return CreatureJson(cr.Inspect());
        });
        // {entity, path, value?}: AI settings by reflection path ("Enemy01BehaviorState.aggroRange"); value sets
        bridge.Register("creature_ai", req =>
        {
            var cr = Creatures.Of(new EntityId(Entity(req)));
            if (!cr.Exists) throw new AdminError("not a creature");
            var path = Str(req, "path") ?? throw new AdminError("path required");
            try
            {
                if (ValueText(req["value"]) is { } v) cr.Ai.Set(path, v);
                var cur = cr.Ai.Get(path, out var isPrivate);
                return new JsonObject { ["path"] = path, ["value"] = cur, ["private"] = isPrivate };
            }
            catch (Exception ex) when (ex is ArgumentException or FormatException or NotSupportedException or KeyNotFoundException or InvalidOperationException)
            {
                throw new AdminError(ex.Message);
            }
        });
        bridge.Register("creature_reset", req =>
        {
            var cr = Creatures.Of(new EntityId(Entity(req)));
            if (!cr.Exists) throw new AdminError("not a creature");
            return new JsonObject { ["reset"] = cr.Reset() };
        });
        // {what: variant id | template name/GUID, x, y, z | place, count?, level? (from 1), health? (> 0), damage? (> 0)};
        // tagged "admin", kept when Kiln.Admin unloads (level, health and damage then go back to the template's; health is
        // a factor on the damage each hit does, GameCreatureHost)
        bridge.RegisterAsync("creature_spawn", async req =>
        {
            var what = Str(req, "what") ?? throw new AdminError("what required (a variant id or template name)");
            var place = CreatureDataFile.OptString(req, "place");
            var at = place is null ? new WorldPosition(Number(req, "x"), Number(req, "y"), Number(req, "z"))
                : Places?.Get(place)?.Position ?? throw new AdminError($"no place named '{place}'");
            var count = CreatureOrders.Count(req);
            var level = CreatureOrders.Level(req);
            var health = CreatureOrders.Health(req);
            var damage = CreatureOrders.Damage(req);
            var order = new CreatureOrder(what, at, level, health, damage, "game", "admin", Transient: false, DespawnOnUnload: false);
            var ids = new JsonArray();
            for (var i = 0; i < count; i++)
            {
                try
                {
                    var e = await host.SpawnCreature(order);
                    ids.Add(e.Id.Value);
                }
                catch (Exception ex) when (ex is ArgumentException or KeyNotFoundException or NotSupportedException or SpawnException or AdminError)
                {
                    throw new AdminError(ex.Message);
                }
            }
            var extra = level is null && health is null && damage is null ? "" : $" (level {level?.ToString() ?? "-"}, health x{health ?? 1:0.##}, damage x{damage ?? 1:0.##})";
            log.Info($"dashboard spawned {count} x {what} at {(place is null ? at.ToString() : "place '" + place + "'")}{extra}");
            return new JsonObject { ["what"] = what, ["entities"] = ids, ["level"] = level, ["health"] = health, ["damage"] = damage };
        });
        bridge.Register("creature_variants", _ => new JsonObject
        {
            ["variants"] = new JsonArray([.. CreatureVariants.All.Select(v => (JsonNode)new JsonObject
            {
                ["id"] = v.Id, ["base"] = v.Base, ["name"] = v.Name, ["level"] = v.Level, ["faction"] = v.Faction?.ToString(),
                ["scale"] = v.Scale, ["xp"] = v.XpFactor, ["speed"] = v.SpeedFactor, ["damage"] = v.DamageFactor,
                ["resistances"] = new JsonObject(v.Resistances.Select(kv => new KeyValuePair<string, JsonNode?>(kv.Key.ToString(), kv.Value))),
                ["lootLabels"] = v.LootLabels?.ToString(), ["lootDisabled"] = v.LootDisabled,
                ["enable"] = v.EnableFeatures.ToString(), ["disable"] = v.DisableFeatures.ToString(),
                ["ai"] = new JsonObject(v.Ai.Select(kv => new KeyValuePair<string, JsonNode?>(kv.Key, kv.Value))), ["persist"] = v.Persist,
            })]),
            ["spawnRules"] = new JsonArray([.. CreatureVariants.SpawnRules.Select(r => (JsonNode)new JsonObject
            {
                ["template"] = r.Template, ["variant"] = r.Variant, ["chance"] = r.Chance, ["nightOnly"] = r.NightOnly, ["dayOnly"] = r.DayOnly,
            })]),
        });
        // {entity, action: attack|guard|stopguard|stay|heal|moveto, target?, x?, y?, z?}
        bridge.Register("creature_command", req =>
        {
            var e = new EntityId(Entity(req));
            if (!Creatures.Of(e).Exists) throw new AdminError("not a creature");
            var cmd = Creatures.Of(e).Command;
            var action = Str(req, "action") ?? throw new AdminError("action required");
            EntityId Target() => new(Entity(req, "target"));
            try
            {
                switch (action)
                {
                    case "attack": cmd.Attack(Target()); break;
                    case "guard": cmd.Guard(Target()); break;
                    case "stopguard": cmd.StopGuarding(Target()); break;
                    case "stay": cmd.Stay(); break;
                    case "heal": cmd.Heal(); break;
                    case "moveto": cmd.MoveTo(new WorldPosition(Number(req, "x"), Number(req, "y"), Number(req, "z"))); break;
                    default: throw new AdminError("action: attack, guard, stopguard, stay, heal or moveto");
                }
            }
            catch (Exception ex) when (ex is ArgumentException or NotSupportedException or KeyNotFoundException)
            {
                throw new AdminError(ex.Message);
            }
            log.Info($"dashboard creature {e}: {action}");
            return new JsonObject { ["entity"] = e.Value, ["action"] = action, ["sent"] = true };
        });
        return true;
    }

    private static JsonObject? CreatureStatusJson()
    {
        if (Creatures.Status is not { } s) return null;
        return new JsonObject
        {
            ["slots"] = s.Slots, ["aiHooks"] = s.AiHooks, ["readyBit"] = s.ReadyBit, ["arsenals"] = s.Arsenals, ["reflection"] = s.Reflection,
            ["commands"] = s.Commands, ["marks"] = s.Marks, ["labReady"] = s.LabReady, ["catalog"] = s.Catalog, ["catalogLoaded"] = s.CatalogLoaded,
            ["engineCreaturesMissing"] = s.EngineCreaturesMissing, ["arsenalCount"] = s.ArsenalCount, ["entities"] = s.Entities,
            ["layers"] = s.Layers, ["privateCopies"] = s.PrivateCopies, ["pendingFree"] = s.PendingFree, ["stateChanges"] = s.StateChanges,
            ["eventsDelivered"] = s.EventsDelivered, ["eventsDropped"] = s.EventsDropped, ["commandsSent"] = s.CommandsSent,
            ["marksWritten"] = s.MarksWritten, ["copyReads"] = s.CopyReads,
        };
    }

    private static JsonObject? CreatureJson(CreatureInfo? i) => i is null ? null : new JsonObject
    {
        ["entity"] = i.Entity.Value, ["template"] = i.Template.ToString(), ["templateName"] = i.TemplateName,
        ["displayName"] = i.DisplayName,  // since 0.2.0-dev.31.35
        ["kind"] = i.Kind.ToString().ToLowerInvariant(), ["hasAi"] = i.HasAi, ["state"] = i.State.ToString(),
        ["awarenessState"] = i.AwarenessState, ["awareness"] = Math.Round(i.Awareness, 3), ["faction"] = i.Faction.ToString(),
        ["level"] = i.Level, ["levelMax"] = i.LevelMax, ["health"] = i.Health, ["healthMax"] = i.HealthMax,
        ["scale"] = Math.Round(i.Scale, 3), ["xp"] = Math.Round(i.XpFactor, 3), ["speed"] = Math.Round(i.SpeedFactor, 3),
        ["damage"] = Math.Round(i.DamageMultiplier, 3),
        ["features"] = new JsonObject
        {
            ["template"] = i.TemplateFeatures.ToString(), ["enabled"] = i.EnabledFeatures.ToString(), ["disabled"] = i.DisabledFeatures.ToString(),
        },
        ["target"] = i.Target.IsNone ? null : i.Target.Value, ["guard"] = i.Guard.IsNone ? null : i.Guard.Value, ["home"] = Pos(i.Home),
        ["loot"] = new JsonObject
        {
            ["labels"] = i.LootLabels == Guid.Empty ? null : i.LootLabels.ToString(), ["min"] = i.LootSlotsMin, ["max"] = i.LootSlotsMax,
            ["disabled"] = i.LootDisabled,
        },
        ["dead"] = i.Dead, ["ready"] = i.Ready, ["forcedReady"] = i.ForcedReady, ["layers"] = i.Layers, ["privateCopies"] = i.PrivateCopies,
    };

    private static string? Str(JsonObject req, string key) => req[key] is JsonValue v && v.TryGetValue<string>(out var s) ? s : null;

    /// <summary>A JSON value as the console command's text: numbers invariant, booleans true/false, {x,y,z} and [a,b]
    /// as space-separated numbers.</summary>
    private static string? ValueText(JsonNode? n) => n switch
    {
        null => null,
        JsonValue v when v.TryGetValue<string>(out var s) => s.Trim(),
        JsonValue v when v.TryGetValue<bool>(out var b) => b ? "true" : "false",
        JsonValue v when v.TryGetValue<double>(out var d) => d.ToString("R", CultureInfo.InvariantCulture),
        JsonObject o when o["x"] is not null => string.Join(' ', new[] { "x", "y", "z" }.Select(k => o[k]?.GetValue<double>().ToString("R", CultureInfo.InvariantCulture) ?? "0")),
        JsonArray a => string.Join(' ', a.Select(x => x is JsonValue xv && xv.TryGetValue<double>(out var d) ? d.ToString("R", CultureInfo.InvariantCulture) : x?.ToString())),
        _ => n.ToJsonString(),
    };

    private static float F(string s) => float.Parse(s, CultureInfo.InvariantCulture);

    private static WorldPosition Position(string s)
    {
        var p = s.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (p.Length != 3) throw new AdminError("home: {x, y, z} or \"x y z\"");
        return new WorldPosition(double.Parse(p[0], CultureInfo.InvariantCulture), double.Parse(p[1], CultureInfo.InvariantCulture),
            double.Parse(p[2], CultureInfo.InvariantCulture));
    }

    private static EnemyFeatures EnemyFeatureSet(string s)
    {
        EnemyFeatures r = 0;
        foreach (var n in s.Split([' ', ',', '|'], StringSplitOptions.RemoveEmptyEntries))
            r |= Enum.TryParse<EnemyFeatures>(n, true, out var f) ? f : throw new AdminError($"unknown feature '{n}'");
        if (r == 0) throw new AdminError("give feature names (Move, Combat, Patrol, ...)");
        return r;
    }
}

/// <summary>Health factors: a creature with health ×h takes 1/h of the damage of every hit, so it lasts h times as
/// long. A creature's maximum health is derived (level, players) and not writable, and its damage susceptibilities are
/// not proven to reach every hit (Kiln.Combat's hits ignore them, weak spots are parts with their own), so the factor
/// applies where every hit's final damage is: Kiln.Combat's <see cref="EntityHurtEvent"/> (after the engine's armour,
/// susceptibilities, block and crit). The fraction a hit leaves (5 damage at ×2 is 2.5) carries over to the next hit
/// on the same creature, so the total is exact. Pure bookkeeping; <see cref="GameCreatureHost"/> holds the
/// subscription.</summary>
internal sealed class HealthFactors
{
    // No count limit of Kiln's (since 0.2.0-dev.32.17; it was 1024): past what kiln.combat's hold filter takes (4096
    // entities) Kiln.Combat holds every hit for the handlers instead, which is slower, not wrong (Combat.cs).

    private sealed class Entry(EntityRef creature, double factor)
    {
        public readonly EntityRef Creature = creature;
        public readonly double Factor = factor;
        public double Carry;
    }

    private readonly Dictionary<EntityId, Entry> _by = [];

    public int Count => _by.Count;
    public IReadOnlyCollection<EntityId> Entities => _by.Keys;

    /// <summary>Gives <paramref name="creature"/> health ×<paramref name="factor"/> (a factor of 1 removes it).</summary>
    public void Add(EntityRef creature, double factor)
    {
        if (creature.IsNone || !double.IsFinite(factor) || factor <= 0) throw new ArgumentOutOfRangeException(nameof(factor));
        if (factor == 1)
        {
            Remove(creature.Id);
            return;
        }
        _by[creature.Id] = new Entry(creature, factor);
    }

    public bool Remove(EntityId creature) => _by.Remove(creature);

    public double? FactorOf(EntityId creature) => _by.TryGetValue(creature, out var e) ? e.Factor : null;

    public EntityRef? RefOf(EntityId creature) => _by.TryGetValue(creature, out var e) ? e.Creature : null;

    /// <summary>The damage a hit of <paramref name="amount"/> does to <paramref name="target"/>; null when it has no
    /// factor.</summary>
    public int? Scale(EntityId target, int amount)
    {
        if (!_by.TryGetValue(target, out var e)) return null;
        var exact = Math.Max(0, amount) / e.Factor + e.Carry;
        var n = exact >= int.MaxValue ? int.MaxValue : (int)Math.Floor(exact);
        e.Carry = exact - n;
        return n;
    }

    /// <summary>Forgets the creatures <paramref name="alive"/> says are gone; how many.</summary>
    public int Prune(Func<EntityRef, bool> alive)
    {
        var gone = _by.Where(kv => !alive(kv.Value.Creature)).Select(kv => kv.Key).ToList();
        foreach (var id in gone) _by.Remove(id);
        return gone.Count;
    }

    public void Clear() => _by.Clear();
}

/// <summary>The spawner and raid loops on a server: Kiln.Creatures, Kiln.Spawn, Kiln.Players, Kiln.Chat, Kiln.Combat.
/// <para>Level, damage and loot go into a private variant per distinct (what, level, damage, loot) that Kiln.Admin
/// registers (removed when it unloads). Health, which is derived and not writable, is a factor on the damage each hit
/// does (<see cref="HealthFactors"/>), through one <see cref="EntityHurtEvent"/> handler whose entity filter names the
/// creatures that have one: kiln.combat holds only their hits (and their own attacks) for that one step, the rest of
/// the world's hits are untouched. The handler is Kiln.Admin's, so the factors end when it unloads.</para></summary>
internal sealed class GameCreatureHost(Logger log, bool labPlayerCharacters) : ICreatureHost
{
    [Obsolete("Former Kiln-side limit, no longer enforced.")]
    public const int PrivateVariantsMax = 256;
    private readonly Dictionary<string, string> _variants = new(StringComparer.OrdinalIgnoreCase);
    private readonly Random _rng = new();
    private readonly HealthFactors _health = new();
    private EventSubscription? _hurt;
    private bool _healthDirty, _healthWarned;
    private Guid? _playerTemplate;

    /// <summary>Health factors work here: kiln.combat sees the engine's hits.</summary>
    public static bool HealthAvailable => Combat.HitsAvailable;

    /// <summary>On a server: refuses a health factor when <see cref="HealthAvailable"/> is false (null = fine).</summary>
    public static string? CheckHealth() =>
        HealthAvailable ? null : "health needs Kiln.Combat's hits, which this server does not have (level and damage work)";

    public long NowMs => Environment.TickCount64;
    public long UnixMs => DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

    /// <summary>A <c>what</c> the ops accept: a variant, or a template the server knows (anything while its template
    /// list is not read yet).</summary>
    public static string? CheckWhat(string what)
    {
        if (CreatureVariants.Get(what) is not null || Spawn.Lookup(what) is not null) return null;
        return Spawn.Templates.Count == 0 ? null : $"no creature variant or template '{what}'";
    }

    public IReadOnlyList<PlayerSpot> Activators()
    {
        var list = new List<PlayerSpot>();
        if (Players.Available)
            foreach (var p in Players.All)
                if (p.InGame && p.Position is { } pos) list.Add(new PlayerSpot(p.Entity, pos));
        if (labPlayerCharacters && Spawn.Available)
        {
            // the lab switch: spawned player characters (no connection) count as players
            _playerTemplate ??= Spawn.Lookup("1_Player")?.Id ?? Guid.Empty;
            if (_playerTemplate != Guid.Empty)
                foreach (var e in Spawn.Find(_playerTemplate.Value, max: 64))
                    if (list.All(a => a.Entity != e) && Spawn.Inspect(e) is { } info) list.Add(new PlayerSpot(e, info.Position));
        }
        return list;
    }

    public async Task<EntityRef> SpawnCreature(CreatureOrder order)
    {
        var id = VariantFor(order) ?? order.What;
        var e = await Creatures.Spawn(id, order.At, (float)(_rng.NextDouble() * 360), new CreatureSpawnOptions
        {
            Tag = order.Tag, Flags = order.Transient ? SpawnFlags.Transient : SpawnFlags.None, DespawnOnUnload = order.DespawnOnUnload,
        });
        var r = RefOf(e);
        if (order.Health is { } h) TrackHealth(r, h);
        return r;
    }

    private static EntityRef RefOf(EntityId e)
    {
        try
        {
            var r = EntityRef.Of(e);
            return r.IsNone ? new EntityRef(e, 0) : r;
        }
        catch (KilnUnavailableException)
        {
            return new EntityRef(e, 0);  // no serials on this build: the id alone
        }
    }

    private void TrackHealth(EntityRef creature, double factor)
    {
        if (HealthAvailable)
        {
            _health.Add(creature, factor);
            Resubscribe();  // now, so the creature's first hit is already held for the handler
            return;
        }
        if (!_healthWarned) log.Warn("kiln-admin: a health factor could not be applied (kiln.combat does not see hits on this server); such creatures keep the game's health");
        _healthWarned = true;
    }

    /// <summary>One handler with a filter of exactly the creatures that have a factor (a filter is fixed when made, so a
    /// change of the set subscribes anew; the old one goes after the new one is in, so no hit slips through between).</summary>
    private void Resubscribe()
    {
        _healthDirty = false;
        var old = _hurt;
        _hurt = null;
        try
        {
            if (_health.Count > 0)
                _hurt = Events.On<EntityHurtEvent>(OnHurt, EventFilter.ForEntities(_health.Entities), EventPriority.Low);
        }
        catch (Exception ex) when (ex is KilnUnavailableException or ArgumentException or InvalidOperationException)
        {
            if (!_healthWarned) log.Warn($"kiln-admin: health factors are off ({ex.Message}); creatures keep the game's health");
            _healthWarned = true;
            _health.Clear();
        }
        old?.Dispose();
    }

    private void OnHurt(EntityHurtEvent e)
    {
        if (_health.RefOf(e.Target) is not { } creature) return;
        if (!SafeIsAlive(creature))
        {
            _health.Remove(e.Target);  // the id is another entity's now
            _healthDirty = true;
            return;
        }
        // Combat.Kill (Kiln.Admin's kill op, other mods' kills) is a Kiln hit of exactly the target's health: it stays a
        // kill (a smaller amount would turn it into plain damage)
        if (e.Origin == CombatOrigin.Kiln && e.Lethal && e.Amount == e.HealthBefore) return;
        if (_health.Scale(e.Target, e.Amount) is { } n) e.Amount = n;
    }

    private static bool SafeIsAlive(EntityRef r)
    {
        try
        {
            return r.IsAlive;
        }
        catch (Exception ex) when (ex is KilnUnavailableException or InvalidOperationException)
        {
            return Spawn.Exists(r.Id);
        }
    }

    /// <summary>Once a loop pass: forgets the factors of creatures that are gone and narrows the handler's filter.</summary>
    public void Pass()
    {
        if (_health.Prune(SafeIsAlive) > 0) _healthDirty = true;
        if (_healthDirty) Resubscribe();
    }

    /// <summary>Kiln.Admin unloads: the handler goes (it would with the mod, too) and with it every factor.</summary>
    public void Release()
    {
        _health.Clear();
        _hurt?.Dispose();
        _hurt = null;
    }

    /// <summary>The private variant for an order's level, damage and loot (null when the order needs none).</summary>
    private string? VariantFor(CreatureOrder o)
    {
        if (o.Level is null && o.Damage is null && o.Loot == "game") return null;
        var key = $"{o.What}|{o.Level}|{o.Damage:R}|{o.Loot}";
        if (_variants.TryGetValue(key, out var id)) return id;
        id = "kiln-admin-" + Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(key.ToLowerInvariant())))[..12];
        var lootOff = o.Loot == "none" ? true : (bool?)null;
        Guid? labels = Guid.TryParse(o.Loot, out var g) ? g : null;
        var b = CreatureVariants.Get(o.What);
        var v = b is null
            ? new CreatureVariant
            {
                Id = id, Base = o.What, Name = o.What, Level = o.Level, DamageFactor = (float?)o.Damage, LootDisabled = lootOff, LootLabels = labels,
            }
            : new CreatureVariant
            {
                Id = id, Base = b.Base, Name = b.Name ?? b.Id, Level = o.Level ?? b.Level, Faction = b.Faction, Scale = b.Scale, XpFactor = b.XpFactor,
                SpeedFactor = b.SpeedFactor, DamageFactor = o.Damage is { } d ? (float)(d * (b.DamageFactor ?? 1)) : b.DamageFactor,
                Resistances = new(b.Resistances), LootLabels = labels ?? b.LootLabels, LootSlots = b.LootSlots,
                LootDisabled = lootOff ?? (labels is null ? b.LootDisabled : false), EnableFeatures = b.EnableFeatures,
                DisableFeatures = b.DisableFeatures, Ai = new(b.Ai, StringComparer.OrdinalIgnoreCase),
            };
        CreatureVariants.Register(v);  // Kiln.Admin's: removed when it unloads
        _variants[key] = id;
        return id;
    }

    public bool Alive(EntityRef creature)
    {
        try
        {
            if (!creature.IsAlive) return false;
        }
        catch (KilnUnavailableException)
        {
            if (!Spawn.Exists(creature.Id)) return false;
        }
        return Creatures.Of(creature.Id).Inspect() is { Dead: false };
    }

    public void Destroy(EntityRef creature)
    {
        if (_health.Remove(creature.Id)) _healthDirty = true;
        try
        {
            Spawn.DestroyIfAlive(creature);
        }
        catch (KilnUnavailableException)
        {
            if (!creature.HasSerial) Spawn.Destroy(creature.Id);
        }
    }

    public void Attack(EntityRef creature, EntityId target) => Creatures.Of(creature.Id).Command.Attack(target);

    public void Broadcast(string text)
    {
        if (Chat.Available) Chat.Broadcast(text);
    }
}

/// <summary>The spawners' and raids' one pass a second, and their topics.</summary>
internal sealed class CreatureLoops(ICreatureHost host, CreatureBudget budget, Logger log)
{
    public const long PassMs = 1000;
    private long _last = long.MinValue;
    private long _lastError;
    private string? _spawnersPushed, _raidsPushed;

    public void Step()
    {
        var now = host.NowMs;
        if (_last != long.MinValue && now - _last < PassMs) return;
        _last = now;
        try
        {
            budget.NewPass();
            var acts = host.Activators();
            Ops.Spawners?.Engine.Step(acts);
            Ops.Raids?.Engine.Step(acts);
            host.Pass();
            Push();
        }
        catch (Exception e)
        {
            if (now - _lastError > 60_000) log.Error(e, "kiln-admin: spawner and raid pass");
            _lastError = now;
        }
    }

    /// <summary>The topics' data when it changed (the time stamp aside), to their subscribers.</summary>
    private void Push()
    {
        if (Ops.Tcp is not { } tcp) return;
        if (Ops.Spawners is { } sp && tcp.Wants("spawners")) Offer(tcp, "spawners", sp.StatusJson(host.UnixMs), ref _spawnersPushed);
        else _spawnersPushed = null;
        if (Ops.Raids is { } rd && tcp.Wants("raids")) Offer(tcp, "raids", rd.StatusJson(host.UnixMs), ref _raidsPushed);
        else _raidsPushed = null;
    }

    private static void Offer(TcpAdmin tcp, string topic, JsonObject data, ref string? last)
    {
        var at = data["at"];
        data.Remove("at");
        var body = data.ToJsonString();
        if (body == last) return;
        last = body;
        data["at"] = at;
        tcp.PushTopic(topic, data.ToJsonString());
    }

    public void Stop()
    {
        Ops.Spawners?.Engine.Stop();
        Ops.Raids?.Engine.StopAll();
        host.Release();
    }
}

internal static partial class Ops
{
    private static CreatureLoops? _loops;

    /// <summary>Tick thread, every step (AdminMod.OnPre): the spawner and raid pass, about once a second.</summary>
    internal static void CreaturesStep() => _loops?.Step();

    /// <summary>Kiln.Admin unloads: the spawners' and raids' creatures go now (Kiln.Creatures would take them too).</summary>
    internal static void CreaturesUnload()
    {
        _loops?.Stop();
        _loops = null;
        CreatureHost = null;
    }

    /// <summary>What makes a creature with a level, health and damage: the spawners', the raids' and <c>creature_spawn</c>'s host,
    /// which the Spawn page's <c>spawn</c> op uses when it is given any of the three. Null where Kiln.Creatures is not
    /// available (and in the tests that do not set one).</summary>
    internal static ICreatureHost? CreatureHost { get; set; }

    /// <summary>The lab switch <c>kiln/data/kiln-admin/config.json</c> <c>"creatures": {"labPlayerCharacters": true}</c>:
    /// spawned player characters wake spawners and raids as players do (lab servers have no players). Off by default.
    /// Only the file sets it (no op writes config.json), read once at load; on, it is logged as a warning.</summary>
    private static bool LabPlayerCharacters(Logger log)
    {
        try
        {
            var path = Path.Combine(DataDirectory, "config.json");
            if (!File.Exists(path)) return false;
            var on = JsonNode.Parse(File.ReadAllText(path), documentOptions: new System.Text.Json.JsonDocumentOptions
            {
                CommentHandling = System.Text.Json.JsonCommentHandling.Skip, AllowTrailingCommas = true,
            })?["creatures"]?["labPlayerCharacters"] is JsonValue v && v.TryGetValue<bool>(out var b) && b;
            // a warning, so it stands out in a real server's log: it is for lab servers (no players) only
            if (on) log.Warn($"kiln-admin: LAB SWITCH ON ({path} creatures.labPlayerCharacters): spawned player characters count as players for spawners and raids; for lab servers only");
            return on;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidOperationException)
        {
            return false;
        }
    }
}
