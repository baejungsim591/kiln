// Result shapes of Kiln.Admin's ops (mods/Kiln.Admin/Ops*.cs is the source of truth).
import type { AdminPos, KapRestart } from "../api/admin";

export interface AdminInfo {
  admin: string;
  kiln: string;
  api: string;
  protocol: string;
  transports: string[];
  endpoint: { host: string; port: number } | null;
  server: { id?: string | null; name?: string | null };
  uptimeS: number;
  connections: number;
  bridge?: string;
  ops: string[];
  topics: string[];
  /** since 0.2.0-dev.30.9 */
  restart?: KapRestart & { request: RestartRequest | null };
}

// restart (server_restart, server_restart_cancel; admin-protocol.md section 11)
export interface RestartRequest {
  state: "counting" | "saving" | "stopping" | "failed" | "canceled";
  by: string;
  requested: string;
  secondsLeft: number;
  message: string | null;
  error: string | null;
  /** how the stop was raised (e.g. "kernelbase.dll!CtrlRoutine") */
  via: string | null;
  restart: KapRestart;
}

// one-time login (login_mint, login_redeem; KAP only)
export interface LoginMintResult {
  secret: string;
  consumer: string;
  expiresAt: string;
  ttlS: number;
}
export interface LoginRedeemResult {
  role: "owner";
  consumer: string;
  label: string | null;
  mintedBy: string;
  mintedAt: string;
}

/** The "metrics" topic's push data (every 2 s to subscribers). */
export interface AdminMetrics {
  /** Unix ms at the window's end */
  at: number;
  windowS: number;
  steps: number;
  stepsPerS: number;
  /** from one step's start to the next */
  frameMs: { avg: number; p95: number; max: number };
  /** one step itself (Pre to Post); null when none finished in the window */
  tickMs: { avg: number; p95: number; max: number } | null;
  memory: { workingSet: number; managedHeap: number };
  /** percent: 100 = one core; null on the first push */
  cpu: { percent: number | null; cores: number };
  gcPauseMs: number;
  players: number | null;
}

export interface StatusResult {
  kiln: string;
  features: Record<string, boolean>;
  ops: string[];
}

// world
export interface EnemyNear {
  entity: number;
  pos: AdminPos;
  guid?: string;
  name?: string;
}
export interface EnemiesResult {
  near: EnemyNear[];
  catalog: { guid: string; name: string; seen: number }[];
  total: number;
}
export interface TeleportResult {
  entity: number;
  to: AdminPos;
  method: string;
  position: AdminPos;
  distance: number;
  steps: number;
  flags: string;
}

// items
export interface InventorySlot {
  item: number;
  count: number;
  pide?: number;
  level?: number;
  rarity?: string | null;
  equipped?: boolean;
  name?: string;
}
export interface InventoryResult {
  inventories: { link: number; entity: number; category: string; slots: InventorySlot[] }[];
  generic: number;
  available: number;
}
export interface GiveResult {
  given: number;
  requested: number;
  stacks: number;
  status: string;
}
export interface ItemHit {
  id: number;
  /** What players see (a mod item's display name on a current Kiln.Admin). */
  name: string;
  /** The game's debug name (a current Kiln.Admin sends it). */
  debug?: string;
  gear: boolean;
  // since 0.2.0-dev.31.34 (an older Kiln.Admin leaves them out):
  /** The game's item category ("Weapons", "Materials", ...); a number as text for one Kiln has no name for. */
  category?: string;
  /** "Common" ... "Legendary" (a number as text for one Kiln has no name for). */
  rarity?: string;
  maxStack?: number;
  /** The levels the item rolls at (gear). */
  levelMin?: number;
  levelMax?: number;
  blueprint?: boolean;
}

// spawn
export interface SpawnResult {
  spawned: number;
  failed: number;
  reason: string | null;
  /** What was applied (null: the game's own); absent from a Kiln.Admin from before level, health and damage were taken. */
  level?: number | null;
  health?: number | null;
  damage?: number | null;
}

// settings / time
export interface SettingsGet {
  values: Record<string, number | boolean | string | null>;
  write_supported: boolean;
  /** The game's own range of each numeric setting (durations in nanoseconds, as the values); Kiln.Admin since 0.2.0-dev.32.
   * settings_set keeps an operator inside it, so the sliders follow it. */
  ranges?: Record<string, { min: number; max: number }>;
}
export interface SettingsSet {
  path: string;
  before: number | boolean | string | null;
  after: number | boolean | string | null;
}
export interface TimeState {
  hours: number;
  clock: string;
  day: boolean;
  dayMinutes: number;
  nightMinutes: number;
  weather: boolean;
}

// combat
export interface HealthResult {
  entity: number;
  health: number;
  healthMax: number;
  dead: boolean;
  god: boolean;
}

