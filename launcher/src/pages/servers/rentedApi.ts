// Rented servers (AlphaNovaLight, 0.2.0-dev.31.33): the commands of launcher/src-tauri/src/commands/rented.rs and the
// shapes of kiln_manage::rented (spec, trust request, status, plan, backups), plus the pure parts the pages use (ports,
// what a change says, the form's checks). Until launcher/src/api/commands.ts carries them, these wrappers reach the
// backend as serverApi.ts's console ones do (Tauri invoke, else the mock layer).
import { invoke as tauriInvoke } from "@tauri-apps/api/core";
import * as api from "../../api/commands";
import type { LibraryRef, ServerAddPlan, ServerId, ServerInstance, ServerMod, ServerModTarget, ServerRemoveOptions, ServerSwitchOptions, TaskId } from "../../api/commands";

export type Protocol = "sftp" | "ftps-explicit" | "ftps-implicit" | "ftp";
export type Auth = { kind: "password" } | { kind: "key"; path: string };
export type PinKind = "ssh-host-key" | "tls-cert";

export interface Pin {
  kind: PinKind;
  fingerprint: string;
  what?: string | null;
  accepted: string;
}

export interface RentedSpec {
  host: string;
  port: number;
  protocol: Protocol;
  user: string;
  auth: Auth;
  dir: string;
  pin?: Pin | null;
  plainOk?: boolean;
  limitKib?: number;
  panelUrl?: string | null;
}

/** kiln_manage::rented::TrustRequest: `consent_required`'s `detail.trust`. */
export interface TrustRequest {
  kind: PinKind;
  fingerprint: string;
  what?: string | null;
  reason?: string | null;
  /** The fingerprint pinned before (a changed key). */
  was?: string | null;
}

export interface RentedTest {
  gameFolder: boolean;
  kiln: boolean;
  connection: string;
}

export type SecretPlace = "keyring" | "memory";

export interface RentedInfo {
  spec: RentedSpec;
  hasSecret: boolean;
  keyring: boolean;
  pending: RentedPlan | null;
}

export type Change =
  | { op: "add"; path: string; files: number; bytes: number }
  | { op: "replace"; path: string; files: number; bytes: number }
  | { op: "remove"; path: string; files: number }
  | { op: "move"; from: string; to: string }
  | { op: "switchOff"; path: string }
  | { op: "switchOn"; path: string };

export interface RentedPlan {
  format: number;
  id: string;
  server: ServerId;
  created: string;
  what: "add" | "remove" | "enable" | "disable" | "restore" | "kiln" | "change";
  title: string;
  changes: Change[];
  uploadBytes: number;
  uploadFiles: number;
  notes: string[];
}

export interface RentedStatus {
  id: ServerId;
  connection: string;
  kiln: { version: string; components: string[]; installer?: string | null; updated?: string | null } | null;
  /** whose dinput8.dll: "kiln", "none", "shroudforge", ... */
  loader: string;
  loaderVersion?: string | null;
  mods: ServerMod[];
  lastBoot?: string | null;
  kilnwarden?: string | null;
  kilnwardenUrl?: string | null;
  pulled: { files: number; fetched: number; bytes: number; removed: number; skipped?: string[] };
  leftovers: string[];
}

export interface RentedApplied {
  plan: RentedPlan;
  backup?: string | null;
  status: RentedStatus;
}

export interface RentedBackup {
  name: string;
  created: string;
  title: string;
  units: { path: string; present: boolean }[];
}

export type RentedRequest =
  | { kind: "add"; entries: LibraryRef[] }
  | { kind: "remove"; folder: string }
  /** (dev.32.25) `options`: the player's yes to switching off a mod that changes skill costs, or on one that changes
   *  characters (server_mod_enable's options) */
  | { kind: "enable"; folder: string; enabled: boolean; options?: ServerSwitchOptions }
  | { kind: "restore"; backup: string }
  /** (dev.32.25) The Mods page's change of several mods at once (a multi-select removal, Match a profile): removals first,
   *  then adds; what the player said yes to as server_mods_remove / server_mods_add's options. */
  | { kind: "change"; add: LibraryRef[]; remove: ServerModTarget[]; replaceByHand?: boolean; removeOptions?: ServerRemoveOptions; changesCharacters?: boolean };

