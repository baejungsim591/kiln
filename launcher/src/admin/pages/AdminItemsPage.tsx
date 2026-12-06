// /servers/:id/admin/items: search the server's items (item_search: names as Kiln knows them, including items added by
// mods); the selected item's form beside the table: give it to a player (stackables 1 to 10000; gear with level and
// rarity), or drop it into the world (spawn_item). Content (stats, recipes) is on the Content page.
import { useMemo, useState } from "react";
import { useAdminCall, useAdminState, useHasOp, type AdminPlayer } from "../../api/admin";
import { useT } from "../../i18n";
import { CoordInputs, NeedsOp, PlayerSelect, coordText, parseCoords, playerName, useModItemNames, withAdmin, type CoordText } from "../common";
import { OfflineNote } from "../ConnectionBar";
import { hostHasFeature, useHostOp } from "../catalog";
import type { GiveResult, ItemHit } from "../types";
import { Stepper } from "../pick/controls";
import { ItemIcon } from "../pick/icons";
import { RarityChoice, categoryLabel, itemDebugName, itemTags, rarityTone, rarityWord, useItemSearch } from "../pick/ItemPicker";
import { Name, itemLabel } from "../pick/names";
import { PickTags } from "../pick/EntityPicker";
import { Button, Card, Field, NameId, Page, Segmented, Select, SplitPage, Table, WellInput, toastError, toastOk } from "../ui";
import { ItemEditsPanel } from "./items/ItemEditsPanel";
import { ProgressionRulesPanel } from "./items/ProgressionRulesPanel";

const RARITIES = ["Common", "Uncommon", "Rare", "Epic", "Legendary"];
/** A search hit as the page shows it: the name players see, the debug name where it differs, the icon's key. */
type ItemRow = Omit<ItemHit, "debug"> & { debug: string | null; icon: string | null; guess: boolean };

