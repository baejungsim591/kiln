// Drag and drop onto a server's Mods page (Genshi, 0.2.0-dev.31.31). The page takes drops itself (the window's drop,
// shell/drop.tsx, adds to the game's profile and leaves areas marked data-drop alone): files dragged over it show the
// veil with this server's name; a drop, or "Add mods", opens the Add mods dialog. The dialog runs server_mods_plan (the
// Library's import and kind detection, as a window drop), shows each mod with where it goes in the server folder (or
// why it can't go there), what a running server does with it, and offers the player's own profile the mods players need
// (and client-only mods instead of the server); Install runs server_mods_add, or, when a mod can't change while the
// server runs, a flow: stop, install, start again. Remote servers have no folder here: the page says so and points to
// Kilnwarden's web panel. A modpack file in the drop (0.2.0-dev.32.3): its server-side mods join the plan; the dialog
// lists, per pack, what stays off the server and why (client-side mods first), warns when the file was made for players
// (server-only mods are not in it) and says what of the pack a drop does not apply. Pure parts: ./serverAddMods.ts.
// (0.2.0-dev.32.25) A mod whose copy on the server was put there by hand is replaced (the copy goes into the launcher's
// backups), and a mod that changes characters when players join says so: the plan's rows and a warning say both, and
// Install is the player's yes.
import { useQueryClient } from "@tanstack/react-query";
import { useEffect, useRef, useState, type DragEvent, type ReactNode, type RefObject } from "react";
import * as api from "../../api/commands";
import type { PackExtra, PackSkip, ServerAddItem, ServerAddOptions, ServerAddPlan, ServerAddResult } from "../../api/commands";
import { qk, useActiveProfile, useGame, useProfiles } from "../../api/hooks";
import { Banner, Button, Modal, Skeleton, Toggle, errorText, pickPaths, runTask, toast } from "../../ui";
import { t as tr, useT } from "../../i18n";
import { runFlow, type FlowSpec } from "./serverActions";
import { restartFlow, stepStart, stepStop } from "./serverFlows";
import { sk } from "./serverApi";
import { entryKey, installEntries, liveNeed, needStop, offerDefault, packSections, planGroups, profileOffers, type ProfileOffer } from "./serverAddMods";
import { SERVER_MOD_FILE_FILTERS } from "../../shell/modFiles";
import { ModIcon } from "../../shell/modIcons";
import { addAsk, askEmpty, joinHint, joinText, joinTitle } from "./serverModsModel";

const modalOpen = () => typeof document !== "undefined" && !!document.querySelector('[role="dialog"][aria-modal="true"]');

/** What "Add mods" asks for: mod archives and DLLs (folders: drop them). */
export const PICK = { multiple: true, kind: "files" as const, filters: SERVER_MOD_FILE_FILTERS };

/**
 * The page's drop target. In the desktop app the window's drag-drop events carry real paths (the drop counts when it
 * lands on an element inside `ref`); in a plain browser (mock mode) HTML5 events on the element, the file names
 * standing in for paths. Drops wait while a dialog is open or `enabled` is false.
 */
export function useServerDrop(onPaths: (paths: string[]) => void, enabled: boolean): { ref: RefObject<HTMLDivElement>; over: boolean; props: Record<string, unknown> } {
  const ref = useRef<HTMLDivElement>(null);
  const [over, setOver] = useState(false);
  const cb = useRef(onPaths);
  cb.current = onPaths;
  const on = useRef(enabled);
  on.current = enabled;
  const idle = useRef<ReturnType<typeof setTimeout>>();

  useEffect(() => {
    if (!api.isTauri()) return;
    let off: (() => void) | undefined;
    let live = true;
    const inside = (p?: { x: number; y: number }) => {
      if (!p || !on.current || modalOpen()) return false;
      const at = document.elementFromPoint(p.x / window.devicePixelRatio, p.y / window.devicePixelRatio);
      return !!at && !!ref.current?.contains(at);
    };
    import("@tauri-apps/api/webview").then(({ getCurrentWebview }) =>
      getCurrentWebview().onDragDropEvent((e) => {
        if (!live) return;
        const p = e.payload;
        if (p.type === "enter" || p.type === "over") setOver(inside(p.position));
        else if (p.type === "drop") { setOver(false); if (p.paths.length && inside(p.position)) cb.current(p.paths); }
        else setOver(false);
      })).then((f) => (live ? (off = f) : f())).catch((e) => { if (live) toast.error(e, tr("ui.dropZone.dropsUnavailable")); });
    return () => { live = false; off?.(); };
  }, []);
  useEffect(() => () => clearTimeout(idle.current), []);

  const files = (e: DragEvent) => !!e.dataTransfer && [...e.dataTransfer.types].includes("Files");
  const props = api.isTauri() ? {} : {
    onDragOver: (e: DragEvent) => {
      if (!files(e)) return;
      e.preventDefault();
      setOver(on.current && !modalOpen());
      clearTimeout(idle.current);
      idle.current = setTimeout(() => setOver(false), 400);
    },
    onDrop: (e: DragEvent) => {
      setOver(false);
      if (!e.dataTransfer?.files.length) return;
      e.preventDefault();
      e.stopPropagation();
      if (!on.current || modalOpen()) return;
      cb.current([...e.dataTransfer.files].map((f) => f.name));
    },
  };
  return { ref, over, props };
}

