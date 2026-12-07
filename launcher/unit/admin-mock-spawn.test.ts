import { expect, test } from "bun:test";
import fixture from "../src/admin/mock/fixtures/synthetic.json";
import { MockWorld, OpError, type Fixture } from "../src/admin/mock/world";

const req = { guid: fixture.creatures[0].guid, what: fixture.creatures[0].template, x: 0, y: 0, z: 0 };
const max = 2 ** 31 - 1;

test("the summary spawn op can count, kill and clear a whole Int32 batch", () => {
  const w = new MockWorld(fixture as unknown as Fixture);
  expect(w.op_spawn({ ...req, count: 21 }).spawned).toBe(21);
  const item = w.op_spawn_item().entity;
  expect(w.op_spawn({ ...req, count: max }).spawned).toBe(max);
  expect(w.state().spawned).toBe(max + 21);
  expect(() => w.op_kill({ entity: item })).toThrow(OpError);
  const middle = item + 100;
  expect(w.op_health({ entity: middle }).dead).toBe(false);
  expect(w.op_kill({ entity: middle }).killed).toBe(true);
  expect(() => w.op_kill({ entity: middle })).toThrow(OpError);
  expect(w.op_despawn_spawned().removed).toBe(max + 20);
  expect(w.state().spawned).toBe(0);
});

for (const op of ["spawn", "creature_spawn"]) {
  test(`${op} rejects fractional counts and accepts null as one`, () => {
    const w = new MockWorld(fixture as unknown as Fixture);
    expect(() => w.run(op, { ...req, count: 1.5 })).toThrow(OpError);
    expect(w.run(op, { ...req, count: null })).toMatchObject(op === "spawn" ? { spawned: 1 } : { entities: [w.nextEntity - 1] });
  });
}

test("a creature ID reply that cannot fit the fixture's KAP frame does not populate the world", () => {
  const fx = { ...fixture, limits: { ...fixture.limits, maxFrame: 512 } };
  const w = new MockWorld(fx as unknown as Fixture);
  expect(() => w.run("creature_spawn", { ...req, count: 100 })).toThrow(/frame/);
  expect(w.run("creature_status", {})).toMatchObject({ entities: 0 });
});

test("creature batches have distinct IDs, editable homes and independent reset state", () => {
  const w = new MockWorld(fixture as unknown as Fixture);
  const { entities: ids } = w.run("creature_spawn", { ...req, count: 51 }) as { entities: number[] };
  expect(ids.length).toBe(51);
  const item = w.op_spawn_item().entity;
  w.op_spawn({ ...req, count: 3 });
  const next = w.run("creature_spawn", { ...req, count: 1 }) as { entities: number[] };
  expect([item, next.entities[0]]).toEqual([ids[50] + 1, item + 4]);
  const loc = { x: 100, y: 0, z: 0 };
  const near = () => (w.run("creature_near", { ...loc, radius: 0 }) as { entity: number }[]).map((m) => m.entity);
  expect(near()).toEqual([ids[50]]);
  w.run("creature_set", { entity: ids[0], field: "home", value: loc });
  expect(near()).toEqual([ids[0], ids[50]]);
  w.run("creature_reset", { entity: ids[0] });
  expect(near()).toEqual([ids[50]]);
  expect(w.run("creature_status", {})).toMatchObject({ entities: 52, layers: 0 });
});

test("the summary spawn op takes level, health and damage as Kiln.Admin does and answers what it applied", () => {
  const w = new MockWorld(fixture as unknown as Fixture);
  expect(w.op_spawn({ ...req, count: 2, level: 12, health: 2.5, damage: 0.5 })).toEqual({ spawned: 2, failed: 0, reason: null, level: 12, health: 2.5, damage: 0.5 });
  // 1 is the game's own, as an empty box: answered empty; and without them the answer has them empty (the key says the server knows them)
  expect(w.op_spawn({ ...req, health: 1, damage: null })).toMatchObject({ spawned: 1, level: null, health: null, damage: null });
  expect(w.op_spawn(req)).toMatchObject({ level: null, health: null, damage: null });
  for (const bad of [{ level: 0 }, { level: 1.5 }, { level: -2 }, { health: 0 }, { health: -1 }, { damage: 0 }, { damage: -0.1 }]) expect(() => w.op_spawn({ ...req, ...bad })).toThrow(OpError);
  expect(() => w.op_spawn({ ...req, level: "high" })).toThrow(OpError);
  expect(w.state().spawned).toBe(2 + 1 + 1);  // a refused spawn made nothing
});
