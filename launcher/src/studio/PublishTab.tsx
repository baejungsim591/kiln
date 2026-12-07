// Publish (DESIGN 3.6): the next version to Crucible through the launcher's Crucible client: version, what changed, the
// game build it was tested with, link-only or public, the checks of the pack analysis, and for public packs the
// attestation. An update with unchanged credits is two clicks (this tab, Publish). Earlier versions are listed with
// "Put on a server": the server pack from that version (its server part on one of the launcher's servers and the
// player modpack built from it), and Save as file.
import { useEffect, useState } from "react";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import * as api from "../api/commands";
import type { GameId, PackServerInstallPlan, PackServerInstallResult, ServerExactOptions, Studio, StudioPublishResult, StudioVisibility } from "../api/commands";
import { confirm } from "../admin/ui";
import { AskHost, EffectBadges, askFirst } from "../pages/servers/ServerModsPanes";
import { askOf, joinAsk } from "../pages/servers/serverModsModel";
import { undoRemoval } from "../pages/servers/serverModsFlows";
import { runFlow } from "../pages/servers/serverActions";
import { stepStart, stepStop } from "../pages/servers/serverFlows";
import { useGame } from "../api/hooks";
import { useT } from "../i18n";
import { useCommunityUi } from "../community/state";
import { copyText, crucibleError, shortLink, useCrucibleStatus } from "../crucible/state";
import { Banner, Button, Field, Modal, Select, TextArea, TextInput, fmtAgo, pickPaths, runTask, toast } from "../ui";
import { analyze, refreshStudio, sk, toneWord, useAnalysisOf } from "./state";
import { useMarkUnsaved } from "../shell/unsaved";

