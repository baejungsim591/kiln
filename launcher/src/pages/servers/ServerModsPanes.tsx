// The parts of a server's Mods page that a server on this PC and a rented one share (owner 12-06, 0.2.0-dev.32.25:
// "a simple 'add from library' where you can drag mods in and out and manage them"):
//   - the drag between the two panes: pointer events (the desktop webview's file drop handler turns HTML5 drag and drop
//     off on Windows, as ui/SortableList.tsx says), a row dragged a few pixels becomes a chip under the pointer; a
//     Library row dropped on the server's pane goes on the server, a server mod dropped on the Library pane comes off;
//     a picked row drags every picked one;
//   - the Library pane: the Library's mods a server takes (and client-only ones, marked "not needed on a server"),
//     search, each with its icon, version and where it stands against the server; Add, Add another version…, Show in
//     Library (a right click has the same);
//   - the ask before a change that hurts players (work-2d, 12-06: a mod that made a skill free came off the owner's
//     server and both players' talent trees were reset at their next join): a removal of a mod that changes skill
//     costs warns and offers to keep it; an add of a mod that changes characters when players join says what it does;
//     replacing or removing a copy put there by hand says it goes into the launcher's backups;
//   - Update to… (a visual version picker) and Match a profile… (a profile picked from cards, then a preview of what
//     comes on and off, with the same warnings as rows).
import { useQuery } from "@tanstack/react-query";
import { AlertTriangle, GripVertical, MoreHorizontal, UserRoundCog } from "lucide-react";
import { useEffect, useRef, useState, type CSSProperties, type PointerEvent as ReactPointerEvent, type ReactNode } from "react";
import { createPortal } from "react-dom";
import { create } from "zustand";
import * as api from "../../api/commands";
import type { LibraryVersion, MatchPlan, MatchRemoval, ProfileSummary, ServerAddItem } from "../../api/commands";
import { useProfiles } from "../../api/hooks";
import { ModIcon } from "../../shell/modIcons";
import { Banner, Button, EmptyState, Menu, Modal, Skeleton, Toggle, WellInput, errorText, fmtAgo, shortHash, type MenuItem } from "../../ui";
import { useT } from "../../i18n";
import {
  addDefault, addKey, entryKey, joinHint, joinText, joinTitle, matchChoice, matchDefaults, refOf, removalDefault, removalKey, type LibraryRow, type ModsAsk,
} from "./serverModsModel";

// ---------------------------------------------------------------- the drag

export type PaneName = "server" | "library";
/** What a drag carries: the pane it left, the keys of its rows (entryKey or modKey), and the chip's words. */
export interface DragLoad { from: PaneName; keys: string[]; label: string }
interface DragAt { load: DragLoad; x: number; y: number; over: PaneName | null }

/** A drag that starts on any row of either pane (5 px of travel first, so a click stays a click) and ends on the other
 *  pane. `source(load)`: the row's pointer handlers; `zone(name)`: the pane's ref. Escape drops it. */
