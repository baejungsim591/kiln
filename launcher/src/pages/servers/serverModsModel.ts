// The server Mods page's two panes (owner 12-06: "a simple 'add from library' where you can drag mods in and out and
// manage them", 0.2.0-dev.32.25): what the Library pane says of each entry against the server's mods, where a server mod
// is, what the backend asks before a change (consent_required's detail), and what "Match a profile" starts ticked.
// Pure, for the unit tests (unit/server-mods-panes.test.ts); the panes are ServerModsPanes.tsx.
import type { LibraryEntry, LibraryRef, LibraryVersion, MatchPlan, MatchRemoval, ModEffects, ModKind, ServerAddItem, ServerMod, ServerModTarget } from "../../api/commands";
import { currentLanguage, lookupOrder, type TFunction } from "../../i18n";
import { normalizeTag } from "../../i18n/format";
import { defaultVersion } from "../../shell/mods";

/** Kiln's own admin mod: it comes and goes with Kiln (the backend refuses to remove or switch it off). */
export const ADMIN_ID = "kiln-admin";

/** The kinds a server folder takes (kiln_manage::server::control::server_kinds: Kiln, native, and the engines with a
 *  server folder); the backend says why for the others. */
export const SERVER_KINDS: readonly ModKind[] = ["kiln", "native", "eml", "shroudforge", "set", "greeneye", "flame", "shroudtopia", "enshwick", "shroudlink", "ember"];
/** Kinds made for the game client only: a server never needs them. */
const CLIENT_KINDS: readonly ModKind[] = ["dllmod"];

/** A server mod's key in the panes (kind and folder: a folder and a .kiln of one id are two rows). */
export const modKey = (m: Pick<ServerMod, "kind" | "folder">) => `${m.kind ?? "kiln"}:${m.folder}`;
export const entryKey = (e: Pick<LibraryEntry, "kind" | "id">) => `${e.kind}:${e.id}`;
export const isPackage = (folder: string) => /\.kiln$/i.test(folder);

/** The page's name for a server mod: its manifest's name, else its id. */
export const modName = (m: Pick<ServerMod, "name" | "id">) => m.name || m.id;

/** Where a server mod is, relative to the server folder (the backend's `path`; an older backend: from its kind). */
export function modPath(m: Pick<ServerMod, "path" | "kind" | "folder" | "enabled">): string {
  if (m.path) return m.path;
  const kind = m.kind ?? "kiln";
  if (kind === "kiln") return isPackage(m.folder) && !m.enabled ? `kiln/disabled/kiln/${m.folder}` : `kiln/mods/${m.folder}`;
  if (kind === "native") return `kiln/native/${m.folder}`;
  return m.enabled ? m.folder : `kiln/disabled/${kind}/${m.folder}`;
}