// saves
export interface SaveStatus {
  state: string | null;
  world: string | null;
  revision: number | null;
  lastSaved: string | null;
  autosaveSeconds: number | null;
  lastReason: string | null;
  written: number | null;
  failed: number | null;
  dataGeneration: number | null;
  dataMatch: string | null;
  pendingRestore: string | null;
}
export interface BackupInfo {
  name: string;
  folder: string;
  created: string;
  world: string | null;
  revision: number | null;
  bytes: number;
  files: number;
  dataBundles: number;
  reason: string;
}

// gameplay
export interface Zone {
  name: string;
  id: number;
  active: boolean;
  pos: AdminPos;
  radius: number;
  deny: string[];
  owners: string[];
  allowAdmins: boolean;
}
export interface GameplayHookRow { state: "idle" | "waiting" | "installed" | "refused" | "unknown"; reason: string }
export interface GameplayStatus {
  hookGroups?: Partial<Record<"build" | "terraform" | "spawn", GameplayHookRow>>;
  available: boolean;
  intercept?: boolean;
  craftHook?: boolean;
  buildHooks?: boolean;
  terraformHook?: boolean;
  spawnHook?: boolean;
  zones?: number;
  denied?: number;
  canceled?: number;
  /** the zone effects this Kiln.Admin has ("heal", "calm"; 0.2.0-dev.32.1): a client shows a zone's heal and
   *  calm switches only when listed. Absent on an older Kiln.Admin */
  zoneEffects?: string[];
  /** the zone shapes zones_add takes ("sphere", "box"; 0.2.0-dev.32.3): a client offers a box only when "box" is
   *  listed. Absent on an older Kiln.Admin */
  zoneShapes?: string[];
  /** calm zones work here now (Combat.Shelter behind the combat.shelter capability) */
  calmActive?: boolean;
  /** why not, when calmActive is false */
  calmReason?: string | null;
}

// content
export type ContentKind = "items" | "recipes" | "loot" | "drops";
export interface ContentStatus {
  ready: boolean;
  items: number;
  recipes: number;
  loot: number;
  drops: number;
  packs: number;
  errors: number;
  conflicts: number;
  changed: number;
  stackGuard: boolean;
  generation: number;
  detail: string;
}
export interface ContentField {
  path: string;
  type: string;
  valueType: string;
  writable: boolean;
  enumKind: "plain" | "enum" | "flags" | string;
  options?: string[];
  value?: string;
  original?: string;
  changed?: boolean;
  error?: string;
}
export interface ContentHit {
  id: string;
  name: string;
  modified: boolean;
}
export interface RecipeStack {
  /** the item's id as `0x` hex */
  item: string;
  /** the item's debug name */
  name?: string | null;
  count: number;
  category?: string;
  // since 0.2.0-dev.31.35 (an older Kiln.Admin leaves them out):
  /** the item's number */
  id?: number;
  /** what players call the item (left out where nobody has a name for it) */
  display?: string | null;
}
export interface ContentEntry {
  kind: ContentKind;
  id: string;
  name: string;
  guid: string;
  modified: boolean;
  fields: ContentField[];
  inputs?: RecipeStack[];
  outputs?: RecipeStack[];
  stacks?: { index: number; item: string; name?: string | null; id?: number; display?: string | null; countMin: number; countMax: number; chance: number; weight: number; group: number }[];
  // since 0.2.0-dev.31.35: what the entry is to a player (an item or its loot data: the item; a recipe: what it makes)
  /** the name players see (left out where nobody has one: never the debug name) */
  display?: string | null;
  /** that item's number and debug name (its icon's key) */
  item?: number | null;
  icon?: string | null;
  rarity?: string | null;
  category?: string | null;
  gear?: boolean;
}
export interface ContentValue {
  value: string;
  original: string;
  reset?: boolean;
}
export interface PackReport {
  packs?: { file: string; applied: number; errors?: string[]; warnings?: string[] }[];
  conflicts?: { field: string; winner: string; winnerValue: string; loser: string; loserValue: string }[];
  skipped?: string[];
  [key: string]: unknown;
}

// configs
export interface ConfigEntry {
  path: string;
  type: string;
  comment?: string | null;
  default: unknown;
  value: unknown;
  fileValue?: unknown;
  fromServer?: boolean;
  requiresRestart?: boolean;
  synced?: boolean;
  min?: number;
  max?: number;
  /** [Range(min, max, step)]: slider step (editor metadata only). */
  step?: number;
  /** [Range(..., SoftMin = true)]: min ends the slider only, lower values are allowed. */
  softMin?: boolean;
  /** [Range(..., SoftMax = true)]: max ends the slider only, higher values are allowed. */
  softMax?: boolean;
  options?: string[];
}
export interface ConfigFile {
  id: string;
  mod: string;
  kind: string;
  file: string;
  loadedAt?: string | null;
  error?: string | null;
  warnings: string[];
  sections: { path: string; comment?: string | null; synced?: boolean }[];
  entries: ConfigEntry[];
}

