// Pack updates for an instance (DESIGN 1.5): the Play banner "Ember run 3 -> 4 by Emberfox: 1 added, 2 updated,
// 1 removed. [See changes] [x]", and the update screen: what the new version adds, updates and removes, the creator's
// words, what of the player's own is kept, and each conflict with "take the pack's" / "keep mine". crucible_update's
// "conflict" error carries a fresh plan: the screen shows it again. The same screen updates from a newer .kilnpack file
// (pack_update_plan / pack_update).
// (owner 12-06: "update the pack without launching the game") Update never starts the game: the screen shows each step
// as it runs (download, check, add to the Library, apply, the game's folder), then one result line with Close, Undo and
// Play. With the game closed the profile is updated and written into the game, so Play just starts; while the game runs
// with the profile, only the download and the Library part run and the update waits for the next Play
// (pack_apply_queued, shell/play.ts beforeStart).
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import * as api from "../api/commands";
import type { CrucibleUpdate, GameInstall, PackChoice, PackUpdateOutcome, PackUpdatePlan, ProfileId } from "../api/commands";
import { qk, useGame, useGameStatus, useLibrary, useProfiles } from "../api/hooks";
import { t, useT } from "../i18n";
import { Banner, Button, Modal, ProgressBar, Skeleton, Spinner, fmtBytes, runTask, toast, useTasks } from "../ui";
import { notifyActivation } from "../shell/notices";
import { usePlayControl } from "../shell/play";
import { crk, crucibleError, refreshCrucible, useCrucibleOn, useCrucibleUi, useUpdates } from "./state";

/** "1.0.0 → 1.1.0": the versions, as the update screen's title and Settings > Profiles say them (dev.30.2: the banner said
 *  "1 → 2", the version numbers, which no other screen shows); the numbers when a version string is missing. */
export const fromTo = (u: CrucibleUpdate) => (u.from.version && u.to.version ? u.from.version + " → " + u.to.version : (u.from.number ?? "") + " → " + (u.to.number ?? ""));

/** "2 settings, 2 data edits, 1 mod": what of the player's own an update keeps (the parts that are not zero). */
export function keptWords(settings: number, data: number, mods: number): string {
  return [settings ? t("crucible.update.keptSettings", { count: settings }) : "", data ? t("crucible.update.keptData", { count: data }) : "",
    mods ? t("crucible.update.keptMods", { count: mods }) : ""].filter(Boolean).join(", ");
}

/** The banner's sentence. */
export function updateLine(u: CrucibleUpdate): string {
  const head = u.by ? t("crucible.banner.headBy", { name: u.name, change: fromTo(u), by: u.by }) : t("crucible.banner.head", { name: u.name, change: fromTo(u) });
  if (!u.counts) return t("crucible.banner.ready", { head });
  const parts = [u.counts.added ? t("crucible.change.addedWord", { count: u.counts.added }) : "", u.counts.updated ? t("crucible.change.updatedWord", { count: u.counts.updated }) : "",
    u.counts.removed ? t("crucible.change.removedWord", { count: u.counts.removed }) : ""].filter(Boolean);
  return parts.length ? t("crucible.banner.line", { head, changes: parts.join(", ") }) : t("crucible.banner.ready", { head });
}

/** An update's steps as its task names them (`Task.stage`: kiln_manage's progress stages). */
export const UPDATE_STEPS = ["download", "check", "import", "apply", "game"] as const;
export type UpdateStep = (typeof UPDATE_STEPS)[number];

/** The steps the screen shows: while the game runs with the profile only the safe part runs (it stops after the
 *  Library); a profile loaded nowhere has no game folder to get ready. */
export function stepsFor(waits: boolean, loaded: boolean): UpdateStep[] {
  return UPDATE_STEPS.filter((s) => (waits ? s === "download" || s === "check" || s === "import" : s !== "game" || loaded));
}

/** Where a task is among `steps` (its stage; before the first stage report: the first step). */
export function stepAt(steps: readonly UpdateStep[], stage: string | null | undefined): number {
  const i = steps.indexOf(stage as UpdateStep);
  return i < 0 ? 0 : i;
}

/** A step's words on the update screen. */
export function stepWord(s: UpdateStep): string {
  switch (s) {
    case "download": return t("crucible.update.step.download");
    case "check": return t("crucible.update.step.check");
    case "import": return t("crucible.update.step.import");
    case "apply": return t("crucible.update.step.apply");
    case "game": return t("crucible.update.step.game");
  }
}

/** "3 s", "under a second". */
export function tookWords(ms: number): string {
  return ms < 1000 ? t("crucible.update.tookUnder") : t("crucible.update.took", { seconds: Math.round(ms / 1000) });
}

