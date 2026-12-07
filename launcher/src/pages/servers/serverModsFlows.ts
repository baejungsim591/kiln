// What the server Mods page's actions do on a server on this PC (0.2.0-dev.32.25; a rented server's go through
// rented_plan, RentedServer.tsx): add Library entries (a drag, Add, Update to…), take mods off into the launcher's
// backups with an Undo, switch one on or off, apply "Match a profile". Each asks first when the backend (or the list)
// says a change needs a yes (ServerModsPanes.tsx askFirst): a mod that changes skill costs coming off or going out,
// a mod that changes characters going on or in, a copy put there by hand replaced or removed. A change that needs the
// server stopped (an engine mod, a native DLL) runs as a flow: stop, change, start again.
import type { QueryClient } from "@tanstack/react-query";
import { invalidateAdmin } from "../../api/admin";
import * as api from "../../api/commands";
import type {
  LibraryRef, ServerAddItem, ServerAddOptions, ServerAddResult, ServerMod, ServerModTarget, ServerRemoveOptions, ServerRemoveResult, ServerSwitchOptions,
  ServerUndoResult,
} from "../../api/commands";
import { confirm } from "../../admin/ui";
import { runTask, toast } from "../../ui";
import { t } from "../../i18n";
import { runFlow, type FlowSpec, type StepSpec } from "./serverActions";
import { restartFlow, stepStart, stepStop } from "./serverFlows";
import { sk } from "./serverApi";
import { askFirst, type MatchApply } from "./ServerModsPanes";
import { addAsk, askEmpty, askOf, isAdmin, modName, removalAsk, targetOf, type ModsAsk } from "./serverModsModel";

/** The server the actions are for. */
export interface ModsServer { id: string; name: string; qc: QueryClient; running: boolean }

const refresh = (s: ModsServer) => { s.qc.invalidateQueries({ queryKey: sk.mods(s.id) }); void invalidateAdmin(s.qc, s.id, ["mods"]); };
const code = (e: unknown) => (e as { code?: string } | null)?.code;

/** The steps of a change while the server must be stopped: stop, the removal and the add, start again. */
export function changeFlow(s: ModsServer, o: { remove?: ServerModTarget[]; removeOptions?: ServerRemoveOptions; add?: LibraryRef[]; addOptions?: ServerAddOptions }): FlowSpec {
  const steps: StepSpec[] = [stepStop(s.id)];
  if (o.remove?.length) steps.push({ key: "remove", label: t("servers.mods.flow.stepRemove"), run: () => api.serverModsRemove(s.id, o.remove!, o.removeOptions), phase: "updating", cancel: "cancel" });
  if (o.add?.length) steps.push({ key: "mods", label: t("servers.addMods.stepMods"), run: () => api.serverModsAdd(s.id, o.add!, o.addOptions), result: true, phase: "updating", cancel: "cancel" });
  steps.push(stepStart(s.id, true));
  return { kind: "mods", title: t("servers.mods.flow.title", { name: s.name }), steps, done: t("servers.addMods.flowDone") };
}

/** Asks with `ask` and says what to do: the options to pass, the mods to leave out ("keep"), or null (no). */
async function asked(s: ModsServer, what: "add" | "remove", ask: ModsAsk, others: number): Promise<"yes" | "keep" | null> {
  if (askEmpty(ask)) return "yes";
  return askFirst({ what, server: s.name, ask, others });
}

/** Puts Library entries on the server: the check, the ask, then the copy (a flow when the server must stop). */
export async function addToServer(s: ModsServer, refs: LibraryRef[]): Promise<boolean> {
  if (!refs.length) return false;
  let items: ServerAddItem[];
  try { items = await api.serverModsCheck(s.id, refs); } catch (e) { toast.error(e, t("servers.addMods.failed")); return false; }
  const refused = items.filter((i) => i.action === "refused");
  let go = items.filter((i) => i.action === "new" || i.action === "update");
  if (refused.length) toast.info(t("servers.mods.cantGo", { server: s.name }), refused.map((i) => `${i.name}: ${i.reason ?? ""}`).join(" "));
  if (!go.length) {
    if (!refused.length) toast.info(t("servers.mods.alreadyThere", { server: s.name }), items.map((i) => i.name).join(", "));
    return false;
  }
  const ask = addAsk(go);
  const others = go.filter((i) => !i.effects?.changesCharacters).length;
  const a = await asked(s, "add", ask, others);
  if (!a) return false;
  if (a === "keep") go = go.filter((i) => !i.effects?.changesCharacters);
  if (!go.length) return false;
  const entries = go.map((i) => i.entry);
  const options: ServerAddOptions | undefined = askEmpty(ask) ? undefined : { replaceByHand: true, changesCharacters: a === "yes" };
  if (s.running && go.some((i) => i.live === "stop")) {
    // a stop disconnects the players: asked first, as the drop's dialog does
    const names = go.filter((i) => i.live === "stop").map((i) => i.name).join(", ");
    if (!(await confirm({ title: t("servers.addMods.stopTitle"), body: t("servers.addMods.stopText", { names }), ok: t("servers.addMods.stopInstall") }))) return false;
    const ok = await runFlow(s.qc, s.id, changeFlow(s, { add: entries, addOptions: options }));
    refresh(s);
    return ok;
  }
  return addNow(s, go, entries, options, true);
}

