// /servers/:id/admin/spawn: spawn creatures by template (picked from the creature catalog, the
// enemies the server has seen, or a GUID), any positive Int32 count at a time, next to a player or at coordinates, with
// the level, health and damage the Raids and Summon forms have (empty: the game's own; a host's creature browser may fill
// them with the creature, as it does there); remove everything spawned from here. The seen types as a table; the spawn form
// beside it.
import { keepPreviousData } from "@tanstack/react-query";
import { useMemo, useState } from "react";
import { useAdminCall, useAdminQuery, useAdminState, useHasOp } from "../../api/admin";
import { useT } from "../../i18n";
import { useCreatureCatalog } from "../catalog";
import { CoordInputs, NeedsOp, coordText, parseCoords, playerName, useServerId, withAdmin, type CoordText } from "../common";
import { OfflineNote } from "../ConnectionBar";
import { labelEnemy, useHistory } from "../history";
import type { EnemiesResult, SpawnResult } from "../types";
import { CreaturePickerView, useCreatureRows, type CreatureRow } from "../pick/CreaturePicker";
import { creatureLabel } from "../pick/names";
import { Stepper } from "../pick/controls";
import { LIMITS, factorsProblem } from "../api/creatures-admin";
import { Button, Field, Page, PageHeader, Select, SplitPage, Table, TextInput, confirm, toastError, toastOk } from "../ui";
import { FactorInputs, problemText } from "./AdminSpawnersPage";

const GUID = /^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$/;
interface Pick {
  guid: string;
  label: string;
  template?: string;
}