/** The veil while files are dragged over the page: the niche, with this server's name. */
export function ServerDropVeil({ name, remote }: { name: string; remote?: boolean }) {
  const t = useT();
  return (
    <div className="k-dropveil" aria-hidden>
      <div className="k-niche hot">
        <div className="k-niche-fire"><i /></div>
        <svg viewBox="0 0 232 300"><path d="M1 299V128C1 74 62 31 116 1C170 31 231 74 231 128V299Z" /></svg>
        <div className="k-niche-in">
          <span className="k-niche-word">{t("servers.addMods.veilWord")}</span>
          <span className="k-niche-hint">{remote ? t("servers.addMods.veilRemote") : t("servers.addMods.veilHint", { name })}</span>
        </div>
      </div>
    </div>
  );
}

/** "Add mods": the native file dialog (the desktop app); its paths go where a drop's go. */
export async function pickMods(onPaths: (paths: string[]) => void) {
  try {
    const r = await pickPaths(PICK);
    if (r?.length) onPaths(r);
  } catch (e) { toast.error(e, tr("ui.dropZone.cannotOpen")); }
}

/** A remote server: why drops can't go there, and Kilnwarden's web panel when it runs there. */
export function RemoteAddNote({ id, host, kilnwarden }: { id: string; host: string | null; kilnwarden: boolean }) {
  const t = useT();
  const [busy, setBusy] = useState(false);
  const open = async () => {
    setBusy(true);
    try { await api.adminOpenWebPanel(id); } catch (e) { toast.error(e, t("servers.overview.webPanelError")); } finally { setBusy(false); }
  };
  return (
    <Banner tone="info" title={t("servers.addMods.remoteTitle")}
      actions={kilnwarden ? <Button size="s" disabled={busy} onClick={() => void open()}>{t("servers.overview.openWebPanel")}</Button> : undefined}>
      {t("servers.addMods.remote", { host: host ?? "?" })} {kilnwarden ? t("servers.addMods.remoteKilnwarden") : t("servers.addMods.remoteNoKilnwarden")}
    </Banner>
  );
}

const ACTION_TONE: Record<ServerAddItem["action"], string> = { new: "ok", update: "ember", same: "idle", refused: "err" };

function actionWord(i: ServerAddItem, t: ReturnType<typeof useT>): string {
  switch (i.action) {
    case "new": return t("servers.addMods.new");
    case "update": return t("servers.addMods.update");
    case "same": return t("servers.addMods.same");
    case "refused": return t("servers.addMods.refused");
  }
}

function liveWord(i: ServerAddItem, t: ReturnType<typeof useT>): string | null {
  switch (i.live) {
    case "hot": return t("servers.addMods.itemHot");
    case "restart": return t("servers.addMods.itemRestart");
    case "stop": return t("servers.addMods.itemStop");
    default: return null;
  }
}