// permissions
export interface PermGroup {
  admin?: boolean;
  inherits?: string[];
  nodes?: string[];
}
export interface PermissionsModel {
  file?: string;
  defaultGroup: string;
  kickBanIsAdmin?: boolean;
  groups: Record<string, PermGroup>;
  players?: Record<string, { name?: string | null; groups: string[]; nodes: string[] }>;
  userGroups?: Record<string, string[]>;
  /** a game user-group id (as text) to the server user group's name, from permissions.json "userGroupIds" */
  userGroupIds?: Record<string, string>;
  serverUserGroups?: { name: string; rights: string }[];
  nodes?: { node: string; level: string; description?: string; owner?: string }[];
  [key: string]: unknown;
}
export interface PermissionCheck {
  allowed: boolean;
  node: string;
  level: string;
  rule: string | null;
  from: string | null;
  groups: string[];
}

// commands
export interface CommandInfo {
  name: string;
  aliases?: string[];
  usage?: string;
  description?: string;
  /** the owning mod's id ("kiln" for Kiln's own) */
  owner?: string;
  node?: string;
  /** the command's level: everyone, admin or console */
  permission?: string;
  typed?: boolean;
  usageLines?: string[];
  tree?: CommandNode;
}
/** A node of a typed command's tree; the form fields are since 0.2.0-dev.30.9 (admin-protocol.md section 11). */
export interface CommandNode {
  kind?: "literal" | "argument" | string;
  name?: string;
  executable?: boolean;
  description?: string;
  aliases?: string[];
  /** a subcommand's own permission node, and its level */
  permission?: string;
  level?: "everyone" | "admin" | "console" | string;
  /** argument: the line may end before it */
  optional?: boolean;
  /** argument: the value used when it is left out */
  default?: number | boolean | string | null;
  type?: string;
  describe?: string;
  options?: string[];
  min?: number;
  max?: number;
  /** duration: "s", time: "h" */
  unit?: string;
  greedy?: boolean;
  quotable?: boolean;
  many?: boolean;
  selectors?: string[];
  relative?: boolean;
  children?: CommandNode[];
}
export interface CompleteResult {
  start: number;
  suggestions: string[];
}
export interface CommandRunResult {
  name: string;
  found: boolean;
  ok: boolean;
  denied: boolean;
  canceled: boolean;
  parseError: boolean | string | null;
  error: string | null;
  output: string[];
  /** the source it ran as ("dashboard", or the request's source); since 0.2.0-dev.30.9 */
  source?: string;
}

// mods
export interface KilnMod {
  id: string;
  name: string;
  version: string;
  side: string;
  state: "Loaded" | "Failed" | "Disabled" | "Unloaded" | "Skipped" | "Pending" | string;
  error?: string | null;
  loadIndex: number;
  advanced?: boolean | null;
  folder?: string | null;
  description?: string | null;
  authors?: string[];
  dependencies?: string[];
  preMsPerStep?: number;
  postMsPerStep?: number;
  maxMs?: number;
  faults?: number;
  lastFault?: string | null;
}
export interface ModOpResult {
  ok: boolean;
  message: string;
  affected: string[];
}
export interface TestReport {
  mod: string;
  version: string;
  ms: number;
  passed: number;
  failed: number;
  skipped: number;
  file?: string;
  results: { name: string; outcome: "Pass" | "Fail" | "Timeout" | "Skip" | string; message?: string | null }[];
}
export interface CrashReportInfo {
  name: string;
  bytes: number;
  time: string;
}
export interface LogTail {
  file: string;
  lines: string[];
  size: number;
}

// restart: server_restart's arguments (admin-protocol.md section 11)
export interface ServerRestartArgs {
  /** 0 to 3600, default 60 */
  seconds?: number;
  /** one line, at most 200 characters: added to the notices of a minute or more */
  message?: string;
  /** at most 120 characters; default the KAP client's name */
  by?: string;
}