function SpawnPage() {
  const t = useT();
  const st = useAdminState();
  const id = useServerId();
  const hist = useHistory(id);
  const players = st.state?.players ?? [];
  const catalog = useCreatureCatalog();
  const [at, setAt] = useState<string>("");
  const where = at || (players[0] ? `p:${players[0].entity}` : "coords");
  const [coords, setCoords] = useState<CoordText>(coordText(null));
  const [count, setCount] = useState(1);
  const [spread, setSpread] = useState(3);
  // level, health and damage of what is spawned (Raids' controls, checks and meaning): null is the game's own value
  const [fx, setFx] = useState<{ level: number | null; health: number | null; damage: number | null }>({ level: null, health: null, damage: null });
  // the picked creature: a template GUID (the `spawn` op's), from the list or pasted
  const [guid, setGuid] = useState("");
  const scanPos = where.startsWith("p:") ? players.find((p) => p.entity === Number(where.slice(2)))?.pos : parseCoords(coords).pos;
  // Only the nearby scan is coarse: jumping/moving within a cell keeps its key; spawning still uses the exact position.
  const near = scanPos && {
    x: Math.round(scanPos.x / 16) * 16,
    y: Math.round(scanPos.y / 16) * 16,
    z: Math.round(scanPos.z / 16) * 16,
  };
  // Each axis can be 8 m off. A fixed margin covers the player's whole 80 m sphere anywhere in the cell.
  const seen = useAdminQuery<EnemiesResult>("enemies", near ? { near, radius: 80 + 8 * Math.sqrt(3) } : {}, {
    refetchInterval: 15_000,
    meta: { spawnTarget: where },
    // Keep rows across this target's cell changes, never across a player, server or session change.
    placeholderData: (data, query) => query?.queryKey[1] === id && query.queryKey[4] === st.session?.session && query.meta?.spawnTarget === where
      ? keepPreviousData(data) : undefined,
  });
  const spawn = useAdminCall<SpawnResult>("spawn");
  const despawn = useAdminCall<{ removed: number }>("despawn_spawned", { onSuccess: (r) => toastOk(t("admin.spawn.removed", { n: r.removed })), onError: (e) => toastError(e) });
  const hasDespawn = useHasOp("despawn_spawned");

  // what the picker lists: the server's catalog (creature_catalog, where Kiln.Creatures runs), the local catalog (when
  // this launcher has one) and the types the server has seen near players; a template once, under the admin's own name
  // for it where they gave one (the table's Name column)
  const server = useCreatureRows();
  const all = useMemo<CreatureRow[]>(() => {
    const m = new Map<string, CreatureRow>();
    const add = (c: CreatureRow) => { if (!m.has(c.guid.toLowerCase())) m.set(c.guid.toLowerCase(), c); };
    for (const c of server.rows) add(c);
    for (const c of catalog.data ?? []) add({ guid: c.guid, name: c.template, display: c.name });
    for (const c of seen.data?.catalog ?? []) add({ guid: c.guid, name: c.name });
    return [...m.values()].map((c) => (hist.enemyLabels[c.guid] ? { ...c, display: hist.enemyLabels[c.guid] } : c));
  }, [catalog.data, seen.data, hist.enemyLabels, server.rows]);
  const picked = useMemo<Pick | null>(() => {
    const g = guid.trim();
    if (!g) return null;
    const c = all.find((x) => x.guid.toLowerCase() === g.toLowerCase());
    return c ? { guid: c.guid, label: creatureLabel(c).name, template: c.name } : { guid: g, label: g };
  }, [all, guid]);

  const run = (p: Pick, n = count) => {
    let pos;
    if (where.startsWith("p:")) {
      const pl = players.find((x) => x.entity === Number(where.slice(2)));
      if (!pl?.pos) return toastError({ message: t("admin.zones.noPlayerPos") });
      pos = { x: pl.pos.x + 6, y: pl.pos.y, z: pl.pos.z };
    } else {
      const r = parseCoords(coords);
      if (r.error) return toastError({ message: r.error });
      pos = r.pos!;
    }
    if (!Number.isInteger(n) || n < 1 || n > LIMITS.summonCount.max) return toastError({ message: t("admin.spawn.countRange", { max: LIMITS.summonCount.max }) });
    if (!GUID.test(p.guid)) return toastError({ message: t("admin.spawn.notGuid") });
    const bad = problemText(factorsProblem(fx));
    if (bad) return toastError({ message: bad });
    // only what is set: the op's plain spawn is the same without them
    const strength = Object.fromEntries(Object.entries(fx).filter(([, v]) => v != null)) as Record<string, number>;
    // health and damage 1 are the game's own: a server that ignores them changed nothing
    const asked = fx.level != null || (fx.health != null && fx.health !== 1) || (fx.damage != null && fx.damage !== 1);
    spawn.mutate({ guid: p.guid, count: n, x: pos.x, y: pos.y, z: pos.z, spread, ...strength }, {
      onSuccess: (r) => {
        toastOk(r.failed ? t("admin.spawn.spawnedFailed", { spawned: r.spawned, label: p.label, failed: r.failed }) : t("admin.spawn.spawned", { spawned: r.spawned, label: p.label }));
        // a Kiln.Admin from before the fields ignores them and does not answer them: say so, as the creatures came without
        if (asked && !("level" in r)) toastError({ message: t("admin.spawn.strengthIgnored") });
      },
      onError: (e) => toastError(e),
    });
  };
  // a seen type's name: the admin's own for it, else what the catalogs call it (the server's, then the local one); its
  // template name is never drawn (owner 2026-11-29), only the name box's hover title
  const typeName = (r: { guid: string; name: string }) => creatureLabel(all.find((c) => c.guid.toLowerCase() === r.guid.toLowerCase()) ?? { name: r.name }).name;
  const shownName = (r: { guid: string; name: string }) => hist.enemyLabels[r.guid] ?? typeName(r);
  const fromText = (): Pick | null => (picked && GUID.test(picked.guid) ? picked : null);

  const alive = st.state?.spawned ?? 0;
  return (
    <Page fill>
      <PageHeader title={t("admin.spawn.title")} sub={seen.data ? t("admin.spawn.subLoaded", { alive, known: all.length, loaded: seen.data.total }) : t("admin.spawn.sub", { alive, known: all.length })} />
      <OfflineNote />
      <NeedsOp ops="spawn" what={t("admin.spawn.what")}>
        <SplitPage form aside={
          <form className="k-stack" style={{ gap: 12 }} onSubmit={(e) => { e.preventDefault(); const p = fromText(); if (!p) toastError({ message: t("admin.spawn.pickCreature") }); else run(p); }}>
            <span className="k-card-title">{t("admin.spawn.formTitle")}</span>
            <Field label={t("admin.spawn.creature")} htmlFor="spawn-what">
              <CreaturePickerView id="spawn-what" by="guid" value={guid} onChange={setGuid} onStrength={(v) => setFx((o) => ({ ...o, ...v }))} rows={all} has={server.has} loading={server.loading}
                placeholder={all.length ? t("admin.spawn.searchCreatures", { n: all.length }) : t("admin.spawn.pasteGuid")} />
            </Field>
            <Field label={t("admin.items.where")} htmlFor="spawn-where">
              <Select id="spawn-where" value={where} onChange={setAt} options={[...players.map((p) => ({ value: `p:${p.entity}`, label: t("admin.spawn.nextTo", { name: playerName(p) }) })), { value: "coords", label: t("admin.items.atCoords") }]} />
              {where === "coords" ? <CoordInputs value={coords} onChange={setCoords} /> : null}
            </Field>
            <div style={{ display: "grid", gridTemplateColumns: "1fr 1fr", gap: 8 }}>
              <Field label={t("admin.spawn.howMany")} htmlFor="spawn-n"><Stepper id="spawn-n" label={t("admin.spawn.howMany")} value={count} integer min={1} max={LIMITS.summonCount.max} onCommit={(v) => setCount(v ?? 1)} /></Field>
              <Field label={t("admin.spawn.spread")} htmlFor="spawn-s"><Stepper id="spawn-s" label={t("admin.spawn.spread")} value={spread} min={0} unit={t("admin.pick.unit.metres")} onCommit={(v) => setSpread(v ?? 0)} /></Field>
            </div>
            <FactorInputs {...fx} onChange={(v) => setFx((o) => ({ ...o, ...v }))} />
            <div className="k-row" style={{ justifyContent: "flex-end" }}>
              <Button type="submit" variant="primary" loading={spawn.isPending}>{t("admin.spawn.title")}</Button>
            </div>
            {!catalog.data?.length && !server.rows.length ? <p className="k-hint">{t("admin.spawn.noCatalog")}</p> : null}
            {hasDespawn ? (
              <div className="ka-tool">
                <span className="k-hint">{t("admin.spawn.alive", { count: alive })}</span>
                <div><Button variant="danger" size="s" disabled={!alive} loading={despawn.isPending} onClick={async () => {
                  if (await confirm({ title: t("admin.spawn.removeTitle"), body: <p>{t("admin.spawn.removeBody", { n: alive })}</p>, ok: t("common.remove"), danger: true })) despawn.mutate({});
                }}>{alive ? t("admin.spawn.removeN", { n: alive }) : t("admin.spawn.removeNone")}</Button></div>
              </div>
            ) : null}
          </form>
        }>
          <div className="k-card-head"><div className="k-card-titles"><h2 className="k-card-title">{t("admin.spawn.seenTitle")}</h2><span className="k-card-sub">{t("admin.spawn.seenSub")}</span></div></div>
          <Table
            aria-label={t("admin.spawn.seenTable")}
            fill
            rows={seen.data?.catalog ?? []}
            rowKey={(r) => r.guid}
            columns={[
              { key: "label", header: t("admin.spawn.colName"), render: (r) => <TextInput aria-label={t("admin.spawn.nameFor", { name: typeName(r) })} title={r.name} defaultValue={shownName(r)} onBlur={(e) => labelEnemy(id, r.guid, e.target.value)} style={{ height: 32 }} /> },
              { key: "seen", header: t("admin.spawn.colSeen"), width: "60px", align: "right", render: (r) => <span className="k-mono">{r.seen}</span> },
              { key: "go", header: <span className="k-sr-only">{t("admin.spawn.title")}</span>, width: "84px", align: "right", render: (r) => <Button size="s" disabled={spawn.isPending} onClick={() => run({ guid: r.guid, label: shownName(r) }, 1)}>{t("admin.spawn.spawnOne")}</Button> },
            ]}
            empty={seen.data ? t("admin.spawn.seenEmpty") : t("admin.spawn.notScanned")}
          />
        </SplitPage>
      </NeedsOp>
    </Page>
  );
}

export default withAdmin(SpawnPage);
