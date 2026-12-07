// SPDX-License-Identifier: MIT
// A game for the spawner and raid rules: a clock the test moves, players it places, creatures that live until the
// test kills them, and a record of what was spawned, destroyed, sent to attack and broadcast.
namespace Kiln.Admin.Tests;

internal sealed class CreatureHostFake : ICreatureHost
{
    public long Now = 1_000_000;
    public long NowMs => Now;
    public long UnixMs => 1_700_000_000_000 + Now;
    public readonly List<PlayerSpot> Players = [];
    public readonly List<CreatureOrder> Orders = [];
    public readonly HashSet<EntityRef> Living = [];
    public readonly List<EntityRef> Destroyed = [];
    public readonly List<(EntityRef Creature, EntityId Target)> Attacks = [];
    public readonly List<string> Said = [];
    /// <summary>Set: every spawn is refused with this reason.</summary>
    public string? Refuse;
    /// <summary>Above 0: every this-many-th spawn is refused with <see cref="RefuseReason"/>.</summary>
    public int RefuseEvery;
    public string RefuseReason = "the game refused it";
    private int _asked;
    /// <summary>Spawns that do not complete until the test completes them.</summary>
    public bool Hold;
    public readonly List<TaskCompletionSource<EntityRef>> Held = [];
    private uint _next = 5000;

    public IReadOnlyList<PlayerSpot> Activators() => [.. Players];

    public Task<EntityRef> SpawnCreature(CreatureOrder order)
    {
        if (Refuse is { } why) throw new InvalidOperationException(why);
        if (RefuseEvery > 0 && ++_asked % RefuseEvery == 0) throw new InvalidOperationException(RefuseReason);
        Orders.Add(order);
        var e = new EntityRef(new EntityId(++_next), 77);
        if (Hold)
        {
            var tcs = new TaskCompletionSource<EntityRef>();
            Held.Add(tcs);
            Living.Add(e);
            return tcs.Task.ContinueWith(_ => e, TaskContinuationOptions.ExecuteSynchronously);
        }
        Living.Add(e);
        return Task.FromResult(e);
    }

    public bool Alive(EntityRef creature) => Living.Contains(creature);

    public void Destroy(EntityRef creature)
    {
        if (Living.Remove(creature)) Destroyed.Add(creature);
    }

    public void Attack(EntityRef creature, EntityId target) => Attacks.Add((creature, target));

    public void Broadcast(string text) => Said.Add(text);

    public void Kill(EntityRef e) => Living.Remove(e);

    public void At(double x, double y, double z, uint entity = 1)
    {
        Players.Clear();
        Players.Add(new PlayerSpot(new EntityId(entity), new WorldPosition(x, y, z)));
    }

    public void Nobody() => Players.Clear();

    public void Wait(double seconds) => Now += (long)(seconds * 1000);
}