function ItemsPage() {
  const t = useT();
  const st = useAdminState();
  const players = st.state?.players ?? [];
  const [q, setQ] = useState("");
  const { q: dq, search, game, minChars } = useItemSearch(q);
  const [selId, setSel] = useState<number | null>(null);
  const mod = useModItemNames();
  // each row by the name players see (pick/names.tsx: the game's own in the UI language, the server's, a mod's, else a
  // marked guess); the debug name is only its hover title
  const rows = useMemo<ItemRow[]>(() => (search.data ?? []).map((r) => {
    const debug = itemDebugName(r, mod);
    const shown = itemLabel({ id: r.id, debug, name: r.name }, { game, mod });
    return { ...r, name: shown.name, guess: shown.guess, debug: debug && debug !== shown.name ? debug : null, icon: debug };
  }), [search.data, mod, game]);
  const sel = rows.find((r) => r.id === selId) ?? rows[0] ?? null;
  // Kilnwarden only (catalog.ts "itemEdits", "progression"): the kept item stat edits and the progression settings
  // each tab where the session lists its view (a moderator's has both; a viewer's neither)
  const editsOp = useHostOp("item_edits_list");
  const progressionOp = useHostOp("progression_rules_get");
  const edits = hostHasFeature("itemEdits") && editsOp;
  const progression = hostHasFeature("progression") && progressionOp;
  const [view, setView] = useState<"give" | "edits" | "progression">("give");
  const count = dq.length < minChars ? "" : search.isFetching ? t("admin.items.searching") : rows.length === 50 ? t("admin.items.foundMore", { n: rows.length }) : t("admin.items.found", { n: rows.length });
  return (
    <Page fill>
      {/* the page's name for screen readers and outlines: the table and its form are the page, no visible header */}
      <h1 className="k-sr-only">{t("admin.pages.items")}</h1>
      <OfflineNote />
      {edits || progression ? (
        <Segmented aria-label={t("admin.pages.items")} value={view} onChange={setView}
          options={[{ id: "give", label: t("kwDeck.items.tabGive") }, ...(edits ? [{ id: "edits" as const, label: t("kwDeck.items.tabEdits") }] : []), ...(progression ? [{ id: "progression" as const, label: t("kwDeck.items.tabProgression") }] : [])]} />
      ) : null}
      {view === "edits" && edits ? (
        <Card title={t("kwDeck.items.editsTitle")} sub={t("kwDeck.items.editsSub")}><ItemEditsPanel key={sel?.id ?? "none"} item={sel?.icon ?? undefined} /></Card>
      ) : view === "progression" && progression ? (
        <Card title={t("kwDeck.items.progressionTitle")} sub={t("kwDeck.items.progressionSub")}><ProgressionRulesPanel /></Card>
      ) : null}
      {(view === "edits" && edits) || (view === "progression" && progression) ? null : <NeedsOp ops="item_search" what={t("admin.items.what")}>
        <SplitPage form aside={sel ? <GiveForm key={sel.id} item={sel} players={players} /> : <span className="k-empty-title">{t("admin.items.pickAside")}</span>}>
          <WellInput label={t("admin.items.searchLabel")} autoFocus value={q} onChange={(e) => setQ(e.target.value)} onClear={() => setQ("")} note={count} style={{ fontSize: 16 }} />
          <Table aria-label={t("admin.pages.items")} fill rows={rows} rowKey={(r) => String(r.id)} rowHeight={44} selectedKey={sel ? String(sel.id) : null} onRowClick={(r) => setSel(r.id)}
            columns={[
              { key: "n", header: t("admin.items.colItem"), sort: (a, b) => a.name.localeCompare(b.name), render: (r) => <span className="ka-item-cell"><ItemIcon name={r.icon} size={34} rarity={r.rarity} category={r.category} /><NameId name={<span className={rarityTone(r.rarity)}><Name label={r} rawId={r.debug ? `${r.debug} · #${r.id}` : `#${r.id}`} /></span>} /></span> },
              // an older Kiln.Admin's hit has no category: gear or stacks, as before
              ...(rows.some((r) => r.category) ? [
                { key: "c", header: t("admin.items.colKind"), width: "124px", sort: (a: ItemRow, b: ItemRow) => (a.category ?? "").localeCompare(b.category ?? ""), render: (r: ItemRow) => <span className={`k-badge k-tone-${r.gear ? "ember" : "idle"}`}>{r.category && !/^\d+$/.test(r.category) ? categoryLabel(r.category) : r.gear ? t("admin.items.gear") : t("admin.items.stacks")}</span> },
                { key: "r", header: t("admin.players.rarity"), width: "104px", sort: (a: ItemRow, b: ItemRow) => RARITIES.indexOf(a.rarity ?? "") - RARITIES.indexOf(b.rarity ?? ""), render: (r: ItemRow) => (r.rarity && RARITIES.includes(r.rarity) ? <span className={`k-badge ${rarityTone(r.rarity)}`}>{rarityWord(r.rarity)}</span> : null) },
              ] : [
                { key: "g", header: t("admin.items.colKind"), width: "64px", render: (r: ItemRow) => <span className={`k-badge k-tone-${r.gear ? "ember" : "idle"}`}>{r.gear ? t("admin.items.gear") : t("admin.items.stacks")}</span> },
              ]),
              { key: "id", header: t("admin.items.colId"), width: "110px", align: "right", render: (r) => <span className="k-mono" style={{ color: "#d0beac" }}>{r.id}</span> },
            ]}
            empty={dq.length >= minChars ? (search.isFetching ? t("admin.items.searchingDot") : search.error?.message ?? t("admin.items.noMatch")) : t("admin.items.typeTwo")} />
        </SplitPage>
      </NeedsOp>}
    </Page>
  );
}

