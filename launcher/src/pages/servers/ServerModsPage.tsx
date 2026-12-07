// /servers/:id/mods: the server's mods, one page for the files and the running server. Two panes (owner 12-06,
// 0.2.0-dev.32.25: "Add from library", replacing "Sync from the library"): the server's mods on the left, the Library on
// the right. Drag a Library mod onto the server's pane to put it on (or replace the version there), drag a server mod
// onto the Library pane to take it off; pick several to drag or act on them at once. The table lists every mod in the
// server folder (server_mods: kiln/mods folders and .kiln packages, kiln/native, the engines' folders; put there by
// hand too) with what the running Kiln says about each (admin op `mods`): the icon switches it for the next start; a
// right click (or ···) has Switch on/off, Update to…, Remove, Show in files, Copy path/id, its settings and log, and
// Reload/Unload/Load while the server runs. Remove never deletes: the mod goes into the launcher's backups with an Undo
// (kiln_manage::server::manage), its settings and data stay; a mod that changes skill costs asks first (players' talent
// trees reset at their next join without it). Kiln.Admin can't come off or go out. "Match a profile…" makes the
// server's mods a profile's, after a preview. The aside acts on the selected mod (reload, unload, load, run its tests:
// mod_reload, mod_unload, mod_load, mod_test) and shows its facts.
// (0.2.0-dev.31.31, Genshi) Files dropped on the page, or picked with "Add mods", go into this server's folder after
// a plan of what goes where (ServerModsDrop.tsx); a remote server's page says why it can't take them.
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { GripVertical, MoreHorizontal, X } from "lucide-react";
import { useMemo, useState } from "react";
import { useNavigate, useParams } from "react-router-dom";
import { create } from "zustand";
import { invalidateAdmin, useAdminCall, useAdminQuery, useHasOp, useInAdminProvider } from "../../api/admin";
import * as api from "../../api/commands";
import type { LibraryVersion, ServerMod } from "../../api/commands";
import { useLibrary } from "../../api/hooks";
import { confirm } from "../../admin/ui";
import type { KilnMod, ModOpResult, TestReport } from "../../admin/types";
import { IconSwitch } from "../../shell/modIcons";
import {
  Banner, Button, IconButton, KeyValue, Menu, NameId, Page, PageHeader, Table, Toggle, WellInput, fmtAgo, shortHash, toast, type Column, type MenuItem, type Tone,
} from "../../ui";
import { sk, useServer, useServerStatus } from "./serverApi";
import { RemoteAddNote, ServerAddDialog, ServerDropVeil, pickMods, useServerDrop } from "./ServerModsDrop";
import { isRemote } from "./serverAddMods";
import { WEB_PANEL_MOD_IDS } from "./webPanelMod";
import { copyText, openServerPath } from "./ServerFolder";
import { AskHost, DragChip, EffectBadges, LibraryPane, MatchDialog, PaneDrop, VersionDialog, useModDrag, type DragLoad, type PaneName } from "./ServerModsPanes";
import { addToServer, applyMatch, removeFromServer, switchMod, type ModsServer } from "./serverModsFlows";
import {
  entryKey, entryOf, isAdmin, isPackage, joinPath, joinText, joinTitle, libraryRows, modKey, modName, modPath, packageConflicts, refOf, updateChoices, type LibraryRow,
} from "./serverModsModel";
import { useT } from "../../i18n";

const TICK_MS = 1000 / 24.5;
const STATE_TONE: Record<string, Tone> = { Loaded: "ok", Failed: "err", Disabled: "warn", Unloaded: "idle", Skipped: "idle", Pending: "idle" };

/** Test reports per server and mod, kept while the launcher runs. */
const useTests = create<{ by: Record<string, TestReport & { at: number }> }>(() => ({ by: {} }));

interface Row {
  key: string;
  id: string;
  name: string;
  folder: string | null;
  disk: ServerMod | null;
  live: KilnMod | null;
}

/** What the running server's Kiln.Admin does to a mod (the row menus' Reload, Unload, Load). */
interface LiveOps {
  reload: (id: string) => Promise<ModOpResult>;
  unload: (id: string) => Promise<ModOpResult>;
  load: (folder: string) => Promise<ModOpResult>;
}