export function useModDrag(onDrop: (load: DragLoad, to: PaneName) => void) {
  const zones = useRef(new Map<PaneName, HTMLElement>());
  const [at, setAt] = useState<DragAt | null>(null);
  const cb = useRef(onDrop);
  cb.current = onDrop;
  const pending = useRef<{ x: number; y: number; id: number; el: HTMLElement; load: () => DragLoad | null } | null>(null);
  const active = useRef<DragLoad | null>(null);
  const swallow = useRef(false);
  const zoneAt = (x: number, y: number): PaneName | null => {
    for (const [name, el] of zones.current) {
      const r = el.getBoundingClientRect();
      if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return name;
    }
    return null;
  };
  const end = () => { pending.current = null; active.current = null; setAt(null); };
  useEffect(() => {
    if (!at) return;
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); end(); } };
    document.addEventListener("keydown", esc);
    return () => document.removeEventListener("keydown", esc);
  }, [at]);
  const zone = (name: PaneName) => (el: HTMLElement | null) => { if (el) zones.current.set(name, el); else zones.current.delete(name); };
  const source = (load: () => DragLoad | null, disabled = false) => disabled ? {} : {
    "data-drag-source": "",
    onPointerDown: (e: ReactPointerEvent<HTMLElement>) => {
      if (e.button !== 0 || (e.target as Element).closest("button, input, select, textarea, a, [role=switch], [data-k-menu]")) return;
      pending.current = { x: e.clientX, y: e.clientY, id: e.pointerId, el: e.currentTarget, load };
    },
    onPointerMove: (e: ReactPointerEvent<HTMLElement>) => {
      if (active.current) {
        const over = zoneAt(e.clientX, e.clientY);
        setAt((d) => (d ? { ...d, x: e.clientX, y: e.clientY, over } : d));
        return;
      }
      const p = pending.current;
      if (!p || p.id !== e.pointerId || Math.hypot(e.clientX - p.x, e.clientY - p.y) < 5) return;
      const l = p.load();
      if (!l) { pending.current = null; return; }
      active.current = l;
      try { p.el.setPointerCapture(e.pointerId); } catch { /* the pointer is gone */ }
      setAt({ load: l, x: e.clientX, y: e.clientY, over: zoneAt(e.clientX, e.clientY) });
    },
    onPointerUp: (e: ReactPointerEvent<HTMLElement>) => {
      const l = active.current;
      pending.current = null;
      active.current = null;
      if (!l) return;
      // the click that ends a drag is not a click on the row
      swallow.current = true;
      setTimeout(() => { swallow.current = false; }, 0);
      const over = zoneAt(e.clientX, e.clientY);
      setAt(null);
      if (over && over !== l.from) cb.current(l, over);
    },
    onPointerCancel: end,
    onClickCapture: (e: React.MouseEvent) => { if (swallow.current) { e.stopPropagation(); e.preventDefault(); swallow.current = false; } },
    style: { touchAction: "pan-y" } as CSSProperties,
  };
  return { at, zone, source };
}

/** The chip under the pointer while a drag runs. */
export function DragChip({ at }: { at: DragAt | null }) {
  if (!at) return null;
  return createPortal(
    <div className="k-mods-chip" role="presentation" style={{ left: at.x + 14, top: at.y + 10 }} data-over={at.over ?? ""}>{at.load.label}</div>,
    document.body,
  );
}

/** Over a pane while a drag from the other one runs: what a drop there does. */
export function PaneDrop({ at, pane, text }: { at: DragAt | null; pane: PaneName; text: string }) {
  if (!at || at.load.from === pane) return null;
  return <div className={"k-pane-drop" + (at.over === pane ? " hot" : "")} data-testid={`pane-drop-${pane}`}><span>{text}</span></div>;
}

// ---------------------------------------------------------------- effects

/** A mod's warnings as small badges: it changes skill costs, it changes characters (or the world) when players join. */
export function EffectBadges({ skillCosts, changesCharacters, changesCharactersIn, world }: {
  skillCosts?: string[] | null; changesCharacters?: string | null; changesCharactersIn?: Record<string, string> | null; world?: boolean | null;
}) {
  const t = useT();
  return (
    <>
      {!!skillCosts?.length && (
        <span className="k-badge k-tone-warn k-effect" title={t("servers.mods.skillCostsWhere", { where: skillCosts.join(", ") })} data-effect="skill-costs">
          <AlertTriangle size={12} aria-hidden />{t("servers.mods.skillCosts")}
        </span>
      )}
      {!!changesCharacters && (
        <span className="k-badge k-tone-warn k-effect" title={joinText(changesCharacters, changesCharactersIn)} data-effect={world ? "world" : "characters"}>
          <UserRoundCog size={12} aria-hidden />{world ? t("servers.mods.changesWorld") : t("servers.mods.changesCharacters")}
        </span>
      )}
    </>
  );
}

// ---------------------------------------------------------------- the ask

/** What the ask is before: an add, a removal, switching off, switching on. */
export type AskWhat = "add" | "remove" | "off" | "on";
/** yes: go ahead; keep: go ahead without the mods that change skill costs (a removal) or characters (an add); null: no. */
export type AskAnswer = "yes" | "keep" | null;
interface AskReq {
  what: AskWhat; server: string; ask: ModsAsk; /** names of the other mods of the change (none: keep = cancel) */ others: number;
  /** the "keep" button's words when the change goes on without the warned mods (a pack put on the server, 0.2.0-dev.32.25) */
  keepLabel?: string;
  resolve: (a: AskAnswer) => void;
}
const useAskStore = create<{ req: AskReq | null }>(() => ({ req: null }));