async function addNow(s: ModsServer, go: ServerAddItem[], entries: LibraryRef[], options: ServerAddOptions | undefined, again: boolean): Promise<boolean> {
  try {
    const r = await runTask<ServerAddResult>(() => api.serverModsAdd(s.id, entries, options), { quiet: true });
    const hot = go.every((i) => i.live === "hot" || i.live === null);
    const restart = s.running && !(hot && r.live) && go.some((i) => i.live === "restart" || i.live === "hot");
    toast.ok(t("servers.addMods.added", { name: s.name, mods: go.map((i) => i.name).join(", ") }),
      s.running && r.live ? t("servers.addMods.addedHot") : restart ? t("servers.addMods.addedRestart") : t("servers.addMods.addedNext"),
      restart ? { actions: [{ label: t("servers.addMods.restart"), onClick: () => void runFlow(s.qc, s.id, restartFlow(s.id, s.name)) }] } : {});
    return true;
  } catch (e) {
    // the server's mods changed since the check: the backend asks for what it found
    const more = askOf(e);
    if (more && again) {
      const a = await askFirst({ what: "add", server: s.name, ask: more, others: 0 });
      if (a !== "yes") return false;
      return addNow(s, go, entries, { replaceByHand: true, changesCharacters: true }, false);
    }
    toast.error(e, t("servers.addMods.failed"));
    return false;
  } finally { refresh(s); }
}

/** Kiln.Admin's mods leave the list with the reason; the rest stay. */
function withoutAdmin(mods: ServerMod[]): ServerMod[] {
  if (mods.some(isAdmin)) toast.info(t("servers.mods.adminStays"), t("servers.mods.adminWhy"));
  return mods.filter((m) => !isAdmin(m));
}

/** Takes mods off the server into the launcher's backups, with an Undo on the toast. */
export async function removeFromServer(s: ModsServer, list: ServerMod[]): Promise<boolean> {
  let mods = withoutAdmin(list);
  if (!mods.length) return false;
  const ask = removalAsk(mods);
  const others = mods.filter((m) => !m.effects?.skillCosts?.length).length;
  const a = await asked(s, "remove", ask, others);
  if (!a) return false;
  if (a === "keep") mods = mods.filter((m) => !m.effects?.skillCosts?.length);
  if (!mods.length) return false;
  const opts: ServerRemoveOptions = { byHand: ask.byHand.length > 0, skillCosts: a === "yes" && ask.skillCosts.length > 0 };
  return removeNow(s, mods, opts, true);
}

async function removeNow(s: ModsServer, mods: ServerMod[], opts: ServerRemoveOptions, again: boolean): Promise<boolean> {
  const targets = mods.map(targetOf);
  const names = mods.map(modName).join(", ");
  try {
    const r = await runTask<ServerRemoveResult>(() => api.serverModsRemove(s.id, targets, opts), { quiet: true });
    removed(s, r, names);
    return true;
  } catch (e) {
    const more = askOf(e);
    if (more && again) {
      const a = await askFirst({ what: "remove", server: s.name, ask: more, others: 0 });
      if (a !== "yes") return false;
      return removeNow(s, mods, { byHand: true, skillCosts: true }, false);
    }
    if (code(e) === "game_running") {
      toast.info(t("servers.mods.stopFirst"), (e as { message?: string }).message ?? "", {
        ms: 0, actions: [{ label: t("servers.mods.flow.stopRemove"), onClick: () => void runFlow(s.qc, s.id, changeFlow(s, { remove: targets, removeOptions: opts })).then(() => refresh(s)) }],
      });
      return false;
    }
    toast.error(e, t("servers.mods.removeFailed"));
    return false;
  } finally { refresh(s); }
}

/** The toast after a removal: what went, that settings stay, what the running server did, and Undo. */
export function removed(s: ModsServer, r: ServerRemoveResult, names: string) {
  const live = r.unloaded.length ? t("servers.mods.removedUnloaded") : r.nextStart.length ? t("servers.mods.nextStart") : "";
  const detail = [t("servers.mods.settingsStay"), live, ...r.notes].filter(Boolean).join(" ");
  const backup = r.backup;
  toast.ok(t("servers.mods.removed", { names, server: s.name }), detail,
    backup ? { ms: 20_000, actions: [{ label: t("servers.mods.undo"), onClick: () => void undoRemoval(s, backup) }] } : {});
}