// staged mod and Kiln updates (update_list, update_stage, update_cancel, update_rollback; 0.2.0-dev.30.9,
// admin-protocol.md section 8, docs/kiln/staged-updates.md). `unit` is "kiln" or "mod.<folder>".
/** A staged change as update_list and update_stage show it. */
export interface StagedSummary {
  version: string | null;
  from: string | null;
  staged: string | null;
  by: string | null;
  label: string | null;
  /** how many files */
  files: number;
  bytes: number;
  /** files a Kiln update removes (null for a mod) */
  remove: number | null;
}
export interface UpdateUnit {
  unit: string;
  kind: "kiln" | "mod";
  folder: string | null;
  id: string | null;
  current: { version: string } | null;
  staged: StagedSummary | null;
  /** the kept version a rollback puts back ("" = it was not installed) */
  previous: { version: string | null; replacedBy: string | null; kept: string | null; reason: "update" | "rollback" | "auto-rollback" | string | null } | null;
  rollback: { requested: string | null; by: string | null } | null;
  /** the verdict on an update applied at a start: pending, loading, failed (a mod); applied, booting (Kiln) */
  probation: { state: string | null; version: string | null; error: string | null } | null;
  /** a change waits for the next start to finish it */
  open: boolean;
}
/** One record per change or refusal (kiln/staged/results/<id>.json). */
export interface UpdateResultRecord {
  format: number;
  id: string;
  unit: string;
  op: "update" | "rollback" | "auto-rollback" | string;
  ok: boolean;
  version: string | null;
  from: string | null;
  error?: string | null;
  note?: string | null;
  finished: string;
  /** what applied it: proxy (Kiln) or core (a mod) */
  by: "proxy" | "core" | string;
  kiln: string | null;
  pid: number | null;
}
export interface UpdateList {
  units: UpdateUnit[];
  /** the newest 20 */
  results: UpdateResultRecord[];
  /** the folder sources must sit in (kiln/staged/incoming) */
  incoming: string;
}
export interface UpdateStageArgs {
  kind: "mod" | "kiln";
  /** a folder under kiln/staged/incoming: a name there or a full path; copied, never moved */
  source: string;
  /** mod: must match its kiln.mod.json */
  id?: string;
  /** mod: default the kiln/mods folder that holds that id now, else the id */
  folder?: string;
  /** the caller's list from the archive it checked; the source must match it exactly */
  files?: { path: string; sha256: string }[];
  label?: string;
  /** kiln: the bundle zip's, for the receipt */
  sha256?: string;
  /** who asked (at most 120 characters; default "kiln-admin") */
  by?: string;
}
export interface UpdateStageResult {
  unit: string;
  staged: StagedSummary;
  note: string;
}
export interface UpdateCancelResult {
  unit: string;
  canceled: ("update" | "rollback")[];
}
export interface UpdateRollbackResult {
  unit: string;
  requested: true;
  /** the kept version; "" when it was not installed before (the rollback removes it) */
  to: string;
  from: string;
  note: string;
}

// Kilnwarden's deck-out (0.2.0-dev.31.33; catalog.ts KILNWARDEN_ONLY_OPS). Ops.Stats.cs and Ops.Tally.cs.
/** server_stats: every part but the versions and the player count may be null (the server could not read it). */
export interface ServerStats {
  /** ISO 8601, UTC */
  startedAt: string | null;
  uptimeSeconds: number;
  kilnVersion: string;
  /** the mod API version this Kiln serves */
  apiVersion: string;
  /** Steam's build id of the game the server runs */
  gameBuild: string | null;
  /** the server's configured player slots */
  slots: number | null;
  players: number;
  entities: number | null;
  saveBytes: number | null;
  /** the world file's name (no folder) */
  worldFile: string | null;
  /** ISO 8601, UTC */
  lastSaved: string | null;
  autosaveSeconds: number | null;
  saveState: string | null;
}

/** One player's row of the combat tally (combat_tally, topic "tally"); damage in health points. */
export interface TallyRow {
  steamId: string;
  name: string;
  dealtCreatures: number;
  dealtPlayers: number;
  taken: number;
  /** creatures killed (the killing blow was theirs) */
  kills: number;
  playerKills: number;
  deaths: number;
  /** unix seconds the counting began (the last reset) */
  since: number;
}

/** The "tally" topic's push. */
export interface TallyTopic {
  /** unix milliseconds */
  at: number;
  since: number;
  rows: TallyRow[];
}

/** The "metrics" topic's push (Metrics.cs; every 2 s while somebody listens): one window's frame and tick times, the process's
 *  memory and CPU. `p50` is there from 0.2.0-dev.31.33; an older Kiln.Admin has avg, p95 and max only. */
export interface MetricsPush {
  /** unix milliseconds the window ended */
  at: number;
  windowS: number;
  steps: number;
  stepsPerS: number;
  frameMs: StepMs;
  /** null: no tick sample in the window */
  tickMs: StepMs | null;
  memory: { workingSet: number; managedHeap: number };
  cpu: { percent: number | null; cores: number };
  gcPauseMs: number;
  players: number | null;
}
export interface StepMs {
  avg: number;
  p50?: number;
  p95: number;
  max: number;
}