/** Asks the player before a change the backend (or the list) says needs a yes. */
export function askFirst(o: Omit<AskReq, "resolve">): Promise<AskAnswer> {
  return new Promise((resolve) => useAskStore.setState({ req: { ...o, resolve } }));
}

/** The ask's dialog; mount once on the page. */
export function AskHost() {
  const t = useT();
  const req = useAskStore((s) => s.req);
  if (!req) return null;
  const { what, ask, server, others } = req;
  const answer = (a: AskAnswer) => { useAskStore.setState({ req: null }); req.resolve(a); };
  const costs = ask.skillCosts;
  const chars = ask.changesCharacters;
  const risky = what === "remove" || what === "off" ? costs.map((c) => c.name) : chars.map((c) => c.name);
  const keepLabel = risky.length && others > 0
    ? (req.keepLabel ?? (what === "add" || what === "on" ? t("servers.mods.ask.addOthers") : t("servers.mods.ask.keepThose", { names: risky.join(", ") })))
    : null;
  const title = what === "add" ? t("servers.mods.ask.addTitle", { server }) : what === "on" ? t("servers.mods.ask.onTitle", { server })
    : what === "off" ? t("servers.mods.ask.offTitle", { server }) : t("servers.mods.ask.removeTitle", { server });
  const go = what === "add" ? t("servers.mods.ask.add") : what === "on" ? t("servers.mods.ask.on")
    : costs.length ? (what === "off" ? t("servers.mods.ask.offAnyway") : t("servers.mods.ask.removeAnyway")) : what === "off" ? t("servers.mods.ask.off") : t("servers.mods.ask.remove");
  // a removal of a mod that changes skill costs: keeping it is the safe answer, and the first button
  const safe = (what === "remove" || what === "off") && costs.length > 0;
  return (
    <Modal open onClose={() => answer(null)} width={600} title={title}
      footer={<>
        {safe && !keepLabel
          ? <Button variant="primary" onClick={() => answer(null)} data-testid="ask-keep">{what === "off" ? t("servers.mods.ask.keepOn") : t("servers.mods.ask.keep")}</Button>
          : <Button variant="ghost" onClick={() => answer(null)}>{t("common.cancel")}</Button>}
        {keepLabel && <Button variant={safe ? "primary" : "secondary"} onClick={() => answer("keep")} data-testid="ask-keep">{keepLabel}</Button>}
        <Button variant={safe ? "danger" : "primary"} onClick={() => answer("yes")} data-testid="ask-yes">{go}</Button>
      </>}>
      <div className="k-stack" style={{ gap: 12 }} data-testid="mods-ask">
        {/* both kinds whatever the change: a rented change asked again by the backend may hold a removal and an add */}
        {costs.map((c) => (
          <Banner key={c.id} tone="warn" title={t("servers.mods.ask.costsTitle", { name: c.name })}>
            <span className="k-stack" style={{ gap: 4 }}>
              <span>{t("servers.mods.ask.costsText")}</span>
              {c.where.length > 0 && <span className="k-hint">{t("servers.mods.skillCostsWhere", { where: c.where.join(", ") })}</span>}
            </span>
          </Banner>
        ))}
        {chars.map((c) => (
          <Banner key={c.id} tone="warn" title={joinTitle(t, c.name, c.world)}>
            <span className="k-stack" style={{ gap: 4 }}>
              <span>{joinText(c.what, c.whatIn)}</span>
              <span className="k-hint">{joinHint(t, c.world)}</span>
            </span>
          </Banner>
        ))}
        {ask.byHand.length > 0 && (
          <p className="k-hint">{what === "add" ? t("servers.mods.ask.byHandAdd", { names: ask.byHand.join(", ") }) : t("servers.mods.ask.byHandRemove", { names: ask.byHand.join(", ") })}</p>
        )}
        {(what === "remove") && <p className="k-hint">{t("servers.mods.ask.removeNote")}</p>}
      </div>
    </Modal>
  );
}

// ---------------------------------------------------------------- the Library pane

const STATE_WORD: Record<LibraryRow["state"], string> = {
  add: "", same: "servers.mods.lib.onServer", other: "servers.mods.lib.otherVersion", notNeeded: "servers.mods.lib.notNeeded",
};

