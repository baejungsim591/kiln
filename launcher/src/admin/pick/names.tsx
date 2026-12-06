// What the admin pages call an item, a creature or a registry entry. The name players see leads everywhere (owner
// 2026-11-29: never "Material_T2_Ore_Copper" as a name, nor as a line under it); a debug name is only a hover title
// (the accessible description: <Name rawId>, EntityPicker), a search key and the raw-id box. Where a name comes from, best first:
//   1. the host's game names in the UI language (AdminHost.gameNames: the Kiln Launcher gives its own game art's
//      names/names.json, made from the user's installed game, by item number; Kilnwarden its asset API);
//   2. what the server says (item_search's `name`, content_search's `display`, creature_catalog's `display`: the
//      catalog Kiln ships, English);
//   3. what a mod named its own item (content_definitions);
//   4. a readable guess made from the debug name ("Copper Ore (T2)"), drawn as a guess (<Name>, .ka-name-guess).
// Pure parts and the host seam are tested in unit/admin-pick-names.test.tsx.
import { useEffect, useReducer, type ReactNode } from "react";
import { adminHost, type AdminGameNames } from "../../api/admin";
import { t as tr, useLanguage, useT } from "../../i18n";
import { lookupOrder } from "../../i18n/format";

/** A name to show, and whether it is only a guess made from a debug name. */
export interface Label {
  name: string;
  guess: boolean;
}

export type GameNames = AdminGameNames;

// ---------------------------------------------------------------- a readable name from a debug name

// leading words that say what kind of thing it is, not what it is ("Material_T2_Ore_Copper" is copper ore)
const KIND_WORDS = new Set(["material", "weapon", "armor", "prop", "craft", "consumable", "food", "ammo", "tool", "item", "recipe", "loot", "drop", "enemy", "animal", "wildlife", "wildbeast", "base"]);
// the game names a thing from the general to the particular ("Ore_Copper", "Arrow_Ivory", "Potion_Health"); these read
// the other way round
const HEAD_NOUNS = new Set(["ore", "bar", "ingot", "arrow", "bolt", "potion", "seed", "seeds", "sapling", "dust", "powder", "trophy", "scroll", "token"]);
const TIER = /^T(?:\d{1,2}|X)(?:-T(?:\d{1,2}|X))?$/i;
const LEVEL = /^lvl0*(\d{1,3})$/i;

/** True for a text that reads as a debug name (words joined by underscores), not as a name players see. */
export function looksLikeDebugName(text: string | null | undefined): boolean {
  const s = (text ?? "").trim();
  return s.length > 0 && !/\s/.test(s) && s.includes("_");
}

/** A readable name made from a debug name, for an entry nobody has a display name for: the kind words go
 *  ("Material_", "Weapon_", "Enemy_Wildlife_"), the tier and level move into brackets at the end, the words are
 *  spaced and capitalized: "Material_T2_Ore_Copper" -> "Copper Ore (T2)". A guess, never the game's name: show it
 *  through <Name> (or with `Label.guess`), which marks it. */
export function prettyDebugName(debug: string | null | undefined): string {
  const raw = (debug ?? "").trim();
  if (!raw) return "";
  const tags: string[] = [];
  let words: string[] = [];
  for (const part of raw.split("_").filter(Boolean)) {
    if (TIER.test(part)) { tags.push(part.toUpperCase()); continue; }
    const lvl = LEVEL.exec(part);
    if (lvl) { tags.push(tr("admin.pick.creature.level", { level: Number(lvl[1]) })); continue; }
    // "WinterProps" -> Winter Props, "Snowman01" -> Snowman 01 ("1H", "DPS" and "HoT" stay as they are)
    words.push(...part.replace(/([a-z])([A-Z][a-z])/g, "$1 $2").replace(/([a-z])(\d)/g, "$1 $2").split(/[\s-]+/).filter(Boolean));
  }
  while (words.length > 1 && KIND_WORDS.has(words[0].toLowerCase())) words = words.slice(1);
  if (!words.length) return raw;
  if (words.length > 1 && HEAD_NOUNS.has(words[0].toLowerCase()) && !/^\d+$/.test(words[1])) words = [words[1], words[0], ...words.slice(2)];
  const text = words.map((w) => (/^[a-z]/.test(w) && w === w.toLowerCase() ? w[0].toUpperCase() + w.slice(1) : w)).join(" ");
  return tags.length ? `${text} (${tags.join(", ")})` : text;
}