export default function ServerModsPage() {
  const { id = "" } = useParams();
  const st = useServerStatus(id);
  const inside = useInAdminProvider();
  if (st.data?.state === "running" && inside) return <LiveMods id={id} />;
  return <ModsView id={id} live={null} ops={null} />;
}

function LiveMods({ id }: { id: string }) {
  const has = useHasOp("mods");
  const mods = useAdminQuery<KilnMod[]>("mods", {}, { refetchInterval: 5000, enabled: has });
  const reload = useAdminCall<ModOpResult>("mod_reload");
  const unload = useAdminCall<ModOpResult>("mod_unload");
  const load = useAdminCall<ModOpResult>("mod_load");
  const ops: LiveOps = {
    reload: (mid) => reload.mutateAsync({ id: mid }),
    unload: (mid) => unload.mutateAsync({ id: mid }),
    load: (folder) => load.mutateAsync({ folder }),
  };
  return <ModsView id={id} live={has ? mods.data ?? [] : null} liveError={mods.error?.message} ops={has ? ops : null} />;
}

function ModsView({ id, live, liveError, ops }: { id: string; live: KilnMod[] | null; liveError?: string; ops: LiveOps | null }) {
  const t = useT();
  const qc = useQueryClient();
  const nav = useNavigate();
  const disk = useQuery({ queryKey: sk.mods(id), queryFn: () => api.serverMods(id), retry: false, refetchInterval: 15_000 });
  const lib = useLibrary(null);
  const [q, setQ] = useState("");
  const [lq, setLq] = useState("");
  const [sel, setSel] = useState<string | null>(null);
  const [picked, setPicked] = useState<Set<string>>(new Set());
  const [libPicked, setLibPicked] = useState<Set<string>>(new Set());
  const [version, setVersion] = useState<{ title: string; name: string; choices: { version: LibraryVersion; current: boolean }[]; onPick: (v: LibraryVersion) => void } | null>(null);
  const [matching, setMatching] = useState(false);
  const [busy, setBusy] = useState(false);
  const srv = useServer(id);
  const st = useServerStatus(id);
  const remote = isRemote(srv.data);
  const name = srv.data?.name ?? id;
  const dir = srv.data?.dir ?? null;
  const ms: ModsServer = { id, name, qc, running: st.data?.state === "running" || live !== null };
  const [adding, setAdding] = useState<string[] | null>(null);
  const take = (paths: string[]) => {
    if (remote) toast.info(t("servers.addMods.remoteTitle"), t("servers.addMods.remote", { host: srv.data?.remote?.host ?? "?" }));
    else if (paths.length) setAdding(paths);
  };
  const drop = useServerDrop(take, !adding && !version && !matching);
  const kilnwarden = !!live?.some((m) => (WEB_PANEL_MOD_IDS as readonly string[]).includes(m.id) && m.state === "Loaded");
  const rows = useMemo<Row[]>(() => {
    const out: Row[] = [];
    const used = new Set<KilnMod>();
    for (const d of disk.data ?? []) {
      const l = live?.find(m => m.folder === d.folder) ?? (d.folderConflict ? null : live?.find(m => m.id === d.id)) ?? null;
      if (l) used.add(l);
      out.push({ key: modKey(d), id: d.id, name: l?.name ?? modName(d), folder: d.folder, disk: d, live: l });
    }
    for (const l of live ?? []) if (!used.has(l)) out.push({ key: `live:${l.id}`, id: l.id, name: l.name, folder: l.folder ?? null, disk: null, live: l });
    return out;
  }, [disk.data, live]);
  const shown = q ? rows.filter((r) => `${r.id} ${r.name} ${r.live?.state ?? ""}`.toLowerCase().includes(q.toLowerCase())) : rows;
  // the facts of the row the player clicked, below the list (none until one is clicked: the list keeps the room)
  const cur = rows.find((r) => r.key === sel) ?? null;
  const library = lib.data ?? [];
  const libAll = useMemo(() => libraryRows(library, disk.data ?? []), [library, disk.data]);
  const libShown = useMemo(() => (lq ? libraryRows(library, disk.data ?? [], lq) : libAll), [library, disk.data, lq, libAll]);
  const refresh = () => { qc.invalidateQueries({ queryKey: sk.mods(id) }); void invalidateAdmin(qc, id, ["mods"]); };
  const conflicts = packageConflicts(disk.data ?? []);
  const canWrite = !remote && !busy;

  // ---------------------------------------------------------------- actions
  const act = async (f: () => Promise<unknown>) => { setBusy(true); try { await f(); } finally { setBusy(false); } };
  const addRows = (list: LibraryRow[]) => act(async () => {
    const refs = list.filter((r) => r.version && r.state !== "notNeeded").map((r) => refOf(r.entry, r.version!));
    if (await addToServer(ms, refs)) setLibPicked(new Set());
  });
  const removeRows = (list: Row[]) => act(async () => {
    const mods = list.map((r) => r.disk).filter((m): m is ServerMod => !!m);
    if (await removeFromServer(ms, mods)) setPicked(new Set());
  });
  const enable = (r: Row, on: boolean) => { if (r.disk) void act(() => switchMod(ms, r.disk!, on, !!live)); };
  const pickVersion = (title: string, nm: string, choices: { version: LibraryVersion; current: boolean }[], go: (v: LibraryVersion) => void) =>
    setVersion({ title, name: nm, choices, onPick: (v) => { setVersion(null); go(v); } });
  const updateTo = (r: Row) => {
    const m = r.disk;
    const e = m && entryOf(library, m);
    if (!m || !e) return;
    pickVersion(t("servers.mods.version.title", { name: r.name }), r.name, updateChoices(e, m), (v) => void act(() => addToServer(ms, [refOf(e, v)])));
  };
  const otherVersion = (l: LibraryRow) => {
    const m = l.onServer[0] ?? null;
    pickVersion(t("servers.mods.version.addTitle", { name: l.entry.name, server: name }), l.entry.name,
      m ? updateChoices(l.entry, m) : l.entry.versions.map((v) => ({ version: v, current: false })), (v) => void act(() => addToServer(ms, [refOf(l.entry, v)])));
  };
  const drag = useModDrag((load: DragLoad, to: PaneName) => {
    if (!canWrite) return;
    if (load.from === "library" && to === "server") void addRows(libAll.filter((r) => load.keys.includes(entryKey(r.entry))));
    if (load.from === "server" && to === "library") void removeRows(rows.filter((r) => load.keys.includes(r.key)));
  });
  const pickedRows = rows.filter((r) => picked.has(r.key) && r.disk);
  const loadOf = (r: Row): DragLoad | null => {
    if (!r.disk || !canWrite || isAdmin(r.disk)) return null;
    const keys = picked.has(r.key) ? pickedRows.filter((x) => !isAdmin(x.disk!)).map((x) => x.key) : [r.key];
    return { from: "server", keys, label: keys.length > 1 ? t("servers.mods.dragMany", { count: keys.length }) : r.name };
  };
  const pick = (k: string, on: boolean) => { const next = new Set(picked); if (on) next.add(k); else next.delete(k); setPicked(next); };

  const liveDone = (r: ModOpResult, mid: string) => {
    const also = (r.affected ?? []).filter((x) => x !== mid);
    if (r.ok) toast.ok(r.message || t("common.done"), also.length ? t("servers.mods.also", { list: also.join(", ") }) : undefined);
    else toast.error({ message: r.message || t("servers.mods.failed") });
  };
  const liveRun = (f: () => Promise<ModOpResult>, mid: string) => void act(async () => { try { liveDone(await f(), mid); } catch (e) { toast.error(e); } finally { refresh(); } });
  const menuFor = (r: Row): MenuItem[] => {
    const m = r.disk;
    const admin = !!m && isAdmin(m);
    const path = m ? modPath(m) : null;
    const e = m ? entryOf(library, m) : null;
    const l = r.live;
    const items: MenuItem[] = [];
    if (m) {
      items.push(
        { label: m.enabled ? t("servers.mods.menu.off") : t("servers.mods.menu.on"), disabled: !canWrite || (admin && m.enabled), title: admin ? t("servers.mods.adminWhy") : undefined, onSelect: () => enable(r, !m.enabled) },
        { label: t("servers.mods.menu.updateTo"), disabled: !canWrite || !e || e.versions.length === 0, onSelect: () => updateTo(r) },
        { label: t("servers.mods.menu.remove"), danger: true, disabled: !canWrite || admin, title: admin ? t("servers.mods.adminWhy") : t("servers.mods.menu.removeHint"), onSelect: () => void removeRows([r]) },
      );
      if (path && dir && !remote) items.push({ label: t("servers.mods.menu.show"), sep: true, onSelect: () => openServerPath(dir, path) });
      if (path) items.push({ label: t("servers.mods.menu.copyPath"), sep: !dir || remote, onSelect: () => void copyText(dir && !remote ? joinPath(dir, path) : path, t("servers.mods.menu.pathCopied")) });
    }
    items.push({ label: t("servers.mods.menu.copyId"), sep: !m, onSelect: () => void copyText(r.id, t("servers.mods.menu.idCopied")) });
    items.push(
      { label: t("servers.mods.menu.settings"), sep: true, onSelect: () => nav(`/servers/${encodeURIComponent(id)}/configs?mod=${encodeURIComponent(r.id)}`) },
      { label: t("servers.mods.menu.log"), onSelect: () => nav(`/servers/${encodeURIComponent(id)}/logs?mod=${encodeURIComponent(r.id)}`) },
    );
    if (ops && l && !(l.id === "kiln-admin")) {
      if (["Loaded", "Disabled"].includes(l.state)) items.push({ label: t("servers.mods.reload"), sep: true, onSelect: () => liveRun(() => ops.reload(l.id), l.id) });
      if (l.state === "Loaded") items.push({ label: t("servers.mods.unload"), danger: true, onSelect: async () => {
        if (await confirm({ title: t("servers.mods.unloadTitle", { name: l.name }), body: <p>{t("servers.mods.unloadText")}</p>, ok: t("servers.mods.unload"), danger: true })) liveRun(() => ops.unload(l.id), l.id);
      } });
      if (["Unloaded", "Failed"].includes(l.state) && l.folder) items.push({ label: l.state === "Failed" ? t("servers.mods.tryAgain") : t("servers.mods.load"), sep: !["Loaded", "Disabled"].includes(l.state), onSelect: () => liveRun(() => ops.load(l.folder!), l.id) });
    }
    return items;
  };

  const loaded = live?.filter((m) => m.state === "Loaded").length ?? 0;
  const cost = (live ?? []).reduce((a, m) => a + (m.preMsPerStep ?? 0) + (m.postMsPerStep ?? 0), 0);
  const say = live
    ? t("servers.mods.sayLive", { loaded, total: rows.length, ms: cost.toFixed(2), pct: ((cost / TICK_MS) * 100).toFixed(1) })
    : t("servers.mods.sayStopped");
  const cols: Column<Row>[] = [
    { key: "pick", header: <span className="k-sr-only">{t("servers.mods.pickColumn")}</span>, width: "34px", render: (r) => (
      r.disk && !isAdmin(r.disk) ? <input type="checkbox" className="k-check" checked={picked.has(r.key)} aria-label={t("servers.mods.pickNamed", { name: r.name })}
        onClick={(e) => e.stopPropagation()} onChange={(e) => pick(r.key, e.target.checked)} /> : null
    ) },
    { key: "on", header: <span className="k-sr-only">{t("servers.mods.litNext")}</span>, width: "48px", render: (r) => (
      r.disk ? <IconSwitch kind={r.disk.kind ?? "kiln"} entry={r.disk.source} on={r.disk.enabled} name={r.name} disabled={!canWrite || (isAdmin(r.disk) && r.disk.enabled)}
        title={isAdmin(r.disk) && r.disk.enabled ? t("servers.mods.adminWhy") : undefined} onChange={(on) => enable(r, on)} /> : null
    ) },
    { key: "name", header: t("servers.modpack.mod"), sort: (a, b) => a.name.localeCompare(b.name), render: (r) => (
      <span className="k-srv-mod-name" {...drag.source(() => loadOf(r), !r.disk || !canWrite || isAdmin(r.disk))}>
        {r.disk && !isAdmin(r.disk) && canWrite && <span className="k-drag-grip" aria-hidden><GripVertical size={14} /></span>}
        <NameId name={r.name} id={r.id} dim={!!r.disk && !r.disk.enabled} />
        {(r.live?.version ?? r.disk?.version) && <span className="k-mono k-muted k-srv-mod-ver">{r.live?.version ?? r.disk?.version}</span>}
        {r.disk && isPackage(r.disk.folder) && <span className="k-badge k-tone-idle" title={r.disk.folder}>.kiln</span>}
        {r.disk && (r.disk.kind ?? "kiln") !== "kiln" && <span className="k-badge k-tone-idle">{r.disk.kind}</span>}
        {r.disk?.side === "client" && <span className="k-badge k-tone-warn">{t("servers.mods.clientOnly")}</span>}
        <EffectBadges skillCosts={r.disk?.effects?.skillCosts} changesCharacters={r.disk?.effects?.changesCharacters}
          changesCharactersIn={r.disk?.effects?.changesCharactersIn} world={r.disk?.effects?.changesWorldOnly} />
      </span>
    ) },
    { key: "state", header: t("servers.list.state"), width: "86px", render: (r) => {
      if (r.disk?.folderConflict) return <span className="k-tone-warn">{t("shell.mods.folderWins")}</span>;
      if (r.live) return <span className={`k-badge k-tone-${STATE_TONE[r.live.state] ?? "idle"}`}>{r.live.state}</span>;
      return <span className={`k-badge k-tone-${r.disk?.enabled ? "ember" : "idle"}`}>{r.disk?.enabled ? t("servers.mods.lit") : t("servers.mods.out")}</span>;
    } },
    ...(live ? [{ key: "cost", header: t("servers.mods.msTick"), width: "64px", align: "right" as const, render: (r: Row) => (r.live?.state === "Loaded" ? <span className="k-mono">{((r.live.preMsPerStep ?? 0) + (r.live.postMsPerStep ?? 0)).toFixed(2)}</span> : null) }] : []),
    { key: "more", header: <span className="k-sr-only">{t("servers.mods.actions")}</span>, width: "44px", render: (r) => (
      <span onClick={(e) => e.stopPropagation()}><Menu label={t("servers.mods.moreFor", { name: r.name })} icon={<MoreHorizontal />} size="s" items={menuFor(r)} /></span>
    ) },
  ];
  const addButton = (
    <Button size="s" disabled={remote || !api.isTauri()} title={remote ? t("servers.addMods.remoteTitle") : api.isTauri() ? t("servers.addMods.addHint") : t("ui.dropZone.needsDesktop")}
      onClick={() => void pickMods(take)}>{t("servers.addMods.add")}</Button>
  );
  const matchButton = <Button size="s" disabled={!canWrite} onClick={() => setMatching(true)} data-testid="match-profile">{t("servers.mods.match.button")}</Button>;
  return (
    <div ref={drop.ref} className="k-srv-drop" data-drop {...drop.props}>
    <Page fill>
      <PageHeader title={t("servers.mods.title")} sub={say} actions={<div className="k-row" style={{ gap: 8 }}>{matchButton}{addButton}</div>} />
      {remote && <RemoteAddNote id={id} host={srv.data?.remote?.host ?? null} kilnwarden={kilnwarden} />}
      {!remote && <span className="k-hint">{t("servers.addMods.dropHint", { name })}</span>}
      {liveError && <Banner tone="warn" title="Kiln.Admin">{liveError}</Banner>}
      {disk.error && !remote && <Banner tone="warn" title={t("servers.mods.files")}>{api.toKilnError(disk.error).message}</Banner>}
      {conflicts.map(({ pkg, folder }) => (
        <Banner key={pkg.folder} tone="warn" title={t("servers.mods.conflictTitle", { id: pkg.id })}
          actions={<Button size="s" disabled={!canWrite} onClick={() => void act(() => removeFromServer(ms, [pkg]))}>{t("servers.mods.conflictFix")}</Button>}>
          {t("servers.mods.conflictText", { folder: folder?.folder ?? pkg.id, pkg: pkg.folder })}
        </Banner>
      ))}
      <div className="k-srv-panes">
        <section ref={drag.zone("server")} className="k-srv-pane k-srv-own" aria-label={t("servers.mods.onServer", { server: name })} data-testid="server-pane">
          <WellInput label={t("servers.mods.filter")} value={q} onChange={(e) => setQ(e.target.value)} onClear={() => setQ("")} note={t("servers.mods.shownOf", { shown: shown.length, total: rows.length })} />
          {pickedRows.length > 0 && (
            <div className="k-srv-pickbar" role="toolbar" aria-label={t("servers.mods.picked")}>
              <span>{t("servers.mods.pickedCount", { count: pickedRows.length })}</span>
              <span className="k-spacer" />
              <Button size="s" disabled={!canWrite} onClick={() => void act(async () => { for (const r of pickedRows) if (!r.disk!.enabled) await switchMod(ms, r.disk!, true, !!live); })}>{t("servers.mods.menu.on")}</Button>
              <Button size="s" disabled={!canWrite} onClick={() => void act(async () => { for (const r of pickedRows) if (r.disk!.enabled && !isAdmin(r.disk!)) await switchMod(ms, r.disk!, false, !!live); })}>{t("servers.mods.menu.off")}</Button>
              <Button size="s" variant="danger" disabled={!canWrite} onClick={() => void removeRows(pickedRows)}>{t("servers.mods.removePicked", { count: pickedRows.length })}</Button>
              <Button size="s" variant="ghost" onClick={() => setPicked(new Set())}>{t("servers.mods.clearPicked")}</Button>
            </div>
          )}
          <div className="k-srv-pane-body">
            <Table aria-label={t("servers.mods.serverMods")} fill columns={cols} rows={shown} rowKey={(r) => r.key} selectedKey={cur?.key ?? null} onRowClick={(r) => setSel(r.key)}
              rowClass={(r) => (picked.has(r.key) ? "picked" : undefined)}
              empty={disk.isLoading ? t("servers.mods.reading") : t("servers.mods.empty")} />
            <PaneDrop at={drag.at} pane="server" text={t("servers.mods.dropAdd", { server: name })} />
          </div>
          {cur && (
            <aside className="k-srv-detail" aria-label={t("servers.mods.selected")}>
              <IconButton className="k-srv-detail-close" size="s" label={t("common.close")} icon={<X />} onClick={() => setSel(null)} />
              <ModDetail id={id} row={cur} live={!!live} canWrite={canWrite} onEnable={(on) => enable(cur, on)} onDone={refresh} />
            </aside>
          )}
        </section>
        <LibraryPane server={name} rows={libShown} total={libAll.length} loading={lib.isLoading} q={lq} onQ={setLq} picked={libPicked} onPicked={setLibPicked}
          onAdd={(list) => void addRows(list)} onVersions={otherVersion} onShow={(l) => nav(`/?filter=${encodeURIComponent(l.entry.name)}`)} drag={drag} disabled={!canWrite} />
      </div>
      {adding && <ServerAddDialog id={id} name={name} paths={adding} onClose={() => setAdding(null)} />}
      {version && <VersionDialog title={version.title} name={version.name} choices={version.choices} onPick={version.onPick} onClose={() => setVersion(null)} />}
      {matching && <MatchDialog id={id} server={name} onClose={() => setMatching(false)} onApply={(_, choice) => applyMatch(ms, choice)} />}
      <AskHost />
      <DragChip at={drag.at} />
    </Page>
    {drop.over && <ServerDropVeil name={name} remote={remote} />}
    </div>
  );
}