export interface LibraryPaneProps {
  server: string;
  rows: LibraryRow[];
  total: number;
  loading: boolean;
  q: string;
  onQ: (q: string) => void;
  picked: Set<string>;
  onPicked: (next: Set<string>) => void;
  onAdd: (rows: LibraryRow[]) => void;
  onVersions: (row: LibraryRow) => void;
  onShow: (row: LibraryRow) => void;
  drag: ReturnType<typeof useModDrag>;
  disabled?: boolean;
}

/** The Library's mods beside the server's: a drag from here, Add, or a right click puts one on the server. */
export function LibraryPane({ server, rows, total, loading, q, onQ, picked, onPicked, onAdd, onVersions, onShow, drag, disabled }: LibraryPaneProps) {
  const t = useT();
  const pick = (k: string, on: boolean) => { const next = new Set(picked); if (on) next.add(k); else next.delete(k); onPicked(next); };
  const pickedRows = rows.filter((r) => picked.has(entryKey(r.entry)) && r.state !== "notNeeded");
  const loadOf = (r: LibraryRow): DragLoad | null => {
    if (disabled || r.state === "notNeeded") return null;
    const k = entryKey(r.entry);
    const keys = picked.has(k) ? pickedRows.map((x) => entryKey(x.entry)) : [k];
    return { from: "library", keys, label: keys.length > 1 ? t("servers.mods.dragMany", { count: keys.length }) : r.entry.name };
  };
  return (
    <section ref={drag.zone("library")} className="k-srv-pane k-srv-lib" aria-label={t("servers.mods.lib.title")} data-testid="library-pane">
      <div className="k-srv-pane-head">
        <span className="k-section-title">{t("servers.mods.lib.title")}</span>
        <span className="k-hint">{t("servers.mods.lib.hint", { server })}</span>
      </div>
      <WellInput label={t("servers.mods.lib.search")} value={q} onChange={(e) => onQ(e.target.value)} onClear={() => onQ("")} note={t("servers.mods.shownOf", { shown: rows.length, total })} />
      {pickedRows.length > 0 && (
        <div className="k-srv-pickbar" role="toolbar" aria-label={t("servers.mods.lib.picked")}>
          <span>{t("servers.mods.pickedCount", { count: pickedRows.length })}</span>
          <span className="k-spacer" />
          <Button size="s" variant="primary" disabled={disabled} onClick={() => onAdd(pickedRows)}>{t("servers.mods.lib.addPicked", { count: pickedRows.length })}</Button>
          <Button size="s" variant="ghost" onClick={() => onPicked(new Set())}>{t("servers.mods.clearPicked")}</Button>
        </div>
      )}
      <div className="k-srv-pane-body">
        {loading ? <Skeleton lines={4} /> : rows.length === 0 ? (
          <EmptyState title={total ? t("servers.mods.lib.noMatch") : t("servers.mods.lib.empty")} hint={total ? undefined : t("servers.mods.lib.emptyHint")} />
        ) : (
          <ul className="k-list k-lib-list" aria-label={t("servers.mods.lib.list")}>
            {rows.map((r) => {
              const k = entryKey(r.entry);
              const name = r.entry.name;
              const can = !disabled && r.state !== "notNeeded" && r.state !== "same" && !!r.version;
              const items: MenuItem[] = [
                { label: r.state === "other" ? t("servers.mods.lib.updateTo", { version: r.version?.version ?? "" }) : t("servers.mods.lib.addTo", { server }), disabled: !can, onSelect: () => onAdd([r]) },
                { label: t("servers.mods.lib.anotherVersion"), disabled: disabled || r.state === "notNeeded" || r.entry.versions.length < 2, onSelect: () => onVersions(r) },
                { label: t("servers.mods.lib.show"), sep: true, onSelect: () => onShow(r) },
              ];
              return (
                <li key={k} className={"k-list-item k-lib-row" + (picked.has(k) ? " selected" : "")} data-entry={r.entry.id} data-state={r.state}
                  {...drag.source(() => loadOf(r), disabled || r.state === "notNeeded")}>
                  <input type="checkbox" className="k-check" checked={picked.has(k)} disabled={r.state === "notNeeded"} aria-label={t("servers.mods.pickNamed", { name })}
                    onChange={(e) => pick(k, e.target.checked)} />
                  {r.state !== "notNeeded" && <span className="k-drag-grip" aria-hidden><GripVertical size={14} /></span>}
                  <ModIcon kind={r.entry.kind} entry={r.version ? refOf(r.entry, r.version) : null} />
                  <span className="k-stack k-lib-name" style={{ gap: 0, minWidth: 0 }}>
                    <b title={r.entry.id}>{name}</b>
                    <span className="k-mono k-muted">{r.version?.version ?? ""}{r.entry.kind !== "kiln" ? `, ${r.entry.kind}` : ""}</span>
                  </span>
                  <span className="k-spacer" />
                  {r.state !== "add" && (
                    <span className={`k-word-sm k-tone-${r.state === "same" ? "ok" : r.state === "other" ? "ember" : "idle"}`}>
                      {t(STATE_WORD[r.state], { version: r.onServer[0]?.version ?? "" })}
                    </span>
                  )}
                  {can && (
                    <Button size="s" onClick={() => onAdd([r])} aria-label={r.state === "other" ? t("servers.mods.lib.updateNamed", { name, version: r.version!.version }) : t("servers.mods.lib.addNamed", { name, server })}>
                      {r.state === "other" ? t("servers.mods.update") : t("servers.mods.add")}
                    </Button>
                  )}
                  <Menu label={t("servers.mods.moreFor", { name })} icon={<MoreHorizontal />} size="s" items={items} />
                </li>
              );
            })}
          </ul>
        )}
        <PaneDrop at={drag.at} pane="library" text={t("servers.mods.dropRemove", { server })} />
      </div>
    </section>
  );
}

