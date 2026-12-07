// The browser mock's Kiln.Admin: answers every op from a fixture (fixtures/synthetic.json: real
// result shapes, invented game content; or a local capture, see ./index.ts) plus a small simulated world: two players
// walking about, time of day, zones, permissions, configs, content edits, backups, mods. tools/launcher/mock-admin.py
// is the same over KAP/1 (TCP) for the Rust side and E2E tests.
import type { Json } from "../../api/commands";
import type { AdminState } from "../../api/admin";
import { installCreatures } from "./creatures";
import { installGameData } from "./gamedata";
import { installProtect } from "./protect";
import { installStats } from "./stats";

type Obj = Record<string, unknown>;
// eslint-disable-next-line @typescript-eslint/no-explicit-any
type Any = any;

export interface Fixture {
  limits?: { maxFrame: number };
  server: { id: string; name: string };
  ops: string[];
  results: Record<string, Any>;
  content: { names: Record<string, Any[]>; entries: Record<string, Any[]> };
  items: { id: number; name: string; gear: boolean }[];
  creatures: { guid: string; template: string; name: string }[];
  crashReports: Any[];
  seed: Any;
}

export class OpError extends Error {}

const clone = <T,>(v: T): T => JSON.parse(JSON.stringify(v)) as T;
// zones_add's actions and host kinds (Kiln.Admin Ops.Gameplay.cs since 0.2.0-dev.31.33: transfer and altar, kinds)
const ACTIONS = ["build", "break", "terraform", "interact", "loot", "craft", "spawn", "transfer", "altar"];
const ZONE_KINDS = ["container", "door", "station", "altar", "bed", "switch", "portal", "npc", "creature", "other"];
const DEFAULT_DENY = ["build", "break", "terraform", "interact", "loot"];
const GUID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const NODE = /^(\*|[a-z0-9_:-]+(\.[a-z0-9_:-]+)*(\.\*)?)$/;
const SLOW: Record<string, number> = { mod_test: 1500, backup_create: 800, save_now: 500, mod_reload: 600, mod_unload: 400, mod_load: 600, teleport: 300, teleport_to_player: 300, give_item: 200, spawn: 400, kill: 200 };

function num(req: Obj, key: string): number {
  const v = req[key];
  if (typeof v !== "number" || !Number.isFinite(v)) throw new OpError(`${key} must be a number`);
  return v;
}

export function spawnCount(req: Obj): number {
  const count = req.count ?? 1;
  if (typeof count !== "number" || !Number.isInteger(count) || count < 1 || count > 2 ** 31 - 1)
    throw new OpError("count must be a whole number 1 to 2147483647");
  return count;
}

export class MockWorld {
  fx: Fixture;
  r: Record<string, Any>;
  t0 = Date.now();
  step = 0;
  ops: string[];
  kiln: string;
  players: Any[];
  time: Any;
  settings: Record<string, Any>;
  zones: Any[];
  perm: Any;
  configs: Any[];
  mods: Any[];
  backups: Any[];
  save: Any;
  changes = new Map<string, string>();
  // The summary-only spawn op needs one interval per request, not one entry per creature.
  private spawned: { first: number; end: number }[] = [];
  private killedSpawned = new Set<number>();
  private get spawnedCount() {
    return this.spawned.reduce((n, b) => n + (b.end - b.first), 0) - this.killedSpawned.size;
  }
  private isSpawned(id: number) {
    return Number.isInteger(id) && !this.killedSpawned.has(id) && this.spawned.some((b) => b.first <= id && id < b.end);
  }
  nextEntity = 90000;
  combatDeaths: Any[];
  log: string[] = [];
  /** the data topics this server offers besides state and log (installStats: "tally") */
  topics: string[] = [];
  /** the zone effects this Kiln.Admin has (gameplay_status.zoneEffects, 0.2.0-dev.32.1); null: an older
   *  Kiln.Admin, which lists none and keeps no heal or calm */
  zoneEffects: string[] | null = ["heal", "calm"];
  /** why calm zones do nothing here (no combat.shelter); null: they work */
  calmOff: string | null = null;
  /** the zone shapes this Kiln.Admin takes (gameplay_status.zoneShapes, 0.2.0-dev.32.3); null: an older Kiln.Admin,
   *  which lists none, reads neither shape nor size and lists no size */
  zoneShapes: string[] | null = ["sphere", "box"];

  constructor(fx: Fixture) {
    this.fx = fx;
    this.r = fx.results;
    this.ops = [...(this.r.status?.ops ?? fx.ops ?? [])];
    this.kiln = this.r.status?.kiln ?? "0.2.0-dev";
    const seed = fx.seed ?? {};
    this.players = clone(seed.players ?? []);
    this.time = { ...(this.r.time_get ?? { hours: 9.5, clock: "09:30", day: true, dayMinutes: 30, nightMinutes: 12, weather: true }) };
    this.settings = { ...(this.r.settings_get?.values ?? {}) };
    this.zones = clone(this.r.zones_list?.length ? this.r.zones_list : seed.zones ?? []);
    this.perm = clone(this.r.permissions_get ?? { defaultGroup: "default", groups: { default: { nodes: [] } }, players: {}, userGroups: {}, nodes: [] });
    // a couple of players in the permissions file so the Players tab has something without a capture of real players
    this.perm.players ??= {};
    if (!Object.keys(this.perm.players).length) {
      this.perm.groups.builders ??= { admin: false, inherits: ["default"], nodes: ["claims.command.claim"] };
      this.perm.players["76561198000000102"] = { name: "Ysolde", groups: ["builders"], nodes: ["-claims.command.claim"] };
      this.perm.userGroups ??= {};
      this.perm.userGroups.Friend = ["builders"];
    }
    this.configs = clone(this.r.config_list ?? []);
    this.mods = clone(this.r.mods ?? []);
    this.backups = clone(this.r.backup_list?.length ? this.r.backup_list : seed.backups ?? []);
    this.save = { ...(this.r.save_status ?? {}) };
    this.combatDeaths = clone(seed.combatDeaths ?? []);
    installCreatures(this);
    installGameData(this);
    installStats(this);
    installProtect(this);
    this.tick();
  }

  slow(op: string) {
    return SLOW[op] ?? 30;
  }

  // ------------------------------------------------------------------ state
  tick() {
    this.step += 25;
    const t = (Date.now() - this.t0) / 1000;
    this.players.forEach((p, i) => {
      const [hx, hy, hz] = p.home;
      const a = t / (40 + 15 * i) + i;
      p.pos = { x: +(hx + 60 * Math.cos(a)).toFixed(2), y: +(hy + 3 * Math.sin(a * 3)).toFixed(2), z: +(hz + 45 * Math.sin(a)).toFixed(2) };
    });
    const per = 24 / (60 * ((this.time.dayMinutes ?? 30) + (this.time.nightMinutes ?? 12)));
    this.setHours((this.time.hours + per) % 24);
  }