export default function PublishTab({ studio: st, gameId }: { studio: Studio; gameId: GameId | null }) {
  const t = useT();
  const qc = useQueryClient();
  const status = useCrucibleStatus();
  const { game } = useGame();
  const s = st.source;
  const an = useAnalysisOf(st);
  const [version, setVersion] = useState(s.version);
  const [changes, setChanges] = useState(s.changes ?? "");
  const [summary, setSummary] = useState(s.summary ?? "");
  // what the creator asked for last (a public pack Crucible did not take yet stays asked for: Make public)
  const [vis, setVis] = useState<StudioVisibility>(s.visibility ?? s.published?.visibility ?? "link");
  const [gone, setGone] = useState(false);
  const [visBusy, setVisBusy] = useState(false);
  const [visNeeds, setVisNeeds] = useState<string[]>([]);
  // a pack published public before was attested then: unchanged credits need no new tick (two clicks to update)
  const [attest, setAttest] = useState(s.published?.visibility === "public");
  const build = game?.buildId ? Number(game.buildId) : null;
  const [tested, setTested] = useState(true);
  const [busy, setBusy] = useState(false);
  const [done, setDone] = useState<StudioPublishResult | null>(null);
  const [server, setServer] = useState<string | null>(null);
  useEffect(() => { setVersion(s.version); }, [s.version]);
  const request = { version, changes: changes.trim() || null, visibility: vis, attest, gameBuilds: tested && build ? [build] : [], fresh: gone };
  const needs = useQuery({ queryKey: ["studio_publish_check", s.id, request, s.updated], queryFn: () => api.studioPublishCheck(s.id, request), retry: false });
  const summaryDirty = (summary.trim() || null) !== (s.summary ?? null);
  // typed and not saved or published yet: the launcher update's own restart waits (shell/unsaved.ts)
  useMarkUnsaved("studio", summaryDirty || changes !== (s.changes ?? ""));
  const publish = async () => {
    setBusy(true);
    setDone(null);
    try {
      if (summaryDirty) qc.setQueryData(sk.get(s.id), await api.studioSave(s.id, { ...s, summary: summary.trim() || null }));
      const r = await runTask<StudioPublishResult>(() => api.studioPublish(s.id, request, gameId), { quiet: true });
      setDone(r);
      setGone(false);
      // published: the backend cleared the source's notes, and the typed ones are no unsaved work any more
      setChanges("");
      setVisNeeds(r.needs);
      refreshStudio(qc, s.id);
      const copied = await copyText(r.pack.url);
      toast.ok(r.public ? t("studio.publish.donePublic", { version: r.version.version }) : t("studio.publish.doneLink", { version: r.version.version }),
        (copied ? t("studio.publish.copied") + " " : "") + shortLink(r.pack.url));
    } catch (e) {
      const k = api.toKilnError(e);
      if (k.code === "auth_failed") useCommunityUi.getState().openSignIn(false);
      // deleted or taken down on Crucible: never quietly a new pack; the creator chooses it
      if ((k.detail as { gone?: boolean } | undefined)?.gone) setGone(true);
      toast.error(crucibleError(k), t("studio.publish.failed"));
    } finally { setBusy(false); }
  };
  const saveFile = async () => {
    const dir = api.isTauri() ? (await pickPaths({ directory: true, title: t("crucible.save.pick"), kind: "studioPackSave" }))?.[0] : (await api.loadMock()).mockPickFolder();
    if (!dir) return;
    try {
      const r = await runTask<api.BuiltPack>(() => api.studioBuild(s.id, dir), { failed: t("crucible.save.failed", { name: s.name }) });
      toast.ok(t("crucible.save.done", { name: s.name }), r.file);
    } catch { /* toasted */ }
  };
  /** Make public / Link only for a published pack, without a new version. */
  const setVisibility = async (to: StudioVisibility) => {
    setVisBusy(true);
    try {
      if (summaryDirty) qc.setQueryData(sk.get(s.id), await api.studioSave(s.id, { ...s, summary: summary.trim() || null }));
      const r = await api.studioSetVisibility(s.id, to, attest);
      setVisNeeds(r.needs);
      refreshStudio(qc, s.id);
      if (r.public) toast.ok(t("studio.publish.isPublic"), shortLink(r.pack.url));
      else if (to === "link") toast.ok(t("studio.publish.isLink"));
    } catch (e) {
      const k = api.toKilnError(e);
      if (k.code === "auth_failed") useCommunityUi.getState().openSignIn(false);
      toast.error(crucibleError(k), t("studio.publish.failed"));
    } finally { setVisBusy(false); }
  };
  const visDiffers = !!s.published && !s.published.versions.every((v) => v.pending) && s.published.visibility !== vis;
  const report = an.report;
  const signedIn = !!status.data?.signedIn;
  const blocking = needs.data ?? [];
  const checks = report ? [
    [t("studio.publish.check.format"), report.findings.some((f) => f.level === "error" && /^(format|zip|index|entry|kdh1|hash)/.test(f.code)) ? "err" : "ok"],
    [t("studio.publish.check.sizes"), report.findings.some((f) => f.code.startsWith("size")) ? "warn" : "ok"],
    [t("studio.publish.check.blocked"), report.mods.some((m) => m.blocked) ? "err" : "ok"],
    [t("studio.publish.check.code", { count: report.findings.filter((f) => f.code.startsWith("code")).length }), report.findings.some((f) => f.code.startsWith("code")) ? "note" : "ok"],
    [t("studio.publish.check.lint", { count: report.summary.warnings }), report.summary.errors ? "err" : report.summary.warnings ? "warn" : "ok"],
  ] as [string, string][] : [];
  return (
    <section className="kst-section" data-testid="studio-publish">
      {!signedIn && (
        <Banner tone="info" title={t("studio.publish.signInTitle")} actions={<Button size="s" variant="primary" onClick={() => useCommunityUi.getState().openSignIn(false)} data-testid="studio-signin">{t("crucible.share.signIn")}</Button>}>
          {t("studio.publish.signIn")}
        </Banner>
      )}
      <div className="kst-form">
        <Field label={t("studio.publish.version")}><TextInput value={version} onChange={(e) => setVersion(e.target.value)} mono data-testid="studio-version" /></Field>
        <Field label={t("studio.publish.changes")}><TextArea value={changes} onChange={(e) => setChanges(e.target.value)} rows={2} placeholder={t("studio.publish.changesPh")} data-testid="studio-changes" /></Field>
        {build && <label className="kst-tick"><input type="checkbox" className="k-check" checked={tested} onChange={(e) => setTested(e.target.checked)} />{t("studio.publish.tested", { build })}</label>}
        <div className="kst-row" role="radiogroup" aria-label={t("studio.publish.visibility")}>
          <span className="kst-label">{t("studio.publish.visibility")}</span>
          <label className="kst-tick"><input type="radio" name="vis" checked={vis === "public"} onChange={() => setVis("public")} data-testid="studio-vis-public" />{t("studio.publish.public")}</label>
          <label className="kst-tick"><input type="radio" name="vis" checked={vis === "link"} onChange={() => setVis("link")} data-testid="studio-vis-link" />{t("studio.publish.link")}</label>
        </div>
        {vis === "public" && (
          <>
            <Field label={t("studio.publish.summary")} hint={t("studio.publish.summaryHint")}>
              <TextInput value={summary} onChange={(e) => setSummary(e.target.value)} maxLength={256} data-testid="studio-summary" />
            </Field>
            <label className="kst-tick"><input type="checkbox" className="k-check" checked={attest} onChange={(e) => setAttest(e.target.checked)} data-testid="studio-attest" />{t("studio.publish.attest")}</label>
          </>
        )}
      </div>
      <div className="kst-checks" data-testid="studio-checks">
        <span className="kst-label">{t("studio.publish.checks")}</span>
        {an.running && !report ? <span className="kst-dim">{t("studio.mods.checking")}</span> : an.error ? <span className="kst-warn-text">{an.error}</span>
          : checks.map(([label, tone]) => <span key={label} className={"kst-check kst-check-" + tone}>{label}<span className="kst-dim">· {t(toneWord(tone))}</span></span>)}
        <Button size="s" variant="ghost" loading={an.running} onClick={() => void analyze(s.id, st.revision)}>{t("studio.recheck")}</Button>
      </div>
      {blocking.filter((n) => !(summaryDirty && n.includes("summary"))).length > 0 && (
        <ul className="kst-needs" data-testid="studio-needs">{blocking.map((n) => <li key={n}>{n}</li>)}</ul>
      )}
      <div className="kst-row">
        <Button variant="primary" loading={busy} disabled={!signedIn || (blocking.length > 0 && !(summaryDirty && blocking.every((n) => n.includes("summary"))))}
          onClick={() => void publish()} data-testid="studio-publish-go">{gone ? t("studio.publish.goFresh") : t("studio.publish.go")}</Button>
        {visDiffers && (
          <Button loading={visBusy} disabled={!signedIn || (vis === "public" && blocking.some((n) => !n.includes("published already")))}
            onClick={() => void setVisibility(vis)} data-testid="studio-set-visibility">{vis === "public" ? t("studio.publish.makePublic") : t("studio.publish.makeLink")}</Button>
        )}
        <Button variant="ghost" onClick={() => void saveFile()} data-testid="studio-save-file">{t("studio.publish.saveFile")}</Button>
      </div>
      {gone && <Banner tone="warn" title={t("studio.publish.goneTitle")}>{t("studio.publish.gone")}</Banner>}
      {visNeeds.length > 0 && !done?.public && (
        <Banner tone="warn" title={t("studio.publish.notYetPublic")}><ul className="kst-needs" data-testid="studio-vis-needs">{visNeeds.map((n) => <li key={n}>{n}</li>)}</ul></Banner>
      )}
      {done && (
        <Banner tone={done.public || vis === "link" ? "ok" : "warn"} title={done.public ? t("studio.publish.isPublic") : t("studio.publish.isLink")}>
          <span data-testid="studio-published-link">{shortLink(done.pack.url)}</span> · <span className="kcr-code">{done.pack.code}</span>

        </Banner>
      )}
      {s.published && (
        <div className="kst-history" data-testid="studio-history">
          <h3 className="kst-h3">{t("studio.publish.history")}</h3>
          <ul>
            {[...s.published.versions].reverse().filter((v) => !v.pending).map((v) => (
              <li key={v.id} className="kst-row kst-between" data-testid={"studio-version-" + v.version}>
                <span><span className="kst-mono">{v.version}</span> <span className="kst-dim">{v.visibility === "public" ? t("studio.state.public") : t("studio.state.link")} · {fmtAgo(v.published)}</span></span>
                <Button size="s" variant="ghost" disabled={!v.file} onClick={() => setServer(v.version)} data-testid={"studio-server-pack-" + v.version}>{t("studio.publish.toServer")}</Button>
              </li>
            ))}
          </ul>
          {s.published.url && <p className="kst-p kst-dim">{shortLink(s.published.url)}{s.published.code ? " · " + s.published.code : ""}</p>}
        </div>
      )}
      {server && <ServerPack studio={st} version={server} onClose={() => setServer(null)} />}
    </section>
  );
}