// ---------------------------------------------------------------- Update to… / another version

/** The versions of a mod in the Library as cards: version, when it came in, its side; the server's own marked. */
export function VersionDialog({ title, name, choices, onPick, onClose }: {
  title: string; name: string; choices: { version: LibraryVersion; current: boolean }[]; onPick: (v: LibraryVersion) => void; onClose: () => void;
}) {
  const t = useT();
  const [sel, setSel] = useState<string | null>(choices.find((c) => !c.current)?.version.hash ?? null);
  const pickV = choices.find((c) => c.version.hash === sel)?.version ?? null;
  return (
    <Modal open onClose={onClose} width={560} title={title}
      footer={<><Button variant="ghost" onClick={onClose}>{t("common.cancel")}</Button>
        <Button variant="primary" disabled={!pickV || choices.find((c) => c.version.hash === sel)?.current} onClick={() => pickV && onPick(pickV)} data-testid="version-go">
          {pickV ? t("servers.mods.version.use", { version: pickV.version }) : t("servers.mods.version.pick")}
        </Button></>}>
      {choices.length === 0 ? <EmptyState title={t("servers.mods.version.none", { name })} hint={t("servers.mods.lib.emptyHint")} /> : (
        <div className="k-version-cards" role="radiogroup" aria-label={t("servers.mods.version.label", { name })}>
          {choices.map(({ version: v, current }) => (
            <button key={v.hash} type="button" role="radio" aria-checked={sel === v.hash} className={"k-version-card" + (sel === v.hash ? " on" : "") + (current ? " current" : "")}
              onClick={() => setSel(v.hash)}>
              <span className="k-version-num k-mono">{v.version}</span>
              <span className="k-hint">{t("servers.mods.version.imported", { ago: fmtAgo(v.imported) })}{v.side ? `, ${t(`servers.mods.side.${v.side}`)}` : ""}</span>
              <span className="k-mono k-muted" title={v.hash}>+{shortHash(v.hash)}</span>
              {current && <span className="k-word-sm k-tone-ok">{t("servers.mods.version.current")}</span>}
              {v.kept && <span className="k-word-sm k-tone-idle">{t("servers.mods.version.kept")}</span>}
            </button>
          ))}
        </div>
      )}
    </Modal>
  );
}

// ---------------------------------------------------------------- Match a profile…

/** What "Match a profile" does once the player applies it: the ticked rows. */
export type MatchApply = ReturnType<typeof matchChoice>;

