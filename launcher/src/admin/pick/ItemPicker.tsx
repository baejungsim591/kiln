// The item picker: the server's items (Kiln.Admin's item_search: the game's and the mods') as a searchable list with
// each item's icon on its tile, the name players see (./names.tsx: never a debug name), its category, level range and
// rarity (its colour and the word), wherever a page wants an item:
// "Give item", a kept item edit, a recipe's ingredient. Stored as the item's number (ItemPicker, what give_item and
// spawn_item take) or as its debug name (ItemNamePicker, what the registries and item_edits_set take).
// A server whose item_search has no category and rarity yet (Kiln.Admin before 0.2.0-dev.31.34) lists names with
// "gear" or "stacks", as before; without item_search at all it is the id box with a hint.
import { useMemo, useState, type KeyboardEvent } from "react";
import { useAdminQuery, useHasOp } from "../../api/admin";
import { t as tr, useT } from "../../i18n";
import { rarityLabel, useModItemNames } from "../common";
import type { ItemHit } from "../types";
import { cx, pretty, useDebounced } from "../ui";
import { EntityPicker } from "./EntityPicker";
import { ItemIcon } from "./icons";
import { matchingItemIds } from "./itemSearch";
import type { PickOption, PickTag } from "./logic";
import { itemLabel, looksLikeDebugName, useGameNames, type GameNames } from "./names";

const RARITIES = ["Common", "Uncommon", "Rare", "Epic", "Legendary"];
const CATEGORIES = ["Customization", "Equipment", "Weapons", "Tools", "Instrument", "FishingRod", "BuildTools", "Consumables", "Ammunition", "Materials", "Blueprints", "Currency", "Collectibles", "AnimalFood", "WeaponGem", "ColorPalette"];

/** A rarity's class (its colour; admin.css .ka-rarity-*), or undefined for one the game added since. */
export const rarityTone = (rarity: string | null | undefined): string | undefined =>
  rarity && RARITIES.includes(rarity) ? `ka-rarity-${rarity.toLowerCase()}` : undefined;

/** A rarity in the current language (others as they are). */
export const rarityWord = rarityLabel;

/** The rarity to give gear at: the item's own (`own`: that choice's words), or one of the game's five. One compact
 *  line: a gem per choice in its rarity's colour (the arrows move the choice), and beside them the chosen one's word,
 *  so the colour is never the only sign. "" is the item's own. */
export function RarityChoice({ value, onChange, own, id, disabled }: { value: string; onChange: (rarity: string) => void; own: string; id?: string; disabled?: boolean }) {
  const t = useT();
  const all = ["", ...RARITIES];
  const at = Math.max(0, all.indexOf(value));
  const word = (r: string) => (r ? rarityWord(r) : own);
  const key = (e: KeyboardEvent<HTMLDivElement>) => {
    const step = e.key === "ArrowRight" || e.key === "ArrowDown" ? 1 : e.key === "ArrowLeft" || e.key === "ArrowUp" ? -1 : 0;
    if (!step || disabled) return;
    e.preventDefault();
    onChange(all[(at + step + all.length) % all.length]);
    const box = e.currentTarget;
    requestAnimationFrame(() => box.querySelector<HTMLElement>("button.on")?.focus());
  };
  return (
    <div className="ka-rarity">
      <div id={id} className="ka-rarity-gems" role="radiogroup" aria-label={t("admin.players.rarity")} onKeyDown={key}>
        {all.map((r, i) => (
          <button key={r || "own"} type="button" role="radio" aria-checked={i === at} aria-label={word(r)} title={word(r)} tabIndex={i === at ? 0 : -1} disabled={disabled}
            className={cx("ka-rarity-gem", r ? rarityTone(r) : "own", i === at && "on")} onClick={() => onChange(r)}><i aria-hidden /></button>
        ))}
      </div>
      <span key={value} className={cx("ka-rarity-word", value ? rarityTone(value) : undefined)}>{word(value)}</span>
    </div>
  );
}

/** An item category in the current language (one the game added since: its name spaced out). */
export function categoryLabel(category: string): string {
  return CATEGORIES.includes(category) ? tr(`admin.pick.item.category.${category}`) : pretty(category);
}

/** An item_search hit's facts: its category (else gear or stacks), its level range, its rarity, a blueprint. */
export function itemTags(i: ItemHit): PickTag[] {
  const tags: PickTag[] = [];
  tags.push({ label: i.category && !/^\d+$/.test(i.category) ? categoryLabel(i.category) : i.gear ? tr("admin.items.gear") : tr("admin.items.stacks") });
  if (i.gear && i.levelMin) tags.push({ label: i.levelMax && i.levelMax !== i.levelMin ? tr("admin.pick.creature.levels", { min: i.levelMin, max: i.levelMax }) : tr("admin.pick.creature.level", { level: i.levelMin }) });
  if (!i.gear && i.maxStack && i.maxStack > 1) tags.push({ label: tr("admin.pick.item.stack", { n: i.maxStack }) });
  if (i.rarity && !/^\d+$/.test(i.rarity) && (i.gear || i.rarity !== "Common")) tags.push({ label: rarityWord(i.rarity), tone: i.rarity === "Common" ? "idle" : i.rarity === "Legendary" ? "gold" : "info" });
  if (i.blueprint) tags.push({ label: tr("admin.pick.item.blueprint") });
  return tags;
}

/** An item_search hit's debug name: the one a current Kiln.Admin sends, a mod's item's, or (an older Kiln.Admin, or an
 *  item its catalog has no name for) the name itself where it reads as one. */
export const itemDebugName = (i: ItemHit, mod: ReadonlyMap<string, string> = new Map()): string | null =>
  i.debug ?? (mod.has(i.name) || looksLikeDebugName(i.name) ? i.name : null);