/** One mod of the plan: what happens, its name and version, where it goes, and why when it can't. */
export function PlanRow({ item }: { item: ServerAddItem }) {
  const t = useT();
  const lines = [
    item.replaces ? t("servers.addMods.replaces", { version: item.replaces }) : null,
    // (dev.32.25) a copy put there by hand (or another copy of the id) is replaced: it goes into the launcher's backups
    item.byHand ? t("servers.addMods.byHand") : item.alsoReplaces?.length ? t("servers.addMods.alsoReplaces", { list: item.alsoReplaces.join(", ") }) : null,
    item.staysOff ? t("servers.addMods.staysOff") : null,
    liveWord(item, t),
  ].filter(Boolean);
  const chars = item.action !== "refused" && item.action !== "same" ? item.effects?.changesCharacters : null;
  return (
    <li className="k-list-item k-srv-add-row" data-action={item.action}>
      <span className={`k-badge k-tone-${ACTION_TONE[item.action]}`}>{actionWord(item, t)}</span>
      <div className="k-stack" style={{ gap: 2, minWidth: 0 }}>
        <span><b>{item.name}</b> <span className="k-mono k-muted">{item.entry.version}, {item.entry.kind}</span></span>
        {item.to && <span className="k-mono k-srv-add-to">{"→ "}{item.to}</span>}
        {item.reason && <span className="k-hint k-tone-err">{item.reason}</span>}
        {lines.length > 0 && <span className="k-hint">{lines.join(" ")}</span>}
        {chars && <span className="k-hint k-tone-warn" data-warn="characters"><b>{joinTitle(t, item.name, item.effects?.changesWorldOnly)}</b> {joinText(chars, item.effects?.changesCharactersIn)} {joinHint(t, item.effects?.changesWorldOnly)}</span>}
      </div>
    </li>
  );
}

const SKIP_TITLE: Record<PackSkip, string> = {
  client: "servers.addMods.packSkipClient", refused: "servers.addMods.packSkipRefused", absent: "servers.addMods.packSkipAbsent", off: "servers.addMods.packSkipOff",
};
const EXTRA_WORD: Record<PackExtra, string> = {
  settings: "servers.addMods.packExtraSettings", overrides: "servers.addMods.packExtraOverrides", layer: "servers.addMods.packExtraLayer",
};

/** (dev.32.3) A dropped modpack: made for players (a warning), what a drop does not apply of it, and its mods that stay
 *  off the server, grouped by why, each with its icon and name (the id on hover). */
export function PackSection({ section }: { section: ReturnType<typeof packSections>[number] }) {
  const t = useT();
  const { pack, groups, count } = section;
  const title = t("servers.addMods.packTitle", { pack: pack.name, version: pack.version });
  const extras = (pack.notApplied ?? []).map((x) => t(EXTRA_WORD[x]));
  return (
    <section className="k-srv-pack k-stack" style={{ gap: 8 }} aria-label={title}>
      <span className="k-label">{title}</span>
      {pack.forPlayers && (
        <Banner tone="warn" title={t("servers.addMods.packForPlayersTitle")}>
          {pack.format === 1 ? t("servers.addMods.packFormat1") : t("servers.addMods.packForPlayers")}
        </Banner>
      )}
      {extras.length > 0 && <span className="k-hint">{t("servers.addMods.packNotApplied", { what: extras.join(", ") })}</span>}
      {count > 0 && (
        <div className="k-stack" style={{ gap: 8 }}>
          <span className="k-label">{t("servers.addMods.packSkippedTitle", { pack: pack.name, count })}</span>
          {groups.map((g) => (
            <div key={g.why} className="k-stack" style={{ gap: 4 }}>
              <span className="k-hint">{t(SKIP_TITLE[g.why])}</span>
              <ul className="k-srv-pack-mods" aria-label={t(SKIP_TITLE[g.why])} data-why={g.why}>
                {g.mods.map((s) => (
                  <li key={entryKey(s.entry)} className="k-srv-pack-mod" title={s.entry.id}>
                    <ModIcon kind={s.entry.kind} entry={s.entry} />
                    <span className="k-stack" style={{ gap: 0, minWidth: 0 }}>
                      <b>{s.name}</b>
                      {s.reason && <span className="k-hint k-tone-err">{s.reason}</span>}
                    </span>
                  </li>
                ))}
              </ul>
            </div>
          ))}
        </div>
      )}
    </section>
  );
}