function ModDetail({ id, row, live, canWrite, onEnable, onDone }: { id: string; row: Row; live: boolean; canWrite: boolean; onEnable: (on: boolean) => void; onDone: () => void }) {
  const m = row.live;
  const t = useT();
  const self = !!row.disk && isAdmin(row.disk) || row.id === "kiln-admin";
  const report = useTests((s) => s.by[`${id}|${row.id}`]);
  const per = m ? (m.preMsPerStep ?? 0) + (m.postMsPerStep ?? 0) : 0;
  const d = row.disk;
  return (
    <div className="k-stack" style={{ gap: 14 }}>
      <div>
        <div style={{ fontSize: 20, fontWeight: 500, color: "var(--k-text-0)", overflowWrap: "anywhere" }}>{row.name}</div>
        <div className="k-mono k-muted" style={{ fontSize: 14.5 }}>{row.id}{(m?.version ?? d?.version) ? `, ${m?.version ?? d?.version}` : ""}</div>
      </div>
      {d?.folderConflict && <Banner tone="warn" title={t("shell.mods.folderWins")} />}
      {!!d?.effects?.skillCosts?.length && <Banner tone="warn" title={t("servers.mods.ask.costsTitle", { name: row.name })}>{t("servers.mods.ask.costsText")}</Banner>}
      {!!d?.effects?.changesCharacters && <Banner tone="warn" title={joinTitle(t, row.name, d.effects.changesWorldOnly)}>{joinText(d.effects.changesCharacters, d.effects.changesCharactersIn)}</Banner>}
      {m?.description && <p style={{ fontSize: 16, color: "var(--k-text-1)" }}>{m.description}</p>}
      {live && m ? <LiveActions id={id} m={m} self={self} onDone={onDone} /> : live ? null : <span className="k-hint">{t("servers.mods.startToAct")}</span>}
      {m?.error && !/\.disabled/.test(m.error) && <Banner tone={m.state === "Failed" ? "err" : "warn"} title={m.state === "Failed" ? t("servers.mods.failed") : t("servers.mods.note")}>{m.error}</Banner>}
      {m?.lastFault && <Banner tone="warn" title={t("servers.mods.lastFault")}>{m.lastFault}</Banner>}
      {report && <Tests report={report} />}
      <KeyValue rows={[
        d && [t("servers.mods.nextStartLabel"), <Toggle checked={d.enabled} disabled={!canWrite || (self && d.enabled)} onChange={onEnable} label={d.enabled ? t("servers.mods.loads") : t("servers.mods.off")} />],
        m && [t("servers.list.state"), <span className={`k-tone-${STATE_TONE[m.state] ?? "idle"}`}>{m.state}</span>],
        m && m.loadIndex >= 0 && [t("servers.mods.loadOrder"), <span className="k-mono">{m.loadIndex + 1}</span>],
        m?.state === "Loaded" && [t("servers.mods.cost"), <span className="k-mono">{t("servers.mods.costValue", { ms: per.toFixed(3), peak: (m.maxMs ?? 0).toFixed(1) })}</span>],
        !!m?.faults && [t("servers.mods.faults"), <span className="k-tone-warn">{m.faults}</span>],
        !!m?.dependencies?.length && [t("servers.mods.needs"), m.dependencies.join(", ")],
        d && [t("servers.mods.playersNeed"), d.clients === "mod" ? t("servers.mods.theMod") : d.clients === "kiln" ? "Kiln" : t("servers.mods.nothing")],
        d && [t("servers.mods.from"), d.source ? <span className="k-mono" title={d.source.hash}>{t("servers.mods.fromLibrary", { hash: shortHash(d.source.hash) })}</span> : t("servers.mods.byHand")],
        d && [t("servers.mods.folder"), <span className="k-mono" style={{ overflowWrap: "anywhere" }}>{modPath(d)}</span>],
        !d && row.folder && [t("servers.mods.folder"), <span className="k-mono">{row.folder}</span>],
        m?.advanced && [t("servers.modpack.kind"), <span className="k-tone-warn">{t("servers.mods.advanced")}</span>],
        d?.steamMessages && [t("servers.mods.steam"), t("servers.mods.steamMessages")],
        self && [t("servers.mods.role"), <span className="k-tone-ember">{t("servers.mods.servesLive")}</span>],
      ]} />
    </div>
  );
}