function GiveForm({ item, players }: { item: ItemRow; players: AdminPlayer[] }) {
  const t = useT();
  const [toSel, setTo] = useState<number | null>(null);
  const to = toSel ?? players[0]?.entity ?? null;
  const [count, setCount] = useState(1);
  const [level, setLevel] = useState<number | null>(null);
  const [rarity, setRarity] = useState("");
  const [whereSel, setWhere] = useState("");
  const where = whereSel || (players[0] ? `p:${players[0].entity}` : "coords");
  const [coords, setCoords] = useState<CoordText>(coordText(null));
  const [amount, setAmount] = useState(1);
  const give = useAdminCall<GiveResult>("give_item", { onSuccess: (r) => toastOk(t("admin.players.gave", { given: r.given, item: item.name }), r.given < r.requested ? t("admin.items.onlyRoom", { given: r.given }) : undefined), onError: (e) => toastError(e) });
  const drop = useAdminCall<{ entity: number }>("spawn_item", { onSuccess: (r) => toastOk(t("admin.items.dropped", { item: item.name }), t("admin.items.entityDetail", { entity: r.entity })), onError: (e) => toastError(e) });
  const hasGive = useHasOp("give_item");
  const hasDrop = useHasOp("spawn_item");
  const send = () => {
    if (to == null) return toastError({ message: t("admin.items.pickPlayer") });
    if (!Number.isInteger(count) || count < 1 || count > 10000) return toastError({ message: t("admin.players.amountRange") });
    const args: Record<string, number | string> = { entity: to, item: item.id, count };
    if (item.gear && level != null) {
      if (level < 1 || level > 100) return toastError({ message: t("admin.players.levelRange") });
      args.level = level;
    }
    if (item.gear && rarity) args.rarity = rarity;
    give.mutate(args);
  };
  const dropIt = () => {
    let pos;
    if (where.startsWith("p:")) pos = players.find((p) => p.entity === Number(where.slice(2)))?.pos;
    else {
      const r = parseCoords(coords);
      if (r.error) return toastError({ message: r.error });
      pos = r.pos;
    }
    if (!pos) return toastError({ message: t("admin.zones.noPlayerPos") });
    if (!Number.isInteger(amount) || amount < 1 || amount > 10000) return toastError({ message: t("admin.players.amountRange") });
    drop.mutate({ item: item.id, amount, x: pos.x + (where.startsWith("p:") ? 1.5 : 0), y: pos.y + 0.5, z: pos.z });
  };
  return (
    <>
      <form className="k-stack" style={{ gap: 10 }} onSubmit={(e) => { e.preventDefault(); send(); }}>
        <div className="ka-item-head">
          <ItemIcon name={item.icon} size={56} rarity={item.rarity} category={item.category} />
          <div style={{ minWidth: 0 }}>
            <span className={rarityTone(item.rarity)} style={{ fontSize: 20, fontWeight: 500, color: rarityTone(item.rarity) ? undefined : "var(--k-text-0)", overflowWrap: "anywhere" }}><Name label={item} rawId={item.debug ? `${item.debug} · #${item.id}` : `#${item.id}`} /></span>
            {item.category ? null : <div className="k-muted" style={{ fontSize: 14.5 }}>{item.gear ? t("admin.items.gear") : t("admin.items.stacks")}</div>}
            {item.category ? <PickTags tags={itemTags({ ...item, debug: item.debug ?? undefined })} /> : null}
          </div>
        </div>
        {hasGive ? (
          <>
            <Field label={t("admin.items.giveTo")} htmlFor="give-to"><PlayerSelect id="give-to" value={to} onChange={setTo} players={players} placeholder={t("admin.common.pickPlayer")} /></Field>
            <div className="ka-inline" style={{ alignItems: "flex-start", gap: "8px 16px" }}>
              <Field label={t("admin.players.amount")} htmlFor="give-n"><Stepper id="give-n" label={t("admin.players.amount")} value={count} integer min={1} max={10000} onCommit={(v) => setCount(v ?? 1)} /></Field>
              {item.gear ? (
                <Field label={t("admin.players.level")} htmlFor="give-l"><Stepper id="give-l" label={t("admin.players.level")} value={level} nullable integer min={1} max={100} start={item.levelMin || 1} onCommit={setLevel} placeholder={t("admin.items.levelPlaceholder")} /></Field>
              ) : null}
            </div>
            {item.gear ? <Field label={t("admin.players.rarity")}><RarityChoice id="give-r" value={rarity} onChange={setRarity} own={t("admin.items.rarityOwn")} /></Field> : null}
            <div className="k-row-between">
              <span className="k-hint">{to == null ? t("admin.items.needsOnline") : t("admin.items.toPlayer", { name: playerName(players.find((p) => p.entity === to)) })}</span>
              <Button type="submit" variant="primary" disabled={to == null} loading={give.isPending}>{t("admin.players.give")}</Button>
            </div>
          </>
        ) : <span className="k-hint">{t("admin.items.noGiveOp")}</span>}
      </form>
      {hasDrop && (
        <form className="k-stack" style={{ gap: 10, paddingTop: 14, boxShadow: "inset 0 1px 0 var(--k-line)" }} onSubmit={(e) => { e.preventDefault(); dropIt(); }}>
          <div><span className="k-card-title">{t("admin.items.dropTitle")}</span><div className="k-hint">{t("admin.items.dropHint")}</div></div>
          {players.length > 0 && (
            <Select aria-label={t("admin.items.where")} value={where} onChange={setWhere} options={[...players.map((p) => ({ value: `p:${p.entity}`, label: t("admin.items.atPlayer", { name: playerName(p) }) })), { value: "coords", label: t("admin.items.atCoords") }]} />
          )}
          {where === "coords" && <CoordInputs value={coords} onChange={setCoords} />}
          <div className="k-row-between">
            <Stepper label={t("admin.items.amountDrop")} value={amount} integer min={1} max={10000} onCommit={(v) => setAmount(v ?? 1)} />
            <Button type="submit" loading={drop.isPending}>{t("admin.items.drop")}</Button>
          </div>
        </form>
      )}
    </>
  );
}

export default withAdmin(ItemsPage);