/** The result line after Update: a tone, a title and one sentence. */
export function resultLine(o: PackUpdateOutcome, name: string): { tone: "ok" | "info" | "warn"; title: string; text: string } {
  if (!o.updated && o.waiting) return { tone: "info", title: t("crucible.update.waitingTitle", { name, version: o.waiting.version }), text: t("crucible.update.waitingText") };
  const version = o.updated?.instance.version ?? "";
  const title = t("crucible.update.done", { name, version });
  const took = tookWords(o.tookMs);
  if (o.notActivated.length) return { tone: "warn", title, text: t("crucible.update.doneLater", { took, why: o.notActivated.join("; ") }) };
  if (o.activated.length) return { tone: "ok", title, text: t("crucible.update.doneReady", { took }) };
  return { tone: "ok", title, text: t("crucible.update.doneNotLoaded", { took }) };
}

const DISMISS = "kiln.crucible.dismissed";
const dismissed = (): string[] => { try { return JSON.parse(localStorage.getItem(DISMISS) ?? "[]"); } catch { return []; } };

/** Play's banner for the loaded profile's pack update. */
export function CrucibleUpdateBanner({ game, profileId }: { game: GameInstall; profileId: ProfileId | null }) {
  const t = useT();
  const on = useCrucibleOn();
  const updates = useUpdates(game.id, on && !!profileId);
  const open = useCrucibleUi((s) => s.openUpdate);
  const [gone, setGone] = useState(dismissed);
  const u = updates.data?.find((x) => x.profile === profileId);
  if (!on || !u || gone.includes(u.profile + "@" + u.to.versionId)) return null;
  const dismiss = () => { const next = [...dismissed(), u.profile + "@" + u.to.versionId].slice(-50); localStorage.setItem(DISMISS, JSON.stringify(next)); setGone(next); };
  return (
    <div className="k-hero-banner" data-testid="crucible-update-banner">
      <Banner tone="info" title={t("crucible.banner.title")} actions={<>
        <Button size="s" onClick={() => open(u.profile)} data-testid="crucible-see-changes">{t("crucible.banner.seeChanges")}</Button>
        <button type="button" className="k-link" aria-label={t("common.dismiss")} onClick={dismiss} data-testid="crucible-banner-dismiss">×</button>
      </>}>{updateLine(u)}</Banner>
    </div>
  );
}

const show = (v: unknown) => (typeof v === "string" ? v : JSON.stringify(v));

/** The update waiting for the game to close, for this profile (pack_queued). */
function useQueued(profileId: ProfileId) {
  return useQuery({ queryKey: ["pack_queued"], queryFn: api.packQueued, retry: false, staleTime: 5_000,
    select: (all) => all.find(([pid]) => pid === profileId)?.[1] ?? null });
}