/** Step 1, the player's profiles as cards; step 2, what the server gets and loses (server mods only), each row ticked
 *  or not (a mod that changes skill costs and a server-only mod start unticked when they would come off, a mod that
 *  changes characters when it would go on), with the warnings as rows. Apply hands the ticked rows to `onApply`. */
export function MatchDialog({ id, server, onApply, onClose }: { id: string; server: string; onApply: (plan: MatchPlan, choice: MatchApply) => Promise<boolean>; onClose: () => void }) {
  const t = useT();
  const profiles = useProfiles();
  const [profile, setProfile] = useState<ProfileSummary | null>(null);
  const plan = useQuery({ queryKey: ["server_mods_match", id, profile?.id], queryFn: () => api.serverModsMatch(id, profile!.id), enabled: !!profile, retry: false, staleTime: 0, gcTime: 0 });
  const [ticked, setTicked] = useState<Set<string>>(new Set());
  const [busy, setBusy] = useState(false);
  useEffect(() => { if (plan.data) setTicked(matchDefaults(plan.data)); }, [plan.data]);
  const tick = (k: string, on: boolean) => { const next = new Set(ticked); if (on) next.add(k); else next.delete(k); setTicked(next); };
  const p = plan.data;
  const choice = p ? matchChoice(p, ticked) : null;
  const count = choice ? choice.add.length + choice.remove.length : 0;
  const apply = async () => {
    if (!p || !choice) return;
    setBusy(true);
    try { if (await onApply(p, choice)) onClose(); } finally { setBusy(false); }
  };
  const list = (profiles.data ?? []).slice().sort((a, b) => a.name.localeCompare(b.name, undefined, { sensitivity: "base" }));
  return (
    <Modal open onClose={onClose} locked={busy} width={680} title={profile ? t("servers.mods.match.titleOf", { profile: profile.name, server }) : t("servers.mods.match.title", { server })}
      footer={<>
        {profile && <Button variant="ghost" onClick={() => setProfile(null)} disabled={busy}>{t("servers.mods.match.back")}</Button>}
        <span className="k-spacer" />
        <Button variant="ghost" onClick={onClose} disabled={busy}>{t("common.cancel")}</Button>
        {profile && <Button variant="primary" disabled={!count} loading={busy} onClick={() => void apply()} data-testid="match-apply">{t("servers.mods.match.apply", { count })}</Button>}
      </>}>
      {!profile ? (
        <div className="k-stack" style={{ gap: 10 }}>
          <p className="k-hint">{t("servers.mods.match.intro", { server })}</p>
          {profiles.isLoading ? <Skeleton lines={3} /> : list.length === 0 ? <EmptyState title={t("servers.mods.match.noProfiles")} /> : (
            <div className="k-profile-cards" role="list" aria-label={t("servers.mods.match.profiles")}>
              {list.map((pr) => {
                const mods = Object.values(pr.counts ?? {}).reduce((a, b) => a + b, 0);
                return (
                  <button key={pr.id} type="button" role="listitem" className="k-profile-card" onClick={() => setProfile(pr)} data-profile={pr.id}>
                    <b>{pr.name}</b>
                    <span className="k-hint">{t("servers.mods.match.modCount", { count: mods })}</span>
                    {pr.server && <span className="k-word-sm k-tone-ember">{t("servers.mods.match.bound")}</span>}
                  </button>
                );
              })}
            </div>
          )}
        </div>
      ) : plan.isLoading ? <><span className="k-hint" role="status">{t("servers.mods.match.reading")}</span><Skeleton lines={4} /></>
        : plan.error ? <Banner tone="err" title={t("servers.mods.match.failed")}>{errorText(plan.error)}</Banner>
        : p ? <MatchPreview plan={p} ticked={ticked} tick={tick} /> : null}
    </Modal>
  );
}