function LiveActions({ id, m, self, onDone }: { id: string; m: KilnMod; self: boolean; onDone: () => void }) {
  const t = useT();
  const [busy, setBusy] = useState(false);
  const reload = useAdminCall<ModOpResult>("mod_reload");
  const unload = useAdminCall<ModOpResult>("mod_unload");
  const load = useAdminCall<ModOpResult>("mod_load");
  const test = useAdminCall<TestReport>("mod_test");
  const opDone = (r: ModOpResult) => {
    const also = (r.affected ?? []).filter((x) => x !== m.id);
    if (r.ok) toast.ok(r.message || t("common.done"), also.length ? t("servers.mods.also", { list: also.join(", ") }) : undefined);
    else toast.error({ message: r.message || t("servers.mods.failed") });
  };
  const run = async (f: () => Promise<void>) => {
    setBusy(true);
    try { await f(); } catch (e) { toast.error(e); } finally { setBusy(false); onDone(); }
  };
  const doUnload = async () => {
    if (!(await confirm({ title: t("servers.mods.unloadTitle", { name: m.name }), body: <p>{t("servers.mods.unloadText")}</p>, ok: t("servers.mods.unload"), danger: true }))) return;
    run(async () => opDone(await unload.mutateAsync({ id: m.id })));
  };
  const doTest = () => run(async () => {
    const r = await test.mutateAsync({ id: m.id });
    useTests.setState((s) => ({ by: { ...s.by, [`${id}|${m.id}`]: { ...r, at: Date.now() } } }));
    if (testCount(r) === 0) return void toast.info(t("servers.mods.noTestsFor", { name: m.name }));
    const line = t("servers.mods.testLine", { name: m.name, passed: r.passed, failed: r.failed, skipped: r.skipped });
    if (r.failed) toast.error({ message: line }); else toast.ok(line);
  });
  return (
    <div className="k-row" style={{ gap: 8 }}>
      {m.state === "Loaded" && <Button size="s" disabled={busy} onClick={doTest} title={t("servers.mods.runTestsHint")}>{t("servers.mods.runTests")}</Button>}
      {!self && ["Loaded", "Disabled"].includes(m.state) && <Button size="s" disabled={busy} onClick={() => run(async () => opDone(await reload.mutateAsync({ id: m.id })))} title={t("servers.mods.reloadHint")}>{t("servers.mods.reload")}</Button>}
      {!self && m.state === "Loaded" && <Button size="s" variant="danger" disabled={busy} onClick={doUnload}>{t("servers.mods.unload")}</Button>}
      {!self && ["Unloaded", "Failed"].includes(m.state) && m.folder && <Button size="s" variant="primary" disabled={busy} onClick={() => run(async () => opDone(await load.mutateAsync({ folder: m.folder! })))}>{m.state === "Failed" ? t("servers.mods.tryAgain") : t("servers.mods.load")}</Button>}
    </div>
  );
}

/** How many tests a run found (the counts, or the results when a report has no counts). */
const testCount = (rep: TestReport) => Math.max(rep.passed + rep.failed + rep.skipped, rep.results.length);

function Tests({ report }: { report: TestReport & { at: number } }) {
  const t = useT();
  const bad = report.results.filter((r) => r.outcome !== "Pass");
  if (testCount(report) === 0) return <span className="k-word-sm k-tone-idle">{t("servers.mods.noTests")}</span>;
  const [word, tone] = report.failed ? [t("servers.mods.failing"), "err"] : report.passed ? [t("servers.mods.passing"), "ok"] : [t("servers.mods.skipped"), "idle"];
  return (
    <div className="k-stack" style={{ gap: 4 }}>
      <span><span className={`k-word-sm k-tone-${tone}`}>{word}</span> {t("servers.mods.testSummary", { passed: report.passed, failed: report.failed, skipped: report.skipped, sec: (report.ms / 1000).toFixed(2), ago: fmtAgo(report.at) })}</span>
      {bad.map((r) => <span key={r.name} className="k-hint"><span className="k-tone-err">{r.outcome}</span> {r.name}{r.message ? `: ${r.message}` : ""}</span>)}
    </div>
  );
}