/** Puts a removal's backup back. */
export async function undoRemoval(s: ModsServer, backup: string): Promise<boolean> {
  try {
    const r = await runTask<ServerUndoResult>(() => api.serverModsUndo(s.id, backup), { quiet: true });
    toast.ok(t("servers.mods.undone", { names: r.restored.map((m) => m.name || m.id).join(", ") }), r.notes.join(" ") || undefined);
    return true;
  } catch (e) { toast.error(e, t("servers.mods.undoFailed")); return false; } finally { refresh(s); }
}

/** Switches a mod on or off for the next start (asks first: off for a mod that changes skill costs, on for one that
 *  changes characters; the backend checks the files again, server_mod_enable's options). */
export async function switchMod(s: ModsServer, m: ServerMod, on: boolean, live: boolean): Promise<boolean> {
  if (!on && isAdmin(m)) { toast.info(t("servers.mods.adminStays"), t("servers.mods.adminWhy")); return false; }
  const name = modName(m);
  const options: ServerSwitchOptions = {};
  if (!on && m.effects?.skillCosts?.length) {
    const a = await askFirst({ what: "off", server: s.name, ask: { byHand: [], skillCosts: [{ id: m.id, name, where: m.effects.skillCosts }], changesCharacters: [] }, others: 0 });
    if (a !== "yes") return false;
    options.skillCosts = true;
  }
  if (on && m.effects?.changesCharacters) {
    const a = await askFirst({ what: "on", server: s.name, ask: { byHand: [], skillCosts: [], changesCharacters: [{ id: m.id, name, what: m.effects.changesCharacters }] }, others: 0 });
    if (a !== "yes") return false;
    options.changesCharacters = true;
  }
  return switchNow(s, m, on, live, options, true);
}

async function switchNow(s: ModsServer, m: ServerMod, on: boolean, live: boolean, options: ServerSwitchOptions, again: boolean): Promise<boolean> {
  const name = modName(m);
  try {
    await api.serverModEnable(s.id, m.folder, on, options.skillCosts || options.changesCharacters ? options : undefined);
    toast.ok(on ? t("servers.mods.litName", { name }) : t("servers.mods.putOutName", { name }), live ? t("servers.mods.restartToApply") : t("servers.mods.nextStart"));
    return true;
  } catch (e) {
    // the mod's files say more than the page's list did: the backend asks for what it found
    const more = askOf(e);
    if (more && again) {
      const a = await askFirst({ what: on ? "on" : "off", server: s.name, ask: more, others: 0 });
      if (a !== "yes") return false;
      return switchNow(s, m, on, live, { skillCosts: true, changesCharacters: true }, false);
    }
    toast.error(e);
    return false;
  } finally { refresh(s); }
}

/** Asks before a change of Match a profile stops the running server (players are disconnected until it is back): `why`
 *  is what needs the stop. */
const askStop = (why: string) =>
  confirm({ title: t("servers.mods.stopFirst"), body: `${why} ${t("servers.mods.match.stopText")}`, ok: t("servers.mods.match.stopApply") });

/** "Match a profile": the ticked removals (into the backups), then the ticked adds; a flow when the server must stop. */
export async function applyMatch(s: ModsServer, choice: MatchApply): Promise<boolean> {
  const removeOptions: ServerRemoveOptions = { byHand: choice.removals.some((m) => m.byHand), skillCosts: choice.removals.some((m) => !!m.effects?.skillCosts?.length) };
  const addOptions: ServerAddOptions = { replaceByHand: choice.addItems.some((i) => i.byHand), changesCharacters: choice.addItems.some((i) => !!i.effects?.changesCharacters) };
  const stopFor = s.running ? choice.addItems.filter((i) => i.live === "stop") : [];
  if (stopFor.length) {
    if (!(await askStop(`${stopFor.map((i) => i.name).join(", ")}: ${t("servers.addMods.itemStop")}`))) return false;
    const ok = await runFlow(s.qc, s.id, changeFlow(s, { remove: choice.remove, removeOptions, add: choice.add, addOptions }));
    refresh(s);
    return ok;
  }
  if (choice.remove.length) {
    try {
      const r = await runTask<ServerRemoveResult>(() => api.serverModsRemove(s.id, choice.remove, removeOptions), { quiet: true });
      removed(s, r, choice.removals.map((m) => m.name || m.id).join(", "));
    } catch (e) {
      if (code(e) === "game_running") {
        // a native or engine mod (or one Kiln.Admin can't unload) needs the server stopped: asked first
        if (!(await askStop((e as { message?: string }).message ?? ""))) { refresh(s); return false; }
        const ok = await runFlow(s.qc, s.id, changeFlow(s, { remove: choice.remove, removeOptions, add: choice.add, addOptions }));
        refresh(s);
        return ok;
      }
      toast.error(e, t("servers.mods.removeFailed"));
      refresh(s);
      return false;
    }
  }
  if (choice.add.length) return addNow(s, choice.addItems, choice.add, addOptions, true);
  refresh(s);
  return true;
}