/** A path inside the server folder, joined the way the folder's own paths are written (`\` on Windows). */
export function joinPath(dir: string, rel: string): string {
  const win = /^[A-Za-z]:[\\/]|^\\\\/.test(dir) || (dir.includes("\\") && !dir.includes("/"));
  const sep = win ? "\\" : "/";
  return dir.replace(/[\\/]+$/, "") + sep + (win ? rel.replace(/\//g, "\\") : rel);
}

export const targetOf = (m: Pick<ServerMod, "kind" | "folder">): ServerModTarget => ({ kind: m.kind ?? "kiln", folder: m.folder });

/** Kiln's own admin mod (a folder or a .kiln): the page never removes it or switches it off. */
export const isAdmin = (m: Pick<ServerMod, "id" | "kind" | "folder">) =>
  (m.kind ?? "kiln") === "kiln" && (m.id.toLowerCase() === ADMIN_ID || m.folder.replace(/\.kiln$/i, "").toLowerCase() === ADMIN_ID);

/** The folder + .kiln of one id: the package Kiln does not load (the folder wins), with the folder that beats it. */
export function packageConflicts(mods: ServerMod[]): { pkg: ServerMod; folder: ServerMod | null }[] {
  return mods.filter((m) => m.folderConflict).map((pkg) => ({
    pkg, folder: mods.find((f) => f !== pkg && f.id === pkg.id && (f.kind ?? "kiln") === "kiln" && !isPackage(f.folder)) ?? null,
  }));
}

/** What a Library entry is against this server. */
export type LibraryState =
  /** a server takes it, not there yet */
  | "add"
  /** there at this version */
  | "same"
  /** there at another version */
  | "other"
  /** made for the game client only (its side, or its kind) */
  | "notNeeded";

export interface LibraryRow {
  entry: LibraryEntry;
  /** The version the row adds (the server's best fit). */
  version: LibraryVersion | null;
  /** The copies of it on the server (a folder and a .kiln of one id are two). */
  onServer: ServerMod[];
  state: LibraryState;
}

/** The Library pane's rows: entries a server takes and client-only ones (marked), by name, `q` matching name or id.
 *  Other kinds (plugins, EMF, XHL) never go on a server from here and are left out. */
export function libraryRows(library: LibraryEntry[], server: ServerMod[], q = ""): LibraryRow[] {
  const needle = q.trim().toLowerCase();
  const rows: LibraryRow[] = [];
  for (const entry of library) {
    const takes = SERVER_KINDS.includes(entry.kind);
    if (!takes && !CLIENT_KINDS.includes(entry.kind)) continue;
    if (needle && !`${entry.name} ${entry.id}`.toLowerCase().includes(needle)) continue;
    const version = defaultVersion(entry, "server") ?? entry.versions[0] ?? null;
    const onServer = server.filter((m) => (m.kind ?? "kiln") === entry.kind && m.id === entry.id);
    const clientOnly = !takes || (!!version && version.side === "client");
    const there = onServer.find((m) => m.source?.hash === version?.hash || m.version === version?.version);
    const state: LibraryState = clientOnly ? "notNeeded" : !onServer.length ? "add" : there ? "same" : "other";
    rows.push({ entry, version, onServer, state });
  }
  const rank = (r: LibraryRow) => (r.state === "notNeeded" ? 1 : 0);
  return rows.sort((a, b) => rank(a) - rank(b) || a.entry.name.localeCompare(b.entry.name, undefined, { sensitivity: "base" }));
}

/** The Library ref of one version of an entry. */
export const refOf = (e: Pick<LibraryEntry, "kind" | "id">, v: Pick<LibraryVersion, "version" | "hash">): LibraryRef => ({ kind: e.kind, id: e.id, version: v.version, hash: v.hash });

/** The Library entry of a server mod (its kind and id), for Update to… */
export const entryOf = (library: LibraryEntry[], m: Pick<ServerMod, "kind" | "id">) =>
  library.find((e) => e.kind === (m.kind ?? "kiln") && e.id === m.id) ?? null;

/** The versions Update to… offers: the Library's, newest first, kept ones last, the server's own marked. */
export function updateChoices(entry: LibraryEntry | null, m: Pick<ServerMod, "version" | "source">): { version: LibraryVersion; current: boolean }[] {
  return (entry?.versions ?? []).map((v) => ({ version: v, current: m.source ? m.source.hash === v.hash : m.version === v.version }));
}

/** A mod that changes characters or the world when players join, as an ask names it: the mod's words (`what`, English),
 *  its other languages (`whatIn`) and whether its manifest says the world, not characters (`world`). */
export interface JoinAsk {
  id: string;
  name: string;
  what: string;
  whatIn?: Record<string, string> | null;
  world?: boolean | null;
}

/** What a mod says it does when players join, in the language shown (0.2.0-dev.32.27): its own text for that language
 *  (as the launcher falls back: "pt-BR", then "pt"), else the English one. */
export function joinText(what: string, whatIn?: Record<string, string> | null, language: string = currentLanguage()): string {
  if (whatIn) {
    const own = new Map(Object.entries(whatIn).map(([tag, text]) => [normalizeTag(tag), text]));
    for (const tag of lookupOrder(language)) {
      const hit = own.get(tag);
      if (hit) return hit;
    }
  }
  return what;
}

/** A mod's effects as the ask names it (kiln_manage::server::effects::ModEffects::ask_item's shape). */
export const joinAsk = (id: string, name: string, fx: ModEffects): JoinAsk =>
  ({ id, name, what: fx.changesCharacters ?? "", whatIn: fx.changesCharactersIn, world: fx.changesWorldOnly });

/** The heading of the warning about a mod that changes characters, or only the world, when players join. */
export const joinTitle = (t: TFunction, name: string, world?: boolean | null) =>
  world ? t("servers.mods.ask.worldTitle", { name }) : t("servers.mods.ask.charsTitle", { name });
/** The line under it. */
export const joinHint = (t: TFunction, world?: boolean | null) =>
  world ? t("servers.mods.ask.worldText") : t("servers.mods.ask.charsText");

/** What the backend asked before a change (`consent_required`'s detail): copies put there by hand, mods that change
 *  skill costs (a removal), mods that change characters or the world when players join (an add). Null: not such an ask. */
export interface ModsAsk {
  byHand: string[];
  skillCosts: { id: string; name: string; where: string[] }[];
  changesCharacters: JoinAsk[];
}
export function askOf(e: unknown): ModsAsk | null {
  const k = e as { code?: string; detail?: { byHand?: unknown; skillCosts?: unknown; changesCharacters?: unknown } } | null;
  if (k?.code !== "consent_required" || !k.detail || typeof k.detail !== "object") return null;
  const d = k.detail;
  if (!("byHand" in d) && !("skillCosts" in d) && !("changesCharacters" in d)) return null;
  return {
    byHand: Array.isArray(d.byHand) ? d.byHand.map(String) : [],
    skillCosts: Array.isArray(d.skillCosts) ? (d.skillCosts as ModsAsk["skillCosts"]) : [],
    changesCharacters: Array.isArray(d.changesCharacters) ? (d.changesCharacters as ModsAsk["changesCharacters"]) : [],
  };
}

/** The asks a list of server mods brings before a removal (known from the list, before the backend's own check). */
export function removalAsk(mods: ServerMod[]): ModsAsk {
  return {
    byHand: mods.filter((m) => !m.source).map(modName),
    skillCosts: mods.filter((m) => m.effects?.skillCosts?.length).map((m) => ({ id: m.id, name: modName(m), where: m.effects!.skillCosts! })),
    changesCharacters: [],
  };
}

/** The asks of an add, from its check (server_mods_check's items). */
export function addAsk(items: ServerAddItem[]): ModsAsk {
  const go = items.filter((i) => i.action === "new" || i.action === "update");
  return {
    byHand: go.filter((i) => i.byHand).map((i) => i.name),
    skillCosts: [],
    changesCharacters: go.filter((i) => i.effects?.changesCharacters).map((i) => joinAsk(i.entry.id, i.name, i.effects!)),
  };
}

export const askEmpty = (a: ModsAsk | null) => !a || (!a.byHand.length && !a.skillCosts.length && !a.changesCharacters.length);

/** "Match a profile": a removal starts ticked unless the mod is a server-only one (profiles rarely list Kilnwarden) or
 *  changes skill costs (players' trees reset at their next join: owner's server, 12-06); an add starts ticked unless it
 *  changes characters when players join. The player ticks the rest. */
export const removalDefault = (m: MatchRemoval) => !m.serverOnly && !m.effects?.skillCosts?.length;
export const addDefault = (i: ServerAddItem) => !i.effects?.changesCharacters;

/** The keys of a match plan's rows (adds by entry, removals by kind and folder). */
export const addKey = (i: ServerAddItem) => `add:${i.entry.kind}:${i.entry.id}`;
export const removalKey = (m: MatchRemoval) => `remove:${m.kind}:${m.folder}`;
export function matchDefaults(plan: MatchPlan): Set<string> {
  return new Set([...plan.add.filter(addDefault).map(addKey), ...plan.remove.filter(removalDefault).map(removalKey)]);
}

/** What a ticked match plan does: the entries that go in, the mods that come off. */
export function matchChoice(plan: MatchPlan, ticked: Set<string>): { add: LibraryRef[]; addItems: ServerAddItem[]; remove: ServerModTarget[]; removals: MatchRemoval[] } {
  const addItems = plan.add.filter((i) => ticked.has(addKey(i)));
  const removals = plan.remove.filter((m) => ticked.has(removalKey(m)));
  return { add: addItems.map((i) => i.entry), addItems, remove: removals.map((m) => ({ kind: m.kind, folder: m.folder })), removals };
}