  setHours(h: number) {
    this.time.hours = +h.toFixed(4);
    this.time.clock = `${String(Math.floor(h)).padStart(2, "0")}:${String(Math.floor((h % 1) * 60)).padStart(2, "0")}`;
    this.time.day = h >= 6 && h < 20;
  }

  playerList() {
    return this.players.map(({ home: _home, ...p }) => clone(p));
  }

  state(): AdminState {
    const st: AdminState = { clock: +(this.step / 24.5).toFixed(2), kiln: this.kiln, ready: true, players: this.playerList(), deaths: [], spawned: this.spawnedCount };
    if (this.combatDeaths.length) st.combatDeaths = clone(this.combatDeaths.slice(-50));
    st.mods = {
      loaded: this.mods.filter((m) => m.state === "Loaded").length,
      failed: this.mods.filter((m) => m.state === "Failed").length,
      disabled: this.mods.filter((m) => m.state === "Disabled").length,
      phase: "Running",
    };
    return st;
  }

  say(line: string) {
    const d = new Date();
    this.log.push(`[I ${d.toTimeString().slice(0, 8)}.000] [mod:kiln-admin] ${line}`);
    if (this.log.length > 500) this.log.splice(0, this.log.length - 500);
  }

  player(req: Obj, key = "entity") {
    const e = req[key];
    if (typeof e !== "number" || e < 1 || !Number.isInteger(e)) throw new OpError(`${key} must be an entity id`);
    const p = this.players.find((q) => q.entity === e);
    if (!p) throw new OpError("That player is no longer in the world.");
    return p;
  }

  // ------------------------------------------------------------------ ops
  run(op: string, req: Obj): Json {
    if (!this.ops.includes(op)) throw new OpError(`unknown op '${op}'`);
    const h = (this as unknown as Record<string, (r: Obj) => unknown>)["op_" + op];
    if (h) return h.call(this, req) as Json;
    if (op in this.r) return clone(this.r[op]) as Json;
    throw new OpError(`the mock has no answer for '${op}'`);
  }