/** The update screen of an instance: from Crucible's newest version, or with `path` from a .kilnpack file. */
export function UpdateModal({ profileId, path }: { profileId: ProfileId; path?: string | null }) {
  const t = useT();
  const qc = useQueryClient();
  const close = useCrucibleUi((s) => s.closeUpdate);
  const { game } = useGame();
  const status = useGameStatus(game?.id);
  const ctl = usePlayControl();
  const profiles = useProfiles();
  const lib = useLibrary(null);
  const q = useQuery({
    queryKey: path ? ["pack_update_plan", profileId, path] : crk.plan(profileId), retry: false, staleTime: 60_000,
    queryFn: async () => (path ? { versionId: null, download: 0, plan: await api.packUpdatePlan(profileId, { path }) } : api.crucibleUpdatePlan(profileId)),
  });
  const queued = useQueued(profileId);
  const [plan, setPlan] = useState<PackUpdatePlan | null>(null);
  const [choice, setChoice] = useState<Record<string, PackChoice>>({});
  /** Player-layer fields to let go ("Drop my change"). */
  const [drop, setDrop] = useState<string[]>([]);
  const [busy, setBusy] = useState(false);
  const [taskId, setTaskId] = useState<string | null>(null);
  const task = useTasks((s) => (taskId ? s.tasks[taskId] : undefined));
  const [done, setDone] = useState<PackUpdateOutcome | null>(null);
  useEffect(() => { if (q.data && !plan) setPlan(q.data.plan); }, [q.data, plan]);
  const name = profiles.data?.find((p) => p.id === profileId)?.name ?? profileId;
  const active = qc.getQueryData<api.Activation | null>(qk.active(game?.id ?? ""))?.profileId === profileId;
  const modName = (id: string, name?: string) => name ?? lib.data?.find((e) => e.id === id)?.name ?? id;
  const conflicts = plan?.files.flatMap((f) => f.conflicts.map((c) => ({ file: f.path, ...c, key2: f.path + "#" + c.key }))) ?? [];
  const keptKeys = plan?.files.reduce((s, f) => s + f.kept.length, 0) ?? 0;
  const yours = plan ? plan.mods.yours.length + plan.mods.keptSwitches.length : 0;
  const dataEdits = plan?.local?.fields ?? 0;
  const overlaps = plan?.local?.overlaps ?? [];
  const renamed = plan?.files.filter((f) => f.renamedFrom) ?? [];
  const open = conflicts.filter((c) => !choice[c.key2]);
  const running = !!status.data?.running;
  // the game runs with this profile: Update does the safe part now, the rest at the next Play
  const waits = running && active;
  // a start is under way and the game does not run yet (its cook, the profile written, Steam asked): Update would write
  // the profile under it, so it waits for the game (then the safe part) or for the start to end
  const starting = ctl.busy && !running;
  const steps = stepsFor(waits, active);
  const at = stepAt(steps, task?.stage);
  const go = async () => {
    if (!plan || !q.data || !game || open.length || starting) return;
    setBusy(true);
    try {
      const keep = drop.filter((k) => overlaps.some((o) => o.key === k));
      const extra = { resolve: choice, ...(keep.length ? { drop: keep } : {}) };
      const r = await runTask<PackUpdateOutcome>(async () => {
        const id = path ? await api.packUpdate({ profile: profileId, source: { path }, consent: true, ...extra })
          : await api.crucibleUpdate(game.id, { profile: profileId, versionId: q.data!.versionId!, consent: true, ...extra });
        setTaskId(id);
        return id;
      }, { quiet: true });
      refreshCrucible(qc, game.id);
      void qc.invalidateQueries({ queryKey: ["pack_queued"] });
      for (const a of r.activated) void notifyActivation(a);
      setDone(r);
    } catch (e) {
      const k = api.toKilnError(e);
      if (k.code === "conflict" && k.detail && typeof k.detail === "object" && "files" in (k.detail as object)) {
        setPlan(k.detail as PackUpdatePlan);
        toast.info(t("crucible.update.needsChoice"));
      } else toast.error(crucibleError(k), t("crucible.update.failed", { name }));
    } finally { setBusy(false); setTaskId(null); }
  };
  const undo = async () => {
    try { await api.packUndo(profileId); refreshCrucible(qc, game?.id); toast.ok(t("crucible.update.undone", { name, version: plan?.from ?? "" })); close(); }
    catch (e) { toast.error(e, t("crucible.update.undoFailed")); }
  };
  const play = () => { close(); ctl.play("profile"); };
  const result = done ? resultLine(done, name) : null;
  const title = done ? t("crucible.update.titleDone", { name }) : plan ? t("crucible.update.title", { name, from: plan.from, to: plan.to }) : t("crucible.update.titleLoading", { name });
  return (
    <Modal open onClose={close} locked={busy} width={620} title={title}
      footer={done ? <>
        {done.updated && <Button variant="ghost" onClick={() => void undo()} data-testid="crucible-update-undo">{t("common.undo")}</Button>}
        <Button variant={done.updated && active ? undefined : "primary"} onClick={close} data-testid="crucible-update-close">{t("common.close")}</Button>
        {done.updated && active && <Button variant="primary" disabled={!ctl.canPlay} onClick={play} data-testid="crucible-update-play">{t("crucible.update.play")}</Button>}
      </> : <>
        <Button variant="ghost" onClick={close} disabled={busy} data-testid="crucible-not-now">{t("crucible.update.notNow")}</Button>
        <Button variant="primary" loading={busy} disabled={!plan || open.length > 0 || starting}
          title={starting ? t("play.banner.behindStarting") : open.length ? t("crucible.update.chooseFirst") : undefined}
          onClick={() => void go()} data-testid="crucible-update-go">{t("crucible.update.update")}</Button>
      </>}>
      <div className="kcr-update" data-testid="crucible-update">
        {result ? (
          <div data-testid="crucible-update-result"><Banner tone={result.tone} title={result.title}>{result.text}</Banner></div>
        ) : busy ? (
          <div className="kcr-steps" data-testid="crucible-update-progress">
            <ol className="kcr-step-list">
              {steps.map((s, i) => <li key={s} className={i < at ? "done" : i === at ? "now" : ""} aria-current={i === at ? "step" : undefined}>{stepWord(s)}</li>)}
            </ol>
            <ProgressBar value={task?.progress} />
            {task?.message && <div className="k-task-msg" title={task.message}>{task.message}</div>}
          </div>
        ) : q.isLoading ? <div className="k-row" style={{ gap: 10 }}><Spinner /><span className="k-muted">{t("crucible.update.getting")}</span></div>
          : q.error ? <Banner tone="err" title={t("crucible.update.cantRead")}>{crucibleError(q.error)}</Banner>
          : plan && (
            <>
              {plan.changes && <p className="kcr-p kcr-quote">{plan.changes}</p>}
              <ul className="kcr-diff" data-testid="crucible-diff">
                {plan.mods.added.map((m) => <li key={"a" + m.id} className="add"><b>+</b> {modName(m.id, m.name)} {m.version}</li>)}
                {plan.mods.updated.map((m) => <li key={"u" + m.id} className="upd"><b>~</b> {modName(m.id, m.name)} {m.from} → {m.to}</li>)}
                {plan.mods.removed.map((m) => <li key={"r" + m.id} className="rem"><b>−</b> {t("crucible.update.removedKept", { name: modName(m.id, m.name) })}</li>)}
                {plan.layer.changed && <li className="upd"><b>~</b> {t("crucible.update.packData")}</li>}
              </ul>
              {(keptKeys > 0 || yours > 0 || dataEdits > 0) && <p className="kcr-p k-muted" data-testid="crucible-kept">
                {t("crucible.update.keptLine", { list: keptWords(keptKeys, dataEdits, yours) })}</p>}
              {renamed.map((f) => <p key={"rn" + f.path} className="k-hint" data-testid="crucible-renamed">{t("crucible.update.renamed", { from: f.renamedFrom!, to: f.path })}</p>)}
              {overlaps.length > 0 && (
                <div className="kcr-conflicts" data-testid="crucible-overlaps">
                  <div className="kcr-label">{t("crucible.update.stillWins", { count: overlaps.length })}</div>
                  {overlaps.map((o) => (
                    <div key={o.key} className="kcr-conflict">
                      <p className="k-hint"><span className="k-mono">{[o.target, o.field].filter(Boolean).join(" · ")}</span>{" "}
                        {o.changed ? t("crucible.update.dataChanged", { pack: show(o.pack), mine: show(o.mine) }) : t("crucible.update.dataSame", { pack: show(o.pack), mine: show(o.mine) })}</p>
                      <label className="kcr-tick"><input type="checkbox" checked={drop.includes(o.key)} data-testid="crucible-drop-mine"
                        onChange={(e) => setDrop((x) => (e.target.checked ? [...x, o.key] : x.filter((k) => k !== o.key)))} />
                        <span>{t("crucible.update.dropMine", { value: show(o.pack) })}</span></label>
                    </div>
                  ))}
                </div>
              )}
              {active && !waits && <p className="k-hint" data-testid="crucible-saves-first">{t("crucible.update.savesFirst")}</p>}
              {q.data && q.data.download > 0 && <p className="k-hint">{t("crucible.update.download", { size: fmtBytes(q.data.download) })}</p>}
              {conflicts.length > 0 && (
                <div className="kcr-conflicts" data-testid="crucible-conflicts">
                  <div className="kcr-label">{t("crucible.update.needsYou", { count: conflicts.length })}</div>
                  {conflicts.map((c) => (
                    <fieldset key={c.key2} className="kcr-conflict">
                      <legend><span className="k-mono">{c.file}</span> “{c.key}”</legend>
                      <p className="k-hint">{t("crucible.update.both", { pack: show(c.pack), mine: show(c.mine) })}</p>
                      <label className="kcr-tick"><input type="radio" name={c.key2} checked={choice[c.key2] === "pack"} onChange={() => setChoice((x) => ({ ...x, [c.key2]: "pack" }))} data-testid="crucible-take-pack" />
                        <span>{t("crucible.update.takePack", { value: show(c.pack) })}</span></label>
                      <label className="kcr-tick"><input type="radio" name={c.key2} checked={choice[c.key2] === "mine"} onChange={() => setChoice((x) => ({ ...x, [c.key2]: "mine" }))} data-testid="crucible-keep-mine" />
                        <span>{t("crucible.update.keepMine", { value: show(c.mine) })}</span></label>
                    </fieldset>
                  ))}
                </div>
              )}
              {queued.data && !waits && <p className="k-hint" data-testid="crucible-queued">{t("crucible.update.queuedHint", { version: queued.data.version })}</p>}
              {waits && <p className="k-hint" data-testid="crucible-while-running">{t("crucible.update.whileRunning")}</p>}
              {open.length > 0 && <p className="k-hint" data-testid="crucible-choose-first">{t("crucible.update.chooseFirst")}</p>}
            </>
          )}
        {q.isLoading && !busy && <Skeleton lines={3} />}
      </div>
    </Modal>
  );
}