/** The hits as the picker lists them, in the server's order: each by the name players see (./names.tsx itemLabel: the
 *  host's game names, the server's, the mod's, else a marked guess), its facts under it; its debug name and number only its hover title and description
 *  (EntityPicker: never drawn as text).
 *  `by`: stored as the item's number or as its debug name. */
export function itemOptions(hits: readonly ItemHit[], mod: ReadonlyMap<string, string> = new Map(), by: "id" | "name" = "id", game: GameNames | null = null): PickOption<ItemHit>[] {
  const out: PickOption<ItemHit>[] = [];
  for (const i of hits) {
    const debug = itemDebugName(i, mod);
    if (by === "name" && !debug) continue;
    const label = itemLabel({ id: i.id, debug, name: i.name }, { game, mod });
    out.push({
      id: by === "name" ? debug! : String(i.id), name: label.name, guess: label.guess, ref: debug && debug !== label.name ? `${debug} · #${i.id}` : `#${i.id}`,
      tags: itemTags(i), tone: rarityTone(i.rarity), icon: debug, keywords: `${debug ?? ""} ${i.name}`, aliases: debug ? [debug, i.name] : [i.name], data: { ...i, name: label.name },
    });
  }
  return out;
}

/** An item id as somebody types it: "#471823515" or "471823515" is the number; anything else is not one. */
export const rawItemId = (text: string): string | null => /^#?(\d{3,})$/.exec(text.trim())?.[1] ?? null;

const icon = (o: PickOption<ItemHit>) => <ItemIcon name={o.icon} rarity={o.data?.rarity} category={o.data?.category} />;

export function useItemSearch(text: string) {
  const q = useDebounced(text.trim(), 180);
  const game = useGameNames();
  const ids = useMemo(() => matchingItemIds(game, q), [game, q]);
  const has = useHasOp("item_search");
  // A complete item name can be a single character, e.g. Japanese 石 (Stone).
  const minChars = q.length === 1 && ids.length ? 1 : 2;
  const enabled = q.length >= minChars;
  const search = useAdminQuery<ItemHit[]>("item_search", ids.length ? { q, ids } : { q }, { enabled: has && enabled, staleTime: 60_000 });
  return { has, game, q, search, minChars, hits: enabled ? search.data : undefined, loading: search.isFetching || q !== text.trim() };
}

/** An item by its number (give_item, spawn_item). */
export function ItemPicker({ value, onPick, placeholder, id, "aria-label": aria }: { value: ItemHit | null; onPick: (i: ItemHit | null) => void; placeholder?: string; id?: string; "aria-label"?: string }) {
  const t = useT();
  const [text, setText] = useState("");
  const { has, game, hits, loading, minChars } = useItemSearch(text);
  const mod = useModItemNames();
  const options = useMemo(() => itemOptions(hits ?? [], mod, "id", game), [hits, mod, game, t]); // eslint-disable-line react-hooks/exhaustive-deps
  const selected = useMemo(() => (value ? itemOptions([value], mod, "id", game)[0] ?? null : null), [value, mod, game, t]); // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <EntityPicker<ItemHit>
      id={id}
      aria-label={aria}
      value={value ? String(value.id) : ""}
      selected={selected}
      options={options}
      ranked
      minChars={minChars}
      loading={loading}
      onQuery={setText}
      onChange={(v, o) => onPick(o?.data ?? (rawItemId(v) ? { id: Number(rawItemId(v)), name: `#${rawItemId(v)}`, gear: false } : null))}
      normalizeRaw={rawItemId}
      renderIcon={icon}
      unavailable={!has}
      unavailableHint={t("admin.common.noItemSearch")}
      placeholder={placeholder ?? t("admin.common.searchItems")}
      rawPlaceholder={t("admin.pick.item.raw")}
    />
  );
}

/** An item by its debug name (item_edits_set, the registries): `value` may carry a Kiln id's `game:` prefix. */
export function ItemNamePicker({ value, onChange, placeholder, id, "aria-label": aria, disabled }: { value: string; onChange: (name: string, item?: ItemHit) => void; placeholder?: string; id?: string; "aria-label"?: string; disabled?: boolean }) {
  const t = useT();
  const [text, setText] = useState("");
  const { has, game, hits, loading, minChars } = useItemSearch(text);
  const mod = useModItemNames();
  const bare = value.replace(/^game:/i, "");
  // the stored item's own row (its name, its icon): one search for it
  const own = useAdminQuery<ItemHit[]>("item_search", { q: bare }, { enabled: has && bare.length >= 2 && !bare.includes(":"), staleTime: 60_000 });
  const options = useMemo(() => itemOptions(hits ?? [], mod, "name", game), [hits, mod, game, t]); // eslint-disable-line react-hooks/exhaustive-deps
  const selected = useMemo(() => itemOptions(own.data ?? [], mod, "name", game).find((o) => o.id.toLowerCase() === bare.toLowerCase()) ?? null, [own.data, mod, game, bare, t]); // eslint-disable-line react-hooks/exhaustive-deps
  return (
    <EntityPicker<ItemHit>
      id={id}
      aria-label={aria}
      disabled={disabled}
      value={value}
      selected={selected}
      options={options}
      ranked
      minChars={minChars}
      loading={loading}
      onQuery={setText}
      onChange={(v, o) => onChange(v, o?.data)}
      renderIcon={icon}
      unavailable={!has}
      unavailableHint={t("admin.common.noItemSearch")}
      placeholder={placeholder ?? t("admin.common.searchItems")}
      rawPlaceholder={t("admin.pick.item.rawName")}
    />
  );
}