function MatchPreview({ plan, ticked, tick }: { plan: MatchPlan; ticked: Set<string>; tick: (k: string, on: boolean) => void }) {
  const t = useT();
  const nothing = !plan.add.length && !plan.remove.length;
  return (
    <div className="k-stack" style={{ gap: 14 }} data-testid="match-preview">
      {nothing && <Banner tone="ok" title={t("servers.mods.match.same")} />}
      {plan.add.length > 0 && (
        <MatchSection title={t("servers.mods.match.goesOn", { count: plan.add.length })}>
          {plan.add.map((i) => <MatchAddRow key={addKey(i)} item={i} on={ticked.has(addKey(i))} onTick={(on) => tick(addKey(i), on)} />)}
        </MatchSection>
      )}
      {plan.remove.length > 0 && (
        <MatchSection title={t("servers.mods.match.comesOff", { count: plan.remove.length })}>
          {plan.remove.map((m) => <MatchRemoveRow key={removalKey(m)} m={m} on={ticked.has(removalKey(m))} onTick={(on) => tick(removalKey(m), on)} />)}
        </MatchSection>
      )}
      {plan.same.length > 0 && <p className="k-hint">{t("servers.mods.match.already", { count: plan.same.length, names: plan.same.map((i) => i.name).join(", ") })}</p>}
      {plan.notNeeded.length > 0 && <p className="k-hint">{t("servers.mods.match.notNeeded", { names: plan.notNeeded.map((i) => i.name).join(", ") })}</p>}
      {plan.refused.length > 0 && (
        <div className="k-stack" style={{ gap: 4 }}>
          <span className="k-label">{t("servers.mods.match.refused")}</span>
          {plan.refused.map((i) => <span key={addKey(i)} className="k-hint"><b>{i.name}</b>: {i.reason}</span>)}
        </div>
      )}
      {plan.remove.length > 0 && <p className="k-hint">{t("servers.mods.match.removeNote")}</p>}
      {plan.running && <p className="k-hint">{t("servers.mods.match.running")}</p>}
    </div>
  );
}

function MatchSection({ title, children }: { title: string; children: ReactNode }) {
  return (
    <section className="k-stack" style={{ gap: 6 }} aria-label={title}>
      <span className="k-label">{title}</span>
      <ul className="k-list k-match-list">{children}</ul>
    </section>
  );
}

function MatchAddRow({ item, on, onTick }: { item: ServerAddItem; on: boolean; onTick: (on: boolean) => void }) {
  const t = useT();
  const chars = item.effects?.changesCharacters;
  const what = item.action === "update" ? t("servers.mods.match.update", { name: item.name, from: item.replaces ?? "?", to: item.entry.version })
    : t("servers.mods.match.add", { name: item.name, version: item.entry.version });
  return (
    <li className="k-list-item k-match-row" data-match={`add:${item.entry.id}`} data-default={addDefault(item) ? "on" : "off"}>
      <div className="k-stack" style={{ gap: 6, minWidth: 0, flex: 1 }}>
        <Toggle checked={on} onChange={onTick} label={what} hint={item.byHand ? t("servers.mods.match.byHandAdd") : item.to ?? undefined} />
        {chars && (
          <div className="k-match-warn" role="note" data-warn="characters">
            <AlertTriangle size={14} aria-hidden />
            <span><b>{joinTitle(t, item.name, item.effects?.changesWorldOnly)}</b> {joinText(chars, item.effects?.changesCharactersIn)} {joinHint(t, item.effects?.changesWorldOnly)}</span>
          </div>
        )}
      </div>
    </li>
  );
}

function MatchRemoveRow({ m, on, onTick }: { m: MatchRemoval; on: boolean; onTick: (on: boolean) => void }) {
  const t = useT();
  const name = m.name || m.id;
  const costs = m.effects?.skillCosts ?? [];
  const why = m.offInProfile ? t("servers.mods.match.offInProfile") : m.serverOnly ? t("servers.mods.match.serverOnly") : t("servers.mods.match.notInProfile");
  return (
    <li className="k-list-item k-match-row" data-match={`remove:${m.folder}`} data-default={removalDefault(m) ? "on" : "off"}>
      <div className="k-stack" style={{ gap: 6, minWidth: 0, flex: 1 }}>
        <Toggle checked={on} onChange={onTick} label={t("servers.mods.match.remove", { name, version: m.version ?? "" })}
          hint={[why, m.byHand ? t("servers.mods.match.byHandRemove") : null].filter(Boolean).join(" ")} />
        {costs.length > 0 && (
          <div className="k-match-warn" role="note" data-warn="skill-costs">
            <AlertTriangle size={14} aria-hidden />
            <span><b>{t("servers.mods.ask.costsTitle", { name })}</b> {t("servers.mods.ask.costsText")}</span>
          </div>
        )}
      </div>
    </li>
  );
}