async function callX<T>(cmd: string, args: Record<string, unknown>): Promise<T> {
  try {
    return api.isTauri() ? await tauriInvoke<T>(cmd, args) : await (await api.loadMock()).mockInvoke<T>(cmd, args);
  } catch (e) {
    throw api.toKilnError(e);
  }
}

export const rentedTest = (spec: RentedSpec, secret: string | null, serverId: ServerId | null = null) => callX<RentedTest>("rented_test", { spec, secret, serverId });
export const rentedAdd = (name: string, spec: RentedSpec, secret: string, remember: boolean) =>
  callX<{ server: ServerInstance; secret: SecretPlace }>("rented_add", { name, spec, secret, remember });
export const rentedUpdate = (serverId: ServerId, name: string | null, spec: RentedSpec, secret: string | null, remember: boolean) =>
  callX<{ server: ServerInstance; secret: SecretPlace }>("rented_update", { serverId, name, spec, secret, remember });
export const rentedGet = (serverId: ServerId) => callX<RentedInfo>("rented_get", { serverId });
export const rentedSecret = (serverId: ServerId, secret: string, remember: boolean) => callX<SecretPlace>("rented_secret", { serverId, secret, remember });
export const rentedTrust = (serverId: ServerId, trust: TrustRequest) => callX<RentedSpec>("rented_trust", { serverId, trust });
/** Task result: RentedStatus. */
export const rentedStatus = (serverId: ServerId) => callX<TaskId>("rented_status", { serverId });
/** Task result: RentedPlan (nothing on the server changes). */
export const rentedPlan = (serverId: ServerId, request: RentedRequest) => callX<TaskId>("rented_plan", { serverId, request });
/** Task result: RentedPlan for Kiln `version`. */
export const rentedKilnPlan = (serverId: ServerId, version: string) => callX<TaskId>("rented_kiln_plan", { serverId, version });
/** Task result: ServerAddPlan (a drop, step 1). */
export const rentedDropPlan = (serverId: ServerId, paths: string[]) => callX<TaskId>("rented_drop_plan", { serverId, paths });
/** Task result: RentedApplied (mods) or RentedStatus (Kiln). */
export const rentedApply = (serverId: ServerId, planId: string) => callX<TaskId>("rented_apply", { serverId, planId });
export const rentedDiscard = (serverId: ServerId) => callX<null>("rented_discard", { serverId });
export const rentedBackups = (serverId: ServerId) => callX<RentedBackup[]>("rented_backups", { serverId });

export const rk = {
  info: (id: ServerId) => ["rented_get", id] as const,
  status: (id: ServerId) => ["rented_status", id] as const,
  backups: (id: ServerId) => ["rented_backups", id] as const,
};

export type { ServerAddPlan };

// ---------------------------------------------------------------- pure parts (unit/rented.test.ts)

export const PROTOCOLS: Protocol[] = ["sftp", "ftps-explicit", "ftps-implicit", "ftp"];

export function defaultPort(p: Protocol): number {
  return p === "sftp" ? 22 : p === "ftps-implicit" ? 990 : 21;
}

/** The port to show after a protocol change: the new default, unless the player typed one of their own. */
export function portAfter(from: Protocol, to: Protocol, port: number): number {
  return port === defaultPort(from) ? defaultPort(to) : port;
}

export interface LinkForm {
  name: string;
  protocol: Protocol;
  host: string;
  port: number;
  user: string;
  useKey: boolean;
  keyPath: string;
  secret: string;
  dir: string;
  plainOk: boolean;
  limitKib: number;
  panelUrl: string;
}

export type FormProblem = "name" | "host" | "port" | "user" | "secret" | "key" | "dir" | "plain" | "panel";