/** The Add mods dialog for `paths` (a drop or the file dialog): the plan, then the install. */
export function ServerAddDialog({ id, name, paths, onClose }: { id: string; name: string; paths: string[]; onClose: () => void }) {
  const t = useT();
  const qc = useQueryClient();
  const { game } = useGame();
  const active = useActiveProfile(game?.id);
  const profiles = useProfiles();
  const profileId = active.data?.profileId ?? null;
  const profileName = profiles.data?.find((p) => p.id === profileId)?.name ?? null;
  const [plan, setPlan] = useState<ServerAddPlan | null>(null);
  const [error, setError] = useState<unknown>(null);
  const [busy, setBusy] = useState(false);
  const [chosen, setChosen] = useState<Set<string>>(new Set());

  useEffect(() => {
    let live = true;
    runTask<ServerAddPlan>(() => api.serverModsPlan(id, paths), { quiet: true }).then((p) => {
      if (!live) return;
      setPlan(p);
      setChosen(new Set(profileOffers(p).filter(offerDefault).map((o) => entryKey(o.entry))));
      qc.invalidateQueries({ queryKey: ["library_list"] });
    }, (e) => { if (live) setError(e); });
    return () => { live = false; };
  }, [id, paths, qc]);

  const groups = planGroups(plan ?? undefined);
  const offers = profileOffers(plan ?? undefined);
  const need = liveNeed(plan ?? undefined);
  const stopFor = needStop(plan ?? undefined);
  const entries = installEntries(plan ?? undefined);
  const packs = packSections(plan ?? undefined);
  const picks = offers.filter((o) => chosen.has(entryKey(o.entry)) && !!profileId && !!game);
  // (dev.32.25) the plan's rows say what replaces a copy put there by hand and which mod changes characters when
  // players join: Install is the player's yes to both
  const asks = addAsk(plan?.items ?? []);
  const options: ServerAddOptions | undefined = askEmpty(asks) ? undefined : { replaceByHand: asks.byHand.length > 0, changesCharacters: asks.changesCharacters.length > 0 };
  const refresh = () => qc.invalidateQueries({ queryKey: sk.mods(id) });

  const toProfile = async (list: ProfileOffer[]) => {
    if (!list.length || !game || !profileId) return;
    try {
      const r = await api.libraryAddToProfile(game.id, profileId, list.map((o) => o.entry));
      qc.invalidateQueries({ queryKey: ["library_list"] });
      qc.invalidateQueries({ queryKey: qk.profile(profileId) });
      const mods = list.map((o) => o.item.name).join(", ");
      if (r.added.length) toast.ok(t("servers.addMods.profileAdded", { profile: profileName ?? "", mods }), r.running ? t("servers.addMods.profileNextPlay") : undefined);
    } catch (e) { toast.error(e, t("servers.addMods.profileFailed")); }
  };

  const install = async () => {
    if (!plan) return;
    const list = picks;
    if (!entries.length) { onClose(); await toProfile(list); return; }
    if (need === "stop") {
      // a stop, the install and a start, as one flow the server's head and activity show
      onClose();
      const ok = await runFlow(qc, id, modsFlow(id, name, entries, options));
      refresh();
      if (ok) await toProfile(list);
      return;
    }
    setBusy(true);
    try {
      const r = await runTask<ServerAddResult>(() => api.serverModsAdd(id, entries, options), { failed: t("servers.addMods.failed") });
      const mods = groups.install.map((i) => i.name).join(", ");
      const restart = need === "restart" || (need === "hot" && !r.live);
      toast.ok(t("servers.addMods.added", { name, mods }),
        need === "hot" && r.live ? t("servers.addMods.addedHot") : restart ? t("servers.addMods.addedRestart") : t("servers.addMods.addedNext"),
        restart ? { actions: [{ label: t("servers.addMods.restart"), onClick: () => void runFlow(qc, id, restartFlow(id, name)) }] } : {});
      onClose();
      await toProfile(list);
    } catch { /* toasted */ } finally { setBusy(false); refresh(); }
  };

  const toggle = (o: ProfileOffer, on: boolean) => {
    const next = new Set(chosen);
    if (on) next.add(entryKey(o.entry)); else next.delete(entryKey(o.entry));
    setChosen(next);
  };
  const canGo = !!plan && (entries.length > 0 || picks.length > 0);
  const label = need === "stop" ? t("servers.addMods.stopInstall") : entries.length ? t("servers.addMods.installCount", { count: entries.length }) : t("servers.addMods.profileOnly");
  return (
    <Modal open onClose={onClose} locked={busy} width={640} title={t("servers.addMods.title", { name })}
      footer={<>
        <Button variant="ghost" onClick={onClose} disabled={busy}>{t("common.cancel")}</Button>
        <Button variant="primary" disabled={!canGo} loading={busy} onClick={() => void install()}>{label}</Button>
      </>}>
      <div className="k-stack" style={{ gap: 12 }}>
        <p className="k-hint">{t("servers.addMods.intro")}</p>
        {!plan && !error && <><span className="k-hint" role="status">{t("servers.addMods.reading")}</span><Skeleton lines={3} /></>}
        {!!error && <Banner tone="err" title={t("servers.addMods.cantRead")}>{errorText(error)}</Banner>}
        {plan && (
          <>
            {plan.items.length > 0 && (
              <ul className="k-list k-srv-add-list" aria-label={t("servers.addMods.planLabel")} style={{ maxHeight: "40vh", overflow: "auto" }}>
                {plan.items.map((i) => <PlanRow key={entryKey(i.entry)} item={i} />)}
              </ul>
            )}
            {plan.items.length > 0 && !entries.length && <span className="k-hint">{t("servers.addMods.nothing")}</span>}
            {packs.map((p) => <PackSection key={p.pack.file + p.pack.name} section={p} />)}
            {asks.changesCharacters.length > 0 && (asks.changesCharacters.every((c) => c.world)
              ? <Banner tone="warn" title={t("servers.addMods.worldTitle")}>{t("servers.addMods.worldText", { names: asks.changesCharacters.map((c) => c.name).join(", ") })}</Banner>
              : <Banner tone="warn" title={t("servers.addMods.charsTitle")}>{t("servers.addMods.charsText", { names: asks.changesCharacters.map((c) => c.name).join(", ") })}</Banner>)}
            {asks.byHand.length > 0 && <span className="k-hint">{t("servers.mods.ask.byHandAdd", { names: asks.byHand.join(", ") })}</span>}
            {need === "stop" && <Banner tone="warn" title={t("servers.addMods.stopTitle")}>{t("servers.addMods.stopText", { names: stopFor.map((i) => i.name).join(", ") })}</Banner>}
            {need === "restart" && <Banner tone="info" title={t("servers.addMods.runningTitle")}>{t("servers.addMods.restartText")}</Banner>}
            {need === "hot" && <Banner tone="info" title={t("servers.addMods.runningTitle")}>{t("servers.addMods.hotText")}</Banner>}
            {offers.length > 0 && (
              <div className="k-stack" style={{ gap: 6 }}>
                <span className="k-label">{t("servers.addMods.profileTitle")}</span>
                {!game || !profileId ? <span className="k-hint">{t("servers.addMods.noProfile")}</span> : offers.map((o) => (
                  <Toggle key={entryKey(o.entry)} checked={chosen.has(entryKey(o.entry))} onChange={(on) => toggle(o, on)}
                    label={o.why === "instead" ? t("servers.addMods.profileInstead", { name: o.item.name, profile: profileName ?? "" }) : t("servers.addMods.profileAlso", { name: o.item.name, profile: profileName ?? "" })}
                    hint={o.why === "instead" ? t("servers.addMods.profileInsteadHint") : t("servers.addMods.profileAlsoHint")} />
                ))}
              </div>
            )}
            {(plan.skipped.length > 0 || plan.notes.length > 0) && (
              <Fold title={t("servers.addMods.leftOut", { count: plan.skipped.length + plan.notes.length })}>
                {plan.skipped.map((s) => <span key={s.path} className="k-hint"><span className="k-mono">{s.path.split(/[\\/]/).pop()}</span>: {s.reason}</span>)}
                {plan.notes.map((n) => <span key={n} className="k-hint">{n}</span>)}
              </Fold>
            )}
          </>
        )}
      </div>
    </Modal>
  );
}

function Fold({ title, children }: { title: string; children: ReactNode }) {
  return (
    <details className="k-srv-add-fold">
      <summary className="k-label">{title}</summary>
      <div className="k-stack" style={{ gap: 4, paddingTop: 6 }}>{children}</div>
    </details>
  );
}

/** Stop the server, install the mods, start it again: what a drop with an engine mod (or a loaded native DLL's update)
 *  needs on a running server. */
export function modsFlow(id: string, name: string, entries: api.LibraryRef[], options?: ServerAddOptions): FlowSpec<ServerAddResult> {
  return {
    kind: "mods",
    title: tr("servers.addMods.flowTitle", { name }),
    steps: [
      stepStop(id),
      { key: "mods", label: tr("servers.addMods.stepMods"), run: () => api.serverModsAdd(id, entries, options), result: true, phase: "updating", cancel: "cancel" },
      stepStart(id, true),
    ],
    done: tr("servers.addMods.flowDone"),
  };
}