  op_ping() {
    return { pong: true, clock: this.step / 24.5, kiln: this.kiln };
  }
  op_admin_info() {
    return { ...clone(this.r.admin_info ?? {}), ops: this.ops, uptimeS: (Date.now() - this.t0) / 1000, server: this.fx.server };
  }
  op_players() {
    return this.playerList();
  }
  op_teleport(req: Obj) {
    const p = this.player(req);
    const to = { x: num(req, "x"), y: num(req, "y"), z: num(req, "z") };
    p.home = [to.x, to.y, to.z];
    this.say(`teleport ${p.name} to ${to.x.toFixed(0)}, ${to.y.toFixed(0)}, ${to.z.toFixed(0)}`);
    return { entity: p.entity, to, method: "kiln-teleport", position: to, distance: 0.4, steps: 3, flags: "Moved" };
  }
  op_teleport_to_player(req: Obj) {
    const p = this.player(req), o = this.player(req, "target");
    p.home = [o.pos.x + 2, o.pos.y + 1, o.pos.z];
    return { entity: p.entity, to: o.pos, method: "kiln-teleport", position: o.pos, distance: 2, steps: 2, flags: "Moved" };
  }
  op_enemies(req: Obj) {
    const out = clone(this.r.enemies ?? { near: [], catalog: [], total: 0 });
    const c = req.near as Any;
    if (c && typeof c === "object") {
      const cat = this.fx.creatures ?? [];
      let seed = (Math.floor(c.x) * 31 + Math.floor(c.z)) >>> 0;
      const rnd = () => ((seed = (seed * 1103515245 + 12345) >>> 0) / 2 ** 32);
      for (let i = 0; i < Math.min(6, cat.length); i++) {
        const g = cat[Math.floor(rnd() * cat.length)];
        out.near.push({ entity: 70000 + i, pos: { x: c.x + (rnd() - 0.5) * 120, y: c.y ?? 40, z: c.z + (rnd() - 0.5) * 120 }, guid: g.guid, name: g.template });
      }
      const seen = new Map<string, Any>();
      for (const e of out.near) seen.set(e.guid, { guid: e.guid, name: e.name, seen: (seen.get(e.guid)?.seen ?? 0) + 1 });
      out.catalog = [...seen.values()];
      out.total = Math.max(out.total, out.near.length + 37);
    }
    return out;
  }
  op_item_search(req: Obj) {
    const q = req.q;
    if (typeof q !== "string") throw new OpError("q required");
    const ql = q.toLowerCase();
    const text = this.fx.items.filter((i) => i.name.toLowerCase().includes(ql)).sort((a, b) => Number(!a.name.toLowerCase().startsWith(ql)) - Number(!b.name.toLowerCase().startsWith(ql)) || a.name.length - b.name.length).slice(0, 50);
    const local = Array.isArray(req.ids) ? req.ids.slice(0, 50).flatMap(id => this.fx.items.filter(i => i.id === id)) : [];
    const hits = new Set<(typeof text)[number]>();
    for (let i = 0; i < Math.max(local.length, text.length); i++) {
      if (local[i]) hits.add(local[i]);
      if (text[i]) hits.add(text[i]);
    }
    return [...hits].slice(0, 50).map(i => this.itemHit(i));
  }
  /** A hit as Kiln.Admin 0.2.0-dev.31.35 answers it: the fixture's row (a capture's own fields win) with a debug name,
   *  a category, a rarity, a stack size and a level range made up from the synthetic name, and its displayName (never
   *  empty: the fixture's name). */
  itemHit(i: Any) {
    const n = this.fx.items.indexOf(i);
    const rarity = ["Common", "Uncommon", "Rare", "Epic", "Legendary"][i.gear ? n % 5 : 0];
    const category = i.gear ? (/armor|helmet|chest|boots|gloves|shield/i.test(i.name) ? "Equipment" : /tool|pickaxe|axe/i.test(i.name) ? "Tools" : "Weapons")
      : /potion|food|soup|bandage/i.test(i.name) ? "Consumables" : /arrow|ammo/i.test(i.name) ? "Ammunition" : "Materials";
    const tier = Number(/T(\d+)/.exec(i.name)?.[1] ?? 1);
    // the debug name is the items registry's name for the same id (as in the game), else one made from the name
    const debug = (this.fx.content?.names?.items ?? []).find((n: Any) => parseInt(n.id, 16) === i.id)?.name ?? String(i.name).replace(/[^A-Za-z0-9]+/g, "_");
    return {
      debug, category, rarity, maxStack: i.gear ? 1 : 500,
      levelMin: i.gear ? tier * 5 : 0, levelMax: i.gear ? tier * 5 + 4 : 0, blueprint: false, displayName: i.name, ...i,
    };
  }
  /** What a registry entry is to a player, as Kiln.Admin 0.2.0-dev.31.35 says it (Ops.Content.cs AddContentSubject): an
   *  item entry is its item, a recipe its first result (here: the item it is named after); `display` only where the
   *  item has a name. Loot and drop tables of the synthetic fixture stand for no item. */
  subject(kind: string, n: { id: string; name: string }): Obj {
    const own = kind === "items" ? n : kind === "recipes" ? (this.fx.content.names.items ?? []).find((x) => x.name === n.name.replace(/^Recipe_/, "")) : undefined;
    const item = own ? this.fx.items.find((i) => i.id === parseInt(own.id, 16)) : undefined;
    if (!item) return {};
    const hit = this.itemHit(item);
    return { display: item.name, item: item.id, icon: hit.debug, rarity: hit.rarity, category: hit.category, ...(item.gear ? { gear: true } : {}) };
  }
  /** A recipe's or a drop table's stack with its item's number and display name (Ops.Content.cs RecipeStackJson). */
  namedStack(st: Any): Any {
    const own = (this.fx.content.names.items ?? []).find((x) => x.name === st.name);
    const item = own ? this.fx.items.find((i) => i.id === parseInt(own.id, 16)) : undefined;
    return item ? { ...st, id: item.id, display: item.name } : st;
  }
  op_inventory(req: Obj) {
    const p = this.player(req);
    const slots = this.fx.items.slice(0, 12).map((it, n) => ({ item: it.id, count: it.gear ? 1 : 5 + 7 * n, name: it.name, displayName: it.name, ...(it.gear ? { level: 12, rarity: "Rare", equipped: n % 2 === 0 } : {}) }));
    return { inventories: [{ link: 1, entity: p.entity + 1, category: "Backpack", slots: slots.slice(0, 8) }, { link: 2, entity: p.entity + 2, category: "Equipment", slots: slots.slice(8) }], generic: 40, available: 32 };
  }
  op_give_item(req: Obj) {
    const p = this.player(req);
    const item = num(req, "item"), count = num(req, "count");
    if (count < 1 || count > 100000) throw new OpError("count must be 1 to 100000");
    const it = this.fx.items.find((i) => i.id === item);
    if (!it) throw new OpError(`unknown item ${item}`);
    this.say(`gave ${p.name} ${count} x ${it.name}`);
    return { given: count, requested: count, stacks: Math.max(1, Math.ceil(count / 500)), status: "Done" };
  }
  op_spawn(req: Obj) {
    const g = req.guid;
    if (typeof g !== "string" || !/^[0-9a-fA-F-]{36}$/.test(g)) throw new OpError("guid must be a template GUID");
    const count = spawnCount(req);
    num(req, "x"); num(req, "y"); num(req, "z");
    // level (a whole number from 1), health and damage (above 0; 1 is the game's own), as Kiln.Admin's CreatureOrders take them
    const level = req.level == null ? null : num(req, "level");
    if (level != null && (!Number.isInteger(level) || level < 1)) throw new OpError("level: a whole number, at least 1");
    const factor = (k: "health" | "damage") => {
      const v = req[k] == null ? null : num(req, k);
      if (v != null && !(v > 0)) throw new OpError(`${k}: a factor above 0 (1 = the game's)`);
      return v === 1 ? null : v;
    };
    const health = factor("health"), damage = factor("damage");
    this.spawned.push({ first: this.nextEntity, end: this.nextEntity + count });
    this.nextEntity += count;
    return { spawned: count, failed: 0, reason: null, level, health, damage };
  }
  op_despawn_spawned() {
    const n = this.spawnedCount;
    this.killedSpawned.clear();
    this.spawned = [];
    return { removed: n, failed: 0, missing: 0 };
  }
  op_spawn_item() {
    return { entity: this.nextEntity++ };
  }
  op_settings_get(req: Obj) {
    const paths = Array.isArray(req.paths) ? (req.paths as string[]) : null;
    const pick = <T,>(o: Record<string, T>) => Object.fromEntries(Object.entries(o).filter(([k]) => !paths || paths.includes(k)));
    // Kiln.Admin since 0.2.0-dev.32: the game's own range of each numeric setting (what settings_set keeps an operator inside)
    return { values: pick(this.settings), write_supported: true, ...(this.ranges ? { ranges: pick(this.ranges) } : {}) };
  }
  get ranges(): Record<string, { min: number; max: number }> | undefined {
    return this.r.settings_get?.ranges;
  }
  op_settings_set(req: Obj) {
    const path = req.path;
    if (typeof path !== "string") throw new OpError("path required");
    if (!("value" in req)) throw new OpError("value required");
    if (!(path in this.settings)) throw new OpError(`unknown setting '${path}'`);
    const before = this.settings[path], v = req.value;
    if (typeof before === "boolean" && typeof v !== "boolean") throw new OpError(`${path} is a bool`);
    if (typeof before === "number" && typeof v !== "number") throw new OpError(`${path} is a number`);
    // as Kiln.Admin's settings_set: an operator stays inside the game's own range (a mod's Settings.Set has no limit)
    const range = this.ranges?.[path];
    if (range && typeof v === "number" && (v < range.min - 1e-6 || v > range.max + 1e-6)) {
      const show = (x: number) => (/Duration|Starving/.test(path) ? `${Math.round((x / 60e9) * 100) / 100} min` : String(Math.round(x * 1e6) / 1e6));
      throw new OpError(`${path}: allowed ${show(range.min)} to ${show(range.max)} (the game's own range; a mod's Settings.Set has no limit)`);
    }
    this.settings[path] = v;
    return { path, before, after: v };
  }
  op_settings_save() {
    return { saved: true };
  }
  op_time_get() {
    return { ...this.time };
  }
  op_time_set(req: Obj) {
    if (typeof req.clock === "string") {
      const m = /^(\d{1,2}):(\d{2})$/.exec(req.clock.trim());
      if (!m || +m[1] > 23 || +m[2] > 59) throw new OpError("clock must look like 19:45");
      this.setHours(+m[1] + +m[2] / 60);
    } else {
      const h = num(req, "hours");
      if (h < 0 || h >= 24) throw new OpError("hours must be 0 to <24");
      this.setHours(h);
    }
    return { ...this.time };
  }
  op_weather_reset() {
    return { reset: true };
  }
  op_broadcast(req: Obj) {
    const text = typeof req.text === "string" ? req.text.trim() : "";
    if (!text) throw new OpError("text required");
    if (text.length > 500) throw new OpError("text is longer than 500 characters");
    this.say(`broadcast: ${text}`);
    return { delivered: this.players.length };
  }
  op_tell(req: Obj) {
    this.player(req);
    this.op_broadcast(req);
    return { delivered: true };
  }
  commands(): Any[] {
    return this.r.commands_describe ?? [];
  }
  op_command_run(req: Obj) {
    const raw = req.line;
    if (typeof raw !== "string" || !raw.trim()) throw new OpError("line required");
    const line = raw.trim();
    if (line.length > 1000) throw new OpError("line must be 1 to 1000 characters");
    const name = line.replace(/^\//, "").split(" ")[0].toLowerCase();
    const cmd = this.commands().find((c) => c.name === name || (c.aliases ?? []).includes(name));
    this.say(`dashboard command${req.steamId ? " as " + req.steamId : ""}: ${line} -> ${cmd ? "ok" : "unknown"}`);
    if (!cmd) return { name, found: false, ok: false, denied: false, canceled: false, parseError: null, error: `unknown command '${name}'`, output: [] };
    if (req.steamId && cmd.permission !== "everyone") return { name: cmd.name, found: true, ok: false, denied: true, canceled: false, parseError: null, error: `you may not use /${cmd.name}`, output: [] };
    const output = cmd.name === "help" ? this.commands().map((c) => `/${c.name} - ${c.description ?? ""}`) : cmd.name === "claim" ? ["Claims: Spawn village (60 m), Ysolde base (35 m)"] : [`(mock) ran ${line}`];
    return { name: cmd.name, found: true, ok: true, denied: false, canceled: false, parseError: null, error: null, output };
  }
  op_command(req: Obj) {
    const r = this.op_command_run(req);
    if (!r.found) throw new OpError(r.error!);
    return { output: r.output };
  }
  op_command_complete(req: Obj) {
    const text = typeof req.text === "string" ? req.text : "";
    const off = text.startsWith("/") ? 1 : 0;
    const body = text.slice(off);
    const cmds = this.commands();
    if (!body.includes(" ")) {
      const names = [...new Set(cmds.flatMap((c) => [c.name, ...(c.aliases ?? [])]))].sort();
      return { start: off, suggestions: names.filter((n) => n.startsWith(body.toLowerCase())).slice(0, 40) };
    }
    const [name, ...restParts] = body.split(" ");
    const word = restParts[restParts.length - 1];
    const start = text.length - word.length;
    const cmd = cmds.find((c) => c.name === name || (c.aliases ?? []).includes(name));
    let sugg: string[] = [];
    if (cmd?.tree) {
      let node = cmd.tree;
      for (let i = 0; i < restParts.length - 1; i++) node = (node.children ?? [])[0] ?? {};
      for (const ch of node.children ?? []) {
        if (ch.kind === "literal") sugg.push(ch.name);
        else if (ch.options) sugg.push(...ch.options);
        else if (ch.name === "command") sugg.push(...cmds.map((c) => c.name));
        else sugg.push(`<${ch.name}>`);
      }
    } else if (cmd?.name === "claim" && restParts.length === 1) sugg = ["list", "here", "trust", "remove", "reload"];
    return { start, suggestions: sugg.filter((s) => s.startsWith("<") || s.toLowerCase().startsWith(word.toLowerCase())).slice(0, 40) };
  }
  op_health(req: Obj) {
    const e = req.entity;
    const p = this.players.find((q) => q.entity === e);
    if (p) return { entity: e, health: p.health, healthMax: p.healthMax, dead: p.health <= 0, god: p.god };
    if (typeof e === "number" && (this.isSpawned(e) || e >= 70000)) return { entity: e, health: 420, healthMax: 420, dead: false, god: false };
    throw new OpError("That entity has no health.");
  }
  op_heal(req: Obj) {
    const p = this.player(req);
    const before = p.health;
    p.health = typeof req.amount === "number" ? Math.min(p.healthMax, p.health + req.amount) : p.healthMax;
    return { entity: p.entity, healed: p.health - before, health: p.health };
  }
  op_god(req: Obj) {
    const p = this.player(req);
    p.god = typeof req.on === "boolean" ? req.on : !p.god;
    return { entity: p.entity, god: p.god };
  }
  op_kill(req: Obj) {
    const e = req.entity;
    const p = this.players.find((q) => q.entity === e);
    if (p) {
      if (p.god) return { entity: e, killed: false, state: "Invulnerable" };
      p.health = 0;
      this.combatDeaths.push({ entity: e, killer: 0, origin: "Kiln", pos: { ...p.pos }, time: Math.floor(Date.now() / 1000), victimName: p.name, killerKind: "none" });
      setTimeout(() => (p.health = p.healthMax), 5000);
      return { entity: e, killed: true, state: "Killed" };
    }
    if (typeof e === "number" && this.isSpawned(e)) {
      this.killedSpawned.add(e);
      return { entity: e, killed: true, state: "Killed" };
    }
    throw new OpError("That entity has no health.");
  }
  op_save_status() {
    return { ...this.save };
  }
  op_save_now() {
    this.save.revision = (this.save.revision ?? 0) + 1;
    this.save.lastSaved = new Date().toISOString();
    this.save.lastReason = "Requested";
    this.save.written = (this.save.written ?? 0) + 1;
    return { revision: this.save.revision, ms: 212.4 };
  }
  op_backup_list() {
    return clone(this.backups);
  }
  op_backup_create(req: Obj) {
    const name = req.name;
    if (typeof name !== "string" || !/^(?!\.)[A-Za-z0-9._-]{1,64}$/.test(name)) throw new OpError("name: letters, digits, - _ . (up to 64)");
    this.op_save_now();
    const now = new Date();
    const stamp = now.toISOString().replace(/[-:]/g, "").replace("T", "-").slice(0, 15);
    const b = { name, folder: `${stamp}-${name}`, created: now.toISOString(), world: this.save.world, revision: this.save.revision, bytes: 6481920, files: 3, dataBundles: 2, reason: "Backup" };
    this.backups.push(b);
    return b;
  }
  op_backup_restore(req: Obj) {
    const b = this.backups.find((x) => x.folder === req.name || x.name === req.name);
    if (!b) throw new OpError(`no backup '${String(req.name)}'`);
    this.save.pendingRestore = b.folder;
    return { staged: clone(b), note: "restart the server to restore" };
  }
  op_backup_cancel_restore() {
    const had = !!this.save.pendingRestore;
    this.save.pendingRestore = null;
    return { canceled: had };
  }
  /** A zone as zones_list shows it: its own fields, Kilnwarden's (0.2.0-dev.31.33: kinds, pvp, base and the base's box)
   *  and, where this Kiln.Admin has the zone effects, heal and calm with whether calm works here now. */
  zoneRow(z: Any) {
    const calm = !!z.calm;
    return clone({
      name: z.name, id: z.id, active: z.active, pos: z.pos, radius: z.radius, deny: z.deny, owners: z.owners, allowAdmins: z.allowAdmins,
      kinds: z.kinds ?? null, pvp: z.pvp ?? null, base: z.base ?? null, baseFound: z.base ? !!this.baseBox(z.base) : null,
      shape: z.size || z.min ? "box" : "sphere", min: z.min ?? null, max: z.max ?? null,
      // a box's sides (a base zone's: its box's); null for a sphere (0.2.0-dev.32.3)
      ...(this.zoneShapes ? { size: z.size ?? (z.min && z.max ? { x: z.max.x - z.min.x, y: z.max.y - z.min.y, z: z.max.z - z.min.z } : null) } : {}),
      ...(this.zoneEffects ? { heal: z.heal ?? null, calm, calmActive: calm && !this.calmOff, calmReason: calm && this.calmOff ? this.calmOff : null } : {}),
    });
  }
  /** The box of the base that has this Flame Altar now (mock/protect.ts's bases), or null. */
  baseBox(altar: string): { min: Any; max: Any } | null {
    const bases = ((this as unknown as { op_bases_list?: () => Any[] }).op_bases_list?.() ?? []) as Any[];
    const b = bases.find((x) => x.present && x.min && x.max && x.altars.some((a: Any) => String(a.id).toLowerCase() === altar.toLowerCase()));
    return b ? { min: b.min, max: b.max } : null;
  }
  op_zones_list() {
    return this.zones.map((z) => this.zoneRow(z));
  }
  op_gameplay_status() {
    return {
      ...(this.r.gameplay_status ?? { available: true }), zones: this.zones.filter((z) => z.deny.length).length,
      ...(this.zoneEffects ? { zoneEffects: [...this.zoneEffects], calmActive: !this.calmOff, calmReason: this.calmOff } : {}),
      ...(this.zoneShapes ? { zoneShapes: [...this.zoneShapes] } : {}),
    };
  }
  // As Kiln.Admin's zones_add (docs/kiln/launcher/admin-protocol.md): on a zone that is there already (by name), every
  // key the request leaves out keeps what the zone had and null clears it; a new zone needs its centre and radius (or a
  // base) and gets the five default denies; a zone must refuse an action, be a safe or arena zone, heal or be calm.
  op_zones_add(req: Obj) {
    const name = typeof req.name === "string" ? req.name.trim() : "";
    if (!name || name.length > 64) throw new OpError("name required (up to 64 characters)");
    const had = this.zones.find((x) => x.name.toLowerCase() === name.toLowerCase());
    const kept = (key: string) => !!had && !(key in req);
    const deny: string[] = Array.isArray(req.deny) ? (req.deny as unknown[]).map(String) : kept("deny") ? had.deny : DEFAULT_DENY;
    for (const a of deny) if (!ACTIONS.includes(a)) throw new OpError(`unknown action '${a}' (${ACTIONS.join(", ")})`);
    if (!kept("owners") && req.owners != null && !Array.isArray(req.owners)) throw new OpError("owners must be a list of SteamID64s");
    const owners: string[] = kept("owners") ? had.owners : ((req.owners as unknown[] | null | undefined) ?? []).map(String);
    for (const o of owners) if (!/^\d+$/.test(o) || BigInt(o) <= 76561197960265728n) throw new OpError("owners must be SteamID64s");
    if (owners.length > 64) throw new OpError("at most 64 owners");
    if (!kept("allowAdmins") && req.allowAdmins != null && typeof req.allowAdmins !== "boolean") throw new OpError("allowAdmins must be true or false");
    const allowAdmins: boolean = kept("allowAdmins") ? had.allowAdmins : req.allowAdmins !== false;
    if (!kept("kinds") && req.kinds != null && !Array.isArray(req.kinds)) throw new OpError("kinds must be a list");
    const kinds: string[] | null = kept("kinds") ? had.kinds ?? null : ((req.kinds as unknown[] | null | undefined)?.map((k) => String(k).trim().toLowerCase()) ?? null);
    for (const k of kinds ?? []) if (!ZONE_KINDS.includes(k)) throw new OpError(`unknown kind '${k}' (${ZONE_KINDS.join(", ")})`);
    const pvp: string | null = kept("pvp") ? had.pvp ?? null : req.pvp == null || req.pvp === "" ? null : (req.pvp as string);
    if (pvp !== null && pvp !== "safe" && pvp !== "arena") throw new OpError('pvp must be "safe", "arena" or null');
    // the zone effects: an older Kiln.Admin (zoneEffects null) reads neither key
    let heal: number | null = null, calm = false;
    if (this.zoneEffects) {
      heal = kept("heal") ? had.heal ?? null : ((req.heal ?? null) as number | null);
      if (heal !== null && !(typeof heal === "number" && heal >= 1 && heal <= 25)) throw new OpError("heal must be a number from 1 to 25 (percent of the maximum health every 2 s), or null");
      if (!kept("calm") && req.calm != null && typeof req.calm !== "boolean") throw new OpError("calm must be true or false");
      calm = kept("calm") ? !!had.calm : req.calm === true;
    }
    // the zone shapes (0.2.0-dev.32.3): shape left out or null keeps the zone's (a new zone is a sphere); an older
    // Kiln.Admin (zoneShapes null) reads neither key
    const shapes = !!this.zoneShapes;
    if (shapes && req.shape != null && req.shape !== "sphere" && req.shape !== "box") throw new OpError('shape must be "sphere", "box" or null');
    const shape = shapes ? ((req.shape ?? null) as string | null) : null;
    const sizeSent = shapes && req.size != null;
    const keptBase = !("base" in req) && !!had?.base;
    const altar: string | null = keptBase ? had.base : req.base == null || req.base === "" ? null : String(req.base);
    if (altar !== null && !GUID.test(altar)) throw new OpError("base must be a Flame Altar's id (a GUID)");
    let where: Any;
    if (altar !== null && (shape === "sphere" || sizeSent)) throw new OpError(`zone '${name}' follows a base: its shape and size are the base's box (send base: null to give it a shape of its own)`);
    if (altar === null && shapes && (shape ?? (had?.size ? "box" : "sphere")) === "box") {
      // a box of its own: a radius passes only as zones_list shows it for the box (an older client saving it untouched)
      const own = had?.size ? had : null;
      const sides = (s: Any) => [s.x, s.y, s.z].map((v: number) => String(Math.round(v * 100) / 100)).join(" x ");
      if (req.radius != null) {
        if (!own) throw new OpError("a box has a size per side, not a radius: send size {x, y, z} and leave radius out");
        // exactly the listed radius (no tolerance): anything else is refused and nothing in the request applies
        if (!(typeof req.radius === "number" && req.radius === own.radius)) throw new OpError(`zone '${name}' is a box (${sides(own.size)} m): its size is set per side (size {x, y, z}, in a newer Kilnwarden), not with radius`);
      }
      const side = (v: unknown) => typeof v === "number" && Number.isFinite(v) && v >= 1 && v <= 4000;
      const sz = req.size as Any;
      if (sizeSent && !(typeof sz === "object" && side(sz.x) && side(sz.y) && side(sz.z))) throw new OpError("size must be {x, y, z}, each 1 to 4000 metres (the full length of each side)");
      // a base zone leaving its base keeps its box only when every side is 1 to 4000 m (as Kiln.Admin: its box's sides are
      // taken, then refused with the same words as a size out of range)
      const fromBox = had?.min && had?.max ? { x: had.max.x - had.min.x, y: had.max.y - had.min.y, z: had.max.z - had.min.z } : null;
      const size = sizeSent ? { x: sz.x, y: sz.y, z: sz.z } : own ? clone(own.size) : fromBox;
      if (!size) throw new OpError("a box zone needs size {x, y, z} (the full length of each side, 1 to 4000 metres)");
      if (![size.x, size.y, size.z].every(side)) throw new OpError("size must be {x, y, z}, each 1 to 4000 metres (send an explicit size when leaving this base)");
      const pos = { x: kept("x") ? had.pos.x : num(req, "x"), y: kept("y") ? had.pos.y : num(req, "y"), z: kept("z") ? had.pos.z : num(req, "z") };
      where = {
        pos, size, radius: Math.max(1, Math.hypot(size.x, size.z) / 2),
        min: { x: pos.x - size.x / 2, y: pos.y - size.y / 2, z: pos.z - size.z / 2 }, max: { x: pos.x + size.x / 2, y: pos.y + size.y / 2, z: pos.z + size.z / 2 },
      };
    } else if (altar !== null) {
      // a kept base that is not there now: the zone stays on its last box
      const box = this.baseBox(altar) ?? (keptBase && had.min && had.max ? { min: had.min, max: had.max } : null);
      if (!box) throw new OpError(`no base has the Flame Altar ${altar} now`);
      const { min, max } = box;
      where = { pos: { x: (min.x + max.x) / 2, y: (min.y + max.y) / 2, z: (min.z + max.z) / 2 }, radius: Math.max(1, Math.hypot(max.x - min.x, max.z - min.z) / 2), min: clone(min), max: clone(max) };
    } else {
      if (sizeSent) throw new OpError('size is for a box zone (shape "box")');
      const radius = kept("radius") ? had.radius : num(req, "radius");
      if (radius < 1 || radius > 2000) throw new OpError("radius must be 1 to 2000 metres");
      where = { pos: { x: kept("x") ? had.pos.x : num(req, "x"), y: kept("y") ? had.pos.y : num(req, "y"), z: kept("z") ? had.pos.z : num(req, "z") }, radius };
    }
    if (!deny.length && pvp === null && heal === null && !calm) throw new OpError("a zone refuses at least one action, is a safe or arena zone, heals or is calm");
    // a zone that refuses nothing has no zone in Kiln.Gameplay: id 0
    const id = deny.length ? (had?.id || 100 + this.zones.length + 1) : 0;
    const z = { name, id, active: true, ...where, deny, owners, allowAdmins, kinds, pvp, base: altar, heal, calm };
    this.zones = had ? this.zones.map((x) => (x === had ? z : x)) : [...this.zones, z];
    this.say(`zone '${name}' set: ${altar ? `on the base of altar ${altar}` : where.size ? `box ${where.size.x} x ${where.size.y} x ${where.size.z} m` : `radius ${z.radius} m`}${pvp ? `, pvp ${pvp}` : ""}${heal !== null ? `, heals ${heal}% every 2 s` : ""}${calm ? ", calm" : ""}`);
    return this.op_zones_list();
  }
  op_zones_remove(req: Obj) {
    const name = String(req.name ?? "");
    if (!this.zones.some((z) => z.name.toLowerCase() === name.toLowerCase())) throw new OpError(`no zone named '${name}'`);
    this.zones = this.zones.filter((z) => z.name.toLowerCase() !== name.toLowerCase());
    return this.op_zones_list();
  }

  // content: captured entries; set/reset edit a layer on top
  kindOf(req: Obj) {
    const k = req.kind;
    if (k !== "items" && k !== "recipes" && k !== "loot" && k !== "drops") throw new OpError("kind must be items, recipes, loot or drops");
    return k;
  }
  entry(req: Obj) {
    const kind = this.kindOf(req);
    const key = req.entry;
    if (!key) throw new OpError("entry required");
    const e = (this.fx.content.entries[kind] ?? []).find((x) => x.name === key || String(x.id).toLowerCase() === String(key).toLowerCase());
    if (!e) {
      const hit = (this.fx.content.names[kind] ?? []).find((x) => x.name === key || x.id === key);
      if (hit) return this.synthEntry(kind, hit);
      throw new OpError(`no ${kind} entry '${String(key)}'`);
    }
    return e;
  }
  /** names without a captured entry: borrow the fields of the kind's first entry */
  synthEntry(kind: string, hit: Any) {
    const base = (this.fx.content.entries[kind] ?? [])[0];
    const e = base ? { ...clone(base), id: hit.id, name: hit.name, guid: "00000000-0000-0000-0000-000000000000" } : { kind, id: hit.id, name: hit.name, guid: "", modified: false, fields: [] };
    (this.fx.content.entries[kind] ??= []).push(e);
    return e;
  }
  op_content_search(req: Obj) {
    const kind = this.kindOf(req);
    const q = typeof req.q === "string" ? req.q.trim() : "";
    if (!q) throw new OpError("q required");
    const ql = q.toLowerCase();
    // found by debug name, by id, and by the name players see (an item's, a recipe's result's: Ops.Content.cs); an exact
    // name first, then one that starts with the text, whichever of the two names it is (ContentSearchRank)
    const shown = (n: Any) => String(this.subject(kind, n).display ?? "").toLowerCase();
    const rank = (n: Any) => Math.min(...[n.name.toLowerCase(), shown(n)].map((s) => (s === ql ? 0 : s.startsWith(ql) ? 1 : 2)));
    return (this.fx.content.names[kind] ?? [])
      .filter((n) => n.name.toLowerCase().includes(ql) || n.id === q || shown(n).includes(ql))
      .sort((a, b) => rank(a) - rank(b) || a.name.length - b.name.length)
      .slice(0, typeof req.limit === "number" ? req.limit : 30)
      .map((n) => ({ ...n, modified: [...this.changes.keys()].some((k) => k.startsWith(`${kind}|${n.name}|`)), ...this.subject(kind, n) }));
  }
  op_content_entry(req: Obj) {
    const kind = this.kindOf(req);
    const e = clone(this.entry(req));
    for (const f of e.fields) {
      const k = `${kind}|${e.name}|${f.path}`;
      if (this.changes.has(k)) f.value = this.changes.get(k);
      f.changed = f.value !== f.original;
    }
    e.modified = e.fields.some((f: Any) => f.changed);
    for (const k of ["inputs", "outputs", "stacks"]) if (Array.isArray(e[k])) e[k] = e[k].map((st: Any) => this.namedStack(st));
    // displayName (Kiln.Admin 0.2.0-dev.31.35, ContentEntry.DisplayName): never empty, beside `display` (only where the
    // entry's item has a name): the fixture's, else the item's name, else one made from the debug name
    const subject = this.subject(kind, e);
    return { ...e, ...subject, displayName: e.displayName ?? subject.display ?? String(e.name).replace(/_+/g, " ") };
  }
  field(req: Obj) {
    const e = this.entry(req);
    const path = req.field;
    if (!path) throw new OpError("field required");
    const f = e.fields.find((x: Any) => x.path === path);
    if (!f) throw new OpError(`no field '${String(path)}'`);
    return { e, f, key: `${req.kind}|${e.name}|${f.path}` };
  }
  op_content_get(req: Obj) {
    const { f, key } = this.field(req);
    return { value: this.changes.get(key) ?? f.value, original: f.original };
  }
  op_content_set(req: Obj) {
    const { f, key } = this.field(req);
    if (!f.writable) throw new OpError(`${f.path} is read-only`);
    const v = req.value;
    if (f.enumKind === "enum") {
      if (!(f.options ?? []).includes(v)) throw new OpError(`${String(v)} is not one of ${(f.options ?? []).join(", ")}`);
    } else if (f.enumKind === "flags") {
      for (const x of String(v).split(",").map((t) => t.trim()).filter(Boolean)) if (!(f.options ?? []).includes(x)) throw new OpError(`${x} is not one of ${(f.options ?? []).join(", ")}`);
    } else if (f.valueType === "bool") {
      if (typeof v !== "boolean") throw new OpError(`${f.path} needs true or false`);
    } else if (["int", "float", "time"].includes(f.valueType)) {
      if (typeof v !== "number") throw new OpError(`${f.path} needs a number`);
      if (f.valueType === "int" && !Number.isInteger(v)) throw new OpError(`${f.path} needs a whole number`);
    }
    const text = String(v);
    this.changes.set(key, text);
    this.say(`dashboard set content ${String(req.kind)}/${String(req.entry)}.${f.path} = ${text}`);
    return { value: text, original: f.original };
  }
  op_content_reset(req: Obj) {
    const { f, key } = this.field(req);
    const had = this.changes.delete(key);
    return { reset: had, value: f.original, original: f.original };
  }
  op_content_status() {
    const s = { ...(this.r.content_status ?? {}) };
    s.changed = (s.changed ?? 0) + this.changes.size;
    return s;
  }
  op_content_fields(req: Obj) {
    const kind = this.kindOf(req);
    return clone(this.r.content_fields?.[kind] ?? []);
  }
  op_content_reload() {
    return { report: this.r.content_report?.report ?? "{}" };
  }

  // configs (validation like Kiln's ConfigFile.TrySet: types, ranges, options)
  op_config_list() {
    return clone(this.configs);
  }
  cfg(req: Obj) {
    const c = this.configs.find((x) => x.id === req.id);
    if (typeof req.id !== "string") throw new OpError("id required");
    if (!c) throw new OpError(`no config '${req.id}'`);
    return c;
  }
  op_config_get(req: Obj) {
    return clone(this.cfg(req));
  }
  op_config_reload(req: Obj) {
    return clone(this.cfg(req));
  }
  op_config_set(req: Obj) {
    const c = this.cfg(req);
    const e = c.entries.find((x: Any) => x.path === req.path);
    if (!e) throw new OpError(`no setting '${String(req.path)}' in ${c.id}`);
    const v = req.value as Any, t: string = e.type;
    if (t === "bool" && typeof v !== "boolean") throw new OpError(`${e.path}: true or false`);
    if (t === "int" || t === "float") {
      if (typeof v !== "number") throw new OpError(`${e.path}: a number`);
      if (t === "int" && !Number.isInteger(v)) throw new OpError(`${e.path}: a whole number`);
      if ((e.min != null && !e.softMin && v < e.min) || (e.max != null && !e.softMax && v > e.max)) throw new OpError(`${e.path}: ${e.min ?? "…"} to ${e.max ?? "…"}`);
    }
    if (t === "enum" && !(e.options ?? []).includes(v)) throw new OpError(`${e.path}: one of ${(e.options ?? []).join(", ")}`);
    if (t === "string" && typeof v !== "string") throw new OpError(`${e.path}: text`);
    if (t.startsWith("list") && !Array.isArray(v)) throw new OpError(`${e.path}: a list`);
    if (e.requiresRestart) e.fileValue = v;
    else {
      e.value = v;
      delete e.fileValue;
    }
    this.say(`dashboard set config ${c.id}: ${e.path}`);
    return clone(c);
  }

  // permissions (Kiln.Permissions ToJson shape)
  node(req: Obj) {
    const n = typeof req.node === "string" ? req.node.trim().toLowerCase() : "";
    if (!n || !NODE.test(n)) throw new OpError("node required");
    return n;
  }
  sid(req: Obj) {
    const v = String(req.steamId ?? "");
    if (!/^\d+$/.test(v) || v === "0") throw new OpError("steamId must be a SteamID64");
    return v;
  }
  static setRule(rules: string[], node: string, allow: unknown) {
    const out = rules.filter((r) => r.replace(/^-/, "") !== node);
    if (allow === true) out.push(node);
    else if (allow === false) out.push("-" + node);
    rules.splice(0, rules.length, ...out);
  }
  op_permissions_get() {
    return clone(this.perm);
  }
  op_permissions_player_node(req: Obj) {
    const sid = this.sid(req), node = this.node(req);
    const p = (this.perm.players[sid] ??= { name: req.name ?? null, groups: [], nodes: [] });
    MockWorld.setRule(p.nodes, node, req.allow);
    return this.op_permissions_get();
  }
  op_permissions_player_group(req: Obj) {
    const sid = this.sid(req);
    const g = String(req.group ?? "");
    if (!this.perm.groups[g]) throw new OpError(`no group '${g}'`);
    const p = (this.perm.players[sid] ??= { name: req.name ?? null, groups: [], nodes: [] });
    if (req.add !== false) {
      if (!p.groups.includes(g)) p.groups.push(g);
    } else p.groups = p.groups.filter((x: string) => x !== g);
    return this.op_permissions_get();
  }
  op_permissions_group(req: Obj) {
    const g = String(req.group ?? "");
    if (!/^[A-Za-z0-9_:-]{1,40}$/.test(g)) throw new OpError("group required");
    const grp = (this.perm.groups[g] ??= { admin: false, inherits: [], nodes: [] });
    if (typeof req.admin === "boolean") grp.admin = req.admin;
    if (Array.isArray(req.inherits)) {
      for (const i of req.inherits) if (!this.perm.groups[i as string]) throw new OpError(`no group '${String(i)}'`);
      grp.inherits = req.inherits;
    }
    if (req.node != null) MockWorld.setRule((grp.nodes ??= []), this.node(req), req.allow);
    return this.op_permissions_get();
  }
  op_permissions_group_remove(req: Obj) {
    const g = String(req.group ?? "");
    if (g === this.perm.defaultGroup) throw new OpError("the default group can't be removed");
    if (!this.perm.groups[g]) throw new OpError(`no group '${g}'`);
    delete this.perm.groups[g];
    for (const x of Object.values(this.perm.groups) as Any[]) x.inherits = (x.inherits ?? []).filter((i: string) => i !== g);
    for (const p of Object.values(this.perm.players ?? {}) as Any[]) p.groups = p.groups.filter((i: string) => i !== g);
    return this.op_permissions_get();
  }
  op_permissions_map_user_group(req: Obj) {
    const ug = req.userGroup;
    if (typeof ug !== "string" || !ug) throw new OpError("userGroup required");
    (this.perm.userGroups ??= {})[ug] = Array.isArray(req.groups) ? req.groups : [];
    return this.op_permissions_get();
  }
  op_permissions_check(req: Obj) {
    const node = this.node(req);
    const sid = String(req.steamId ?? "");
    const p = this.perm.players?.[sid] ?? { groups: [], nodes: [] };
    const groups = [this.perm.defaultGroup ?? "default", ...p.groups];
    const rules: [string, string][] = [...p.nodes.map((r: string) => [r, "player"] as [string, string]), ...groups.flatMap((g) => (this.perm.groups[g]?.nodes ?? []).map((r: string) => [r, `group:${g}`] as [string, string]))];
    for (const [r, from] of rules) {
      const n = r.replace(/^-/, "");
      if (n === node || n === "*" || (n.endsWith(".*") && node.startsWith(n.slice(0, -1)))) return { allowed: !r.startsWith("-"), node, level: "Everyone", rule: r, from, groups };
    }
    const level = (this.perm.nodes ?? []).find((x: Any) => x.node === node)?.level ?? "everyone";
    return { allowed: level === "everyone", node, level, rule: null, from: `default:${level}`, groups };
  }
  op_permissions_reload() {
    return this.op_permissions_get();
  }

  // mods
  mod(req: Obj) {
    const id = req.id;
    if (typeof id !== "string") throw new OpError("id required");
    if (id.toLowerCase() === "kiln-admin") throw new OpError("Kiln.Admin can't reload or unload itself from the dashboard; use kiln/control or a restart");
    const m = this.mods.find((x) => x.id === id);
    if (!m) throw new OpError(`no mod '${id}'`);
    return m;
  }
  op_mods() {
    return clone(this.mods);
  }
  op_mod_reload(req: Obj) {
    const m = this.mod(req);
    m.state = "Loaded";
    m.error = null;
    return { ok: true, message: `reloaded ${m.id}`, affected: [m.id] };
  }
  op_mod_unload(req: Obj) {
    const m = this.mod(req);
    if (m.state !== "Loaded") return { ok: false, message: `${m.id} is not loaded`, affected: [] };
    m.state = "Unloaded";
    return { ok: true, message: `unloaded ${m.id}`, affected: [m.id] };
  }
  op_mod_load(req: Obj) {
    const folder = req.folder;
    if (typeof folder !== "string" || !folder || /[\\/]|\.\./.test(folder)) throw new OpError("folder must be a folder name under kiln/mods");
    const m = this.mods.find((x) => x.folder === folder);
    if (!m) return { ok: false, message: `no mod folder '${folder}'`, affected: [] };
    m.state = "Loaded";
    m.error = null;
    return { ok: true, message: `loaded ${m.id}`, affected: [m.id] };
  }
  op_mod_test(req: Obj) {
    const m = this.mods.find((x) => x.id === req.id);
    if (!m || m.state !== "Loaded") throw new OpError(`${String(req.id)} is not loaded`);
    const results = [
      { name: `${m.id}.Loads`, outcome: "Pass", message: null },
      { name: `${m.id}.ConfigRoundTrip`, outcome: "Pass", message: null },
      { name: `${m.id}.NeedsAPlayer`, outcome: "Skip", message: "no player in the world" },
    ];
    return { mod: m.id, version: m.version, ms: 412, passed: 2, failed: 0, skipped: 1, file: `kiln/logs/tests/${m.id}.json`, results };
  }
  op_crash_reports(req: Obj) {
    const reports: Any[] = this.fx.crashReports?.length ? this.fx.crashReports : this.fx.seed?.crashReports ?? [];
    if (typeof req.name === "string" && req.name) {
      const r = reports.find((x) => x.name === req.name);
      if (!r) throw new OpError(`no crash report '${req.name}'`);
      return { name: r.name, text: r.text ?? "" };
    }
    return reports.map(({ text: _t, ...r }) => r);
  }
  op_log_tail(req: Obj) {
    const n = req.lines === undefined ? 200 : req.lines;
    if (typeof n !== "number" || !Number.isInteger(n) || n < 1 || n > 5000) throw new OpError("lines: 1 to 5000");
    const file = typeof req.file === "string" ? req.file : "kiln";
    const base: string[] = file === "game" ? ["[I 11:16:01] [server] world loaded", "[I 11:16:02] [server] session online"] : this.r.log_tail?.lines ?? [];
    const lines = [...base, ...(file === "game" ? [] : this.log)].slice(-n);
    return { file: file === "game" ? "enshrouded_server.log" : "kiln.log", lines, size: lines.reduce((a, l) => a + l.length + 1, 0) };
  }
  op_admin_token_rotate() {
    return { rotated: true };
  }
}