/** What keeps the form from being sent (the backend checks again). `editing`: an empty password keeps the kept one. */
export function formProblems(f: LinkForm, editing = false): FormProblem[] {
  const out: FormProblem[] = [];
  if (!f.name.trim() || f.name.trim().length > 64) out.push("name");
  const h = f.host.trim();
  if (!h || h !== f.host || h.startsWith("-") || /[\s/\\@?#]/.test(h)) out.push("host");
  if (!Number.isInteger(f.port) || f.port < 1 || f.port > 65535) out.push("port");
  if (!f.user || /[\r\n]/.test(f.user)) out.push("user");
  if (f.useKey && f.protocol === "sftp") {
    if (!f.keyPath.trim()) out.push("key");
  } else if (!f.secret && !editing) out.push("secret");
  // eslint-disable-next-line no-control-regex
  if (f.dir.includes("\\") || /[\u0000-\u001f]/.test(f.dir) || f.dir.split("/").some((s) => s === ".." || s.includes(":"))) out.push("dir");
  if (f.protocol === "ftp" && !f.plainOk) out.push("plain");
  if (f.panelUrl.trim() && !/^https?:\/\/\S+$/.test(f.panelUrl.trim())) out.push("panel");
  return [...new Set(out)];
}

export function specOf(f: LinkForm, pin: Pin | null = null): RentedSpec {
  return {
    host: f.host.trim(), port: f.port, protocol: f.protocol, user: f.user,
    auth: f.useKey && f.protocol === "sftp" ? { kind: "key", path: f.keyPath.trim() } : { kind: "password" },
    dir: f.dir.trim() || "/", pin, plainOk: f.protocol === "ftp" && f.plainOk, limitKib: Math.max(0, Math.floor(f.limitKib || 0)),
    panelUrl: f.panelUrl.trim() || null,
  };
}

export function formOf(name: string, s: RentedSpec): LinkForm {
  return {
    name, protocol: s.protocol, host: s.host, port: s.port, user: s.user, useKey: s.auth.kind === "key", keyPath: s.auth.kind === "key" ? s.auth.path : "",
    secret: "", dir: s.dir, plainOk: !!s.plainOk, limitKib: s.limitKib ?? 0, panelUrl: s.panelUrl ?? "",
  };
}

/** The trust request in a `consent_required` error, if it is one. */
export function trustOf(e: unknown): TrustRequest | null {
  const k = e as { code?: string; detail?: { trust?: TrustRequest } } | null;
  return k?.code === "consent_required" && k.detail?.trust?.fingerprint ? k.detail.trust : null;
}

/** A failure of the connection itself (no answer in time, or it broke off), the one "could not reach the server" is
 *  the right title for (0.2.0-dev.32.18). Anything the server did answer (a refused file, a change that did not finish,
 *  a missing folder) gets the title of what was being done instead: reading, planning, writing. */
export function unreachable(e: unknown): boolean {
  const c = (e as { code?: string } | null)?.code;
  return c === "network" || c === "timeout";
}

/** A command that needs the password the launcher does not keep. */
export function needsSecret(e: unknown): boolean {
  const k = e as { code?: string; detail?: { needSecret?: boolean } } | null;
  return k?.code === "auth_failed" && !!k.detail?.needSecret;
}

/** The place a change touches, for its row. */
export function changePath(c: Change): string {
  return c.op === "move" ? `${c.from} → ${c.to}` : c.path;
}

/** How many changes of each kind (the plan's summary line). */
export function changeCounts(cs: Change[]): Record<"add" | "replace" | "remove" | "move" | "switch", number> {
  const n = { add: 0, replace: 0, remove: 0, move: 0, switch: 0 };
  for (const c of cs) {
    if (c.op === "switchOff" || c.op === "switchOn") n.switch++;
    else n[c.op]++;
  }
  return n;
}

/** The plan needs the "stopped in the host's panel" yes before it is written (Kiln, native and engine mods). */
export function needsStopped(p: RentedPlan): boolean {
  if (p.what === "kiln") return true;
  return p.changes.some((c) => [changePath(c)].some((x) => x.startsWith("kiln/native/") || x.startsWith("mods/") || x.includes("kiln/disabled/")));
}

/** The newest runtime bundle for servers, and whether it differs from what the server has. */
export function kilnOffer(bundles: { version: string; sides: string[] }[] | undefined, there: string | null): { version: string; update: boolean } | null {
  const b = (bundles ?? []).find((x) => x.sides.includes("server"));
  if (!b) return null;
  return { version: b.version, update: !!there && there !== b.version };
}