// ---------------------------------------------------------------- labels

export interface NameSources {
  /** the host's game names (useGameNames) */
  game?: GameNames | null;
  /** display names of the items mods add, by debug name (common.tsx useModItemNames) */
  mod?: ReadonlyMap<string, string>;
}

/** An item number from what an op gives for it: a number, its decimal text, or a registry's hex id ("0x138dce9f"). */
export function itemNumber(id: number | string | null | undefined): number | null {
  if (typeof id === "number") return Number.isInteger(id) && id > 0 ? id : null;
  const s = (id ?? "").trim();
  if (/^0x[0-9a-f]{1,8}$/i.test(s)) return parseInt(s.slice(2), 16) || null;
  if (/^#?\d{1,10}$/.test(s)) return Number(s.replace("#", "")) || null;
  return null;
}

/** What an item is called. `name`: what the server said (an older Kiln.Admin, or an item its catalog does not know,
 *  sends the debug name there); `debug`: its debug name. */
export function itemLabel(i: { id?: number | string | null; debug?: string | null; name?: string | null }, src: NameSources = {}): Label {
  const num = itemNumber(i.id);
  const game = num != null ? src.game?.items?.[String(num)] : undefined;
  if (game) return { name: game, guess: false };
  const said = (i.name ?? "").trim();
  const debug = (i.debug ?? "").trim() || (looksLikeDebugName(said) ? said : "");
  if (said && said !== debug && !looksLikeDebugName(said)) return { name: said, guess: false };
  const mod = debug ? src.mod?.get(debug) : undefined;
  if (mod) return { name: mod, guess: false };
  if (debug) return { name: prettyDebugName(debug), guess: true };
  return { name: said || (num != null ? `#${num}` : ""), guess: false };
}

/** What a creature is called: the catalog's display name; without one, a guess from its template name. */
export function creatureLabel(c: { name: string; display?: string | null }): Label {
  const shown = (c.display ?? "").trim();
  if (shown && shown !== c.name && !looksLikeDebugName(shown)) return { name: shown, guess: false };
  return { name: prettyDebugName(c.name) || c.name, guess: true };
}

/** A registry or game data entry as the server lists it (pick/EntryPicker.tsx EntryHit, content_entry). */
export interface NamedEntry {
  kind: string;
  /** the entry's id ("0x138dce9f": for an item or its loot data, the item's number) */
  id?: string | null;
  /** its debug name */
  name: string;
  /** the name players see, where the server knows one (an item's; a recipe's: what it makes; a creature template's) */
  display?: string | null;
  /** the number of the item it stands for (an item or its loot: itself; a recipe: its first result) */
  item?: number | null;
  /** that item's debug name (its icon's key) */
  icon?: string | null;
}

const ITEM_KINDS = new Set(["items", "loot"]);

/** What a registry or game data entry is called: an item's name, a recipe's result's name, the server's display name
 *  for anything else it has one for; else a guess from the entry's debug name. */
export function entryLabel(h: NamedEntry, src: NameSources = {}): Label {
  if (ITEM_KINDS.has(h.kind)) return itemLabel({ id: h.item ?? h.id, debug: h.icon ?? h.name, name: h.display }, src);
  if (h.kind === "recipes" && (h.item != null || h.display || h.icon)) return itemLabel({ id: h.item, debug: h.icon, name: h.display }, src);
  const shown = (h.display ?? "").trim();
  if (shown && shown !== h.name && !looksLikeDebugName(shown)) return { name: shown, guess: false };
  return { name: prettyDebugName(h.name) || h.name, guess: true };
}

/** A label as text in a row, a cell or a title: a real name as it is; a guess in its subtle style, with a tooltip that
 *  says what it is. `rawId`: what it is inside the game (its debug name, its number), never drawn as text: only the
 *  name's hover title, which is also its accessible description. No hidden copy of it: a visually hidden one was read
 *  twice by screen readers (the text, then the title), was found by Ctrl+F and getByText as an invisible match, went
 *  into the names of the headings and rows around it, and was copied with the name. */
export function Name({ label, rawId }: { label: Label; rawId?: string | null }): ReactNode {
  const t = useT();
  const id = rawId?.trim() && rawId.trim() !== label.name ? rawId.trim() : null;
  if (!label.guess && !id) return label.name;
  const guess = t("admin.pick.name.guess");
  return (
    <span className={label.guess ? "ka-name-guess" : undefined} title={label.guess ? (id ? `${guess}\n${id}` : guess) : id!} data-raw-id={id ?? undefined}>
      {label.name}
    </span>
  );
}

// ---------------------------------------------------------------- the host's game names

const LANGUAGE_KEYS: Readonly<Record<string, string>> = {
  en: "en-us", de: "de-de", es: "es-es", fr: "fr-fr", it: "it-it", ja: "ja-jp", ko: "ko-kr", pl: "pl-pl", pt: "pt-br", "pt-br": "pt-br",
  ru: "ru-ru", th: "th-th", tr: "tr-tr", uk: "uk-ua", zh: "zh-cn", "zh-cn": "zh-cn", "zh-tw": "zh-tw",
};

/** A UI language ("de", "pt-BR", "zh-cn") as the game art's names file keys it ("de-de", "pt-br", "zh-cn"); English
 *  for a language the game has no texts in. */
export function gameNamesKey(language: string, available: readonly string[] = Object.values(LANGUAGE_KEYS)): string {
  for (const tag of lookupOrder(language)) {
    if (available.includes(tag)) return tag;
    if (available.includes(LANGUAGE_KEYS[tag])) return LANGUAGE_KEYS[tag];
    if (!tag.includes("-")) {
      const regional = available.find(key => key.startsWith(tag + "-"));
      if (regional) return regional;
    }
  }
  return "en-us";
}

const texts = (o: unknown): Record<string, string> => {
  const out: Record<string, string> = {};
  if (o && typeof o === "object") for (const [k, v] of Object.entries(o as Record<string, unknown>)) if (typeof v === "string" && v.length > 0) out[k] = v;
  return out;
};

/** The item names of one UI language from the launcher's game art names file (`names/names.json`:
 *  `{format: 1, languages: {"en-us": {items: {"<item number>": name}}}}`, docs/kiln/launcher/gameart.md), with the
 *  game's English where that language has no name. Null for anything that is not that file, or has no names. */
export function pickGameNames(file: unknown, language: string): GameNames | null {
  const f = file as { format?: unknown; languages?: Record<string, { items?: unknown } | undefined> } | null;
  if (!f || f.format !== 1 || !f.languages || typeof f.languages !== "object") return null;
  const english = texts(f.languages["en-us"]?.items);
  const key = gameNamesKey(language, Object.keys(f.languages));
  const localized = key === "en-us" ? undefined : f.languages[key]?.items;
  if (!localized) return Object.keys(english).length ? { items: english } : null;
  const items = { ...english, ...texts(localized) };
  return Object.keys(items).length ? { items, englishItems: english } : null;
}

// Keep one read per language for the current host's art generation. A missing file can be retried.
let askedOf: unknown = null;
let askedRevision: string | undefined;
const asked = new Map<string, Promise<GameNames | null>>();
const known = new Map<string, GameNames | null>();

/** The host's game names for a UI language (null: this host has none, or it failed). Read once per language; none is
 *  asked again on the next call. */
export function loadGameNames(language: string, revision?: string): Promise<GameNames | null> {
  const seam = adminHost().gameNames;
  if (seam !== askedOf || revision !== askedRevision) {
    askedOf = seam;
    askedRevision = revision;
    asked.clear();
    known.clear();
  }
  if (!seam) return Promise.resolve(null);
  let p = asked.get(language);
  if (!p) {
    p = Promise.resolve().then(() => seam(language, revision)).then((n) => (n && n.items ? n : null), () => null).then((n) => {
      if (asked.get(language) === p) { known.set(language, n); if (!n) asked.delete(language); }
      return n;
    });
    asked.set(language, p);
  }
  return p;
}

const noRevision = () => undefined;

/** The current language's names; refresh an open picker when the host replaces the game's extracted names. */
export function useGameNames(): GameNames | null {
  const language = useLanguage();
  const host = adminHost();
  const revision = (host.useGameNamesRevision ?? noRevision)();
  const seam = host.gameNames;
  const [, refresh] = useReducer((generation: number) => generation + 1, 0);
  useEffect(() => {
    let live = true;
    void loadGameNames(language, revision).then(() => { if (live) refresh(); });
    return () => { live = false; };
  }, [language, seam, revision]);
  return seam === askedOf && revision === askedRevision ? known.get(language) ?? null : null;
}