/** "Put on a server": a server pack from a version. (0.2.0-dev.32.25) The preview says what goes on and what comes off the
 *  server (into the launcher's backups, the ones that change skill costs marked); taking one of those off, adding a mod
 *  that changes characters when players join, and stopping the running server each ask first; the result has Undo. */
function ServerPack({ studio: st, version, onClose }: { studio: Studio; version: string; onClose: () => void }) {
  const t = useT();
  const qc = useQueryClient();
  const servers = useQuery({ queryKey: ["server_list"], queryFn: api.serverList, retry: false });
  const local = (servers.data ?? []).filter((s) => s.kind !== "remote");
  const [pick, setPick] = useState("");
  const [busy, setBusy] = useState(false);
  const target = local.find((s) => s.id === pick) ?? local[0];
  const plan = useQuery({
    queryKey: ["studio_server_pack_plan", st.source.id, version, target?.id],
    queryFn: () => runTask<PackServerInstallPlan>(() => api.studioServerPackPlan(st.source.id, version, target!.id), { quiet: true }),
    // a task that reads the pack: once per open and server, not on every focus
    enabled: !!target, retry: false, refetchOnWindowFocus: false,
  });
  const p = plan.data;
  const done = (r: PackServerInstallResult, server: { id: string; name: string }) => {
    const removed = (r.removed ?? []).map((m) => m.name || m.id);
    const detail = [removed.length ? t("studio.serverPack.removed", { names: removed.join(", ") }) : "",
      r.kept?.length ? t("studio.serverPack.kept", { names: r.kept.join(", ") }) : "", ...(r.notes ?? [])].filter(Boolean).join(" ");
    const backup = r.backup;
    const actions = backup ? [{ label: t("servers.mods.undo"), onClick: () => void undoRemoval({ id: server.id, name: server.name, qc, running: false }, backup) }] : [];
    toast.ok(t("studio.serverPack.done", { version }), detail || (r.modpack?.file ?? undefined), backup ? { ms: 20_000, actions } : {});
  };
  const go = async () => {
    if (!target) return;
    const server = { id: target.id, name: target.name };
    const answers: ServerExactOptions = {};
    if (p) {
      // taking off a mod that changes skill costs resets the talent trees bought at its prices: keeping it is the main choice
      const costs = p.remove.filter((m) => m.effects?.skillCosts?.length);
      if (costs.length) {
        const names = costs.map((m) => m.name || m.id).join(", ");
        const a = await askFirst({ what: "remove", server: target.name, others: 1, keepLabel: t("studio.serverPack.keep", { names }),
          ask: { byHand: [], skillCosts: costs.map((m) => ({ id: m.id, name: m.name || m.id, where: m.effects?.skillCosts ?? [] })), changesCharacters: [] } });
        if (!a) return;
        if (a === "keep") answers.keep = costs.map((m) => ({ kind: m.kind, folder: m.folder }));
        else answers.skillCosts = true;
      }
      const chars = p.add.filter((i) => i.effects?.changesCharacters);
      const byHand = p.add.filter((i) => i.byHand);
      if (chars.length || byHand.length) {
        const a = await askFirst({ what: "add", server: target.name, others: 0, ask: { byHand: byHand.map((i) => i.name), skillCosts: [],
          changesCharacters: chars.map((i) => joinAsk(i.entry.id, i.name, i.effects ?? {})) } });
        if (a !== "yes") return;
        answers.changesCharacters = chars.length > 0;
        answers.replaceByHand = byHand.length > 0;
      }
    }
    if (p?.running) {
      // a stop disconnects the players: asked first
      if (!(await confirm({ title: t("studio.serverPack.stopTitle", { server: target.name }), body: t("studio.serverPack.stopText"), ok: t("studio.serverPack.stopGo") }))) return;
      onClose();
      await runFlow(qc, target.id, {
        kind: "mods", title: t("studio.serverPack.flowTitle", { server: target.name }), done: t("studio.serverPack.done", { version }),
        steps: [stepStop(target.id), { key: "pack", label: t("studio.serverPack.stepPack"), run: () => api.studioServerPack(st.source.id, version, target.id, answers), result: true, phase: "updating" },
          stepStart(target.id, true)],
        after: (r: unknown) => done(r as PackServerInstallResult, server),
      });
      return;
    }
    setBusy(true);
    try {
      let r: PackServerInstallResult;
      try {
        r = await runTask<PackServerInstallResult>(() => api.studioServerPack(st.source.id, version, target.id, answers), { quiet: true });
      } catch (e) {
        // the server's mods changed since the preview: the backend asks for what it found
        const more = askOf(e);
        if (!more) throw e;
        const a = await askFirst({ what: more.skillCosts.length ? "remove" : "add", server: target.name, ask: more, others: 0 });
        if (a !== "yes") return;
        r = await runTask<PackServerInstallResult>(() => api.studioServerPack(st.source.id, version, target.id,
          { ...answers, skillCosts: true, changesCharacters: true, replaceByHand: true }), { quiet: true });
      }
      done(r, server);
      onClose();
    } catch (e) { toast.error(e, t("studio.serverPack.failed")); } finally { setBusy(false); void qc.invalidateQueries({ queryKey: ["server_mods", target.id] }); }
  };
  const warned = (p?.remove ?? []).filter((m) => m.effects?.skillCosts?.length).length;
  return (
    <Modal open onClose={onClose} title={t("studio.serverPack.title", { name: st.source.name, version })}
      footer={<><Button variant="ghost" onClick={onClose}>{t("common.cancel")}</Button>
        <Button variant="primary" loading={busy} disabled={!local.length || plan.isLoading} onClick={() => void go()} data-testid="studio-server-pack-go">{t("studio.serverPack.go")}</Button></>}>
      <p className="kst-p">{t("studio.serverPack.lead")}</p>
      {local.length === 0 ? <p className="kst-p kst-dim">{t("studio.server.none")}</p>
        : <Select value={target?.id ?? ""} onChange={setPick} aria-label={t("studio.server.pick")} options={local.map((s) => ({ value: s.id, label: s.name }))} data-testid="studio-server-pick" />}
      {plan.isLoading && <p className="kst-p kst-dim">{t("studio.serverPack.checking")}</p>}
      {p && (
        <div className="k-stack" style={{ gap: 8, marginTop: 8 }} data-testid="studio-server-pack-preview">
          {p.add.length > 0 && (
            <div data-testid="studio-server-pack-on">
              <h4 className="kst-h3">{t("studio.serverPack.goesOn")}</h4>
              <ul>{p.add.map((i) => <li key={i.entry.kind + ":" + i.entry.id}>{i.name} <span className="kst-dim">{i.entry.version}</span> <EffectBadges changesCharacters={i.effects?.changesCharacters} changesCharactersIn={i.effects?.changesCharactersIn} world={i.effects?.changesWorldOnly} /></li>)}</ul>
            </div>
          )}
          {p.remove.length > 0 && (
            <div data-testid="studio-server-pack-off">
              <h4 className="kst-h3">{t("studio.serverPack.comesOff")}</h4>
              <ul>{p.remove.map((m) => (
                <li key={m.kind + ":" + m.folder} data-warn={m.effects?.skillCosts?.length ? "skill-costs" : undefined}>
                  {m.name || m.id} {m.version && <span className="kst-dim">{m.version}</span>} <EffectBadges skillCosts={m.effects?.skillCosts} />
                </li>
              ))}</ul>
              <p className="kst-p kst-dim">{t("studio.serverPack.offNote")}</p>
            </div>
          )}
          {warned > 0 && <Banner tone="warn" title={t("servers.mods.ask.costsTitle", { name: p.remove.filter((m) => m.effects?.skillCosts?.length).map((m) => m.name || m.id).join(", ") })}>{t("servers.mods.ask.costsText")}</Banner>}
          {p.running && <Banner tone="info" title={t("studio.serverPack.runningTitle")}>{t("studio.serverPack.running")}</Banner>}
        </div>
      )}
      <AskHost />
    </Modal>
  );
}
