// The item picker's rows (src/admin/pick/ItemPicker.tsx) from item_search's hits: the name players see, the debug name
// and number in small text, the category, the level range, the rarity as a word and a colour, the icon's key; an older
// Kiln.Admin's hit (no category, no rarity) as before.   bun test unit/admin-item-picker.test.tsx
import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { EntityPicker } from "../src/admin/pick/EntityPicker";
import { RarityChoice, categoryLabel, itemOptions, itemTags, rarityTone, rawItemId } from "../src/admin/pick/ItemPicker";
import type { ItemHit } from "../src/admin/types";
import { matchingItemIds } from "../src/admin/pick/itemSearch";
import { pickGameNames } from "../src/admin/pick/names";

test.each([
  ["ru", "ru-ru", "Камень", "КАМЕНЬ"],
  ["de", "de-de", "Stein", "stein"],
  ["fr", "fr-fr", "Éclat de pierre", "eclat"],
  ["pt_BR", "pt-br", "Pedra", "pedra"],
  ["ja", "ja-jp", "石", "石"],
  ["zh-Hant", "zh-tw", "石頭", "石頭"],
  ["sv", "sv-se", "Sten", "sten"], // a new language in the game's file
])("searches %s and English using the same game ID", (language, key, name, query) => {
  const file = { format: 1, languages: { "en-us": { items: { "42": "Stone" } }, [key]: { items: { "42": name } } } };
  const game = pickGameNames(file, language);
  expect(game?.items["42"]).toBe(name);
  expect(matchingItemIds(game, query)).toEqual([42]);
  expect(matchingItemIds(game, "stone")).toEqual([42]);
});

test("item search matches localized and English game names, keeping same-name variants", () => {
  const game = {
    items: { "1": "Груда брёвен", "2": "Брёвна", "3": "Бревна", "4": "Верстак для декора" },
    englishItems: { "1": "Log pile", "2": "Wood Logs", "3": "Seasoned logs", "4": "Decoration Workbench" },
  };
  expect(matchingItemIds(game, "БРЕВНА")).toEqual([2, 3]);
  expect(matchingItemIds(game, "декор верст")).toEqual([4]);
  expect(matchingItemIds(game, "decoration work")).toEqual([4]);
  expect(matchingItemIds(null, "sword")).toEqual([]);
  expect(matchingItemIds(game, "б")).toEqual([]);
});

test("a new exact name ranks ahead of the first 50 partial matches", () => {
  const items = Object.fromEntries(Array.from({ length: 60 }, (_, i) => [i + 1, `Камень ${i}`]));
  items[4294967295] = "Камень";
  const ids = matchingItemIds({ items }, "камень");
  expect(ids).toHaveLength(50);
  expect(ids[0]).toBe(4294967295);
});

const SWORD: ItemHit = { id: 328060575, name: "Iron Sword", debug: "Weapon_Sword_T2", gear: true, category: "Weapons", rarity: "Rare", maxStack: 1, levelMin: 5, levelMax: 12, blueprint: false };
const LOGS: ItemHit = { id: 471823515, name: "Wood Logs", debug: "Material_T1_Wood_Logs", gear: false, category: "Materials", rarity: "Common", maxStack: 500, levelMin: 0, levelMax: 0, blueprint: false };
const OLD: ItemHit = { id: 1588514360, name: "Test Sword T1", gear: true };

test("a row: the name, the debug name and number as its ref (never drawn), category, level, rarity (a word and a colour), the icon's key", () => {
  const [sword, logs] = itemOptions([SWORD, LOGS]);
  expect(sword).toMatchObject({ id: "328060575", name: "Iron Sword", ref: "Weapon_Sword_T2 · #328060575", tone: "ka-rarity-rare", icon: "Weapon_Sword_T2" });
  expect(sword.tags?.map((g) => g.label)).toEqual(["Weapons", "level 5–12", "Rare"]);
  expect(logs).toMatchObject({ id: "471823515", name: "Wood Logs", tone: "ka-rarity-common", icon: "Material_T1_Wood_Logs" });
  expect(logs.tags?.map((g) => g.label)).toEqual(["Materials", "stacks to 500"]);
  expect(sword.data).toMatchObject({ id: 328060575, gear: true });
});

test("a hit of an older Kiln.Admin (no category, no rarity, no debug name) reads as before: gear or stacks", () => {
  const [o] = itemOptions([OLD, { id: 7, name: "Twigs", gear: false }]);
  expect(o).toMatchObject({ id: "1588514360", name: "Test Sword T1", ref: "#1588514360", icon: null });
  expect(o.tone).toBeUndefined();
  expect(o.tags?.map((g) => g.label)).toEqual(["gear"]);
  expect(itemTags({ id: 7, name: "Twigs", gear: false }).map((g) => g.label)).toEqual(["stacks"]);
});

test("a mod's item shows the name its mod gave it; stored by debug name where a registry wants that", () => {
  const mod = new Map([["Kiln_Sample_FrostShard", "Frost Shard"]]);
  const [o] = itemOptions([{ id: 9, name: "Kiln_Sample_FrostShard", gear: false }], mod, "name");
  expect(o).toMatchObject({ id: "Kiln_Sample_FrostShard", name: "Frost Shard", ref: "Kiln_Sample_FrostShard · #9", icon: "Kiln_Sample_FrostShard" });
  // a hit without a debug name cannot be stored by name: left out
  expect(itemOptions([OLD], new Map(), "name")).toEqual([]);
  expect(itemOptions([SWORD], new Map(), "name")[0].id).toBe("Weapon_Sword_T2");
});

test("categories and rarities the game adds later show as they are; a number is no name", () => {
  expect(categoryLabel("FishingRod")).toBe("Fishing rods");
  expect(categoryLabel("SiegeEngine")).toBe("Siege Engine");
  expect(rarityTone("Epic")).toBe("ka-rarity-epic");
  expect(rarityTone("Mythic")).toBeUndefined();
  expect(itemTags({ ...SWORD, category: "14", rarity: "9" }).map((g) => g.label)).toEqual(["gear", "level 5–12"]);
  expect(itemTags({ ...LOGS, blueprint: true }).map((g) => g.label)).toContain("blueprint");
});

test("a typed item number is taken with or without its #; a name is not an id", () => {
  expect(rawItemId("#471823515")).toBe("471823515");
  expect(rawItemId(" 471823515 ")).toBe("471823515");
  expect(rawItemId("12")).toBeNull();
  expect(rawItemId("Wood Logs")).toBeNull();
});

test("in the list a row carries its icon, its facts and its colour", () => {
  const options = itemOptions([SWORD, LOGS]);
  const h = renderToStaticMarkup(<EntityPicker id="give" value="328060575" selected={options[0]} onChange={() => {}} options={options} ranked defaultOpen renderIcon={(o) => <i data-icon={o.icon ?? ""} />} />);
  expect(h.match(/<input[^>]*>/)![0]).toContain('value="Iron Sword"');
  expect(h.match(/<input[^>]*>/)![0]).toContain("ka-rarity-rare");
  expect(h).toContain('data-icon="Weapon_Sword_T2"');
  expect(h).toMatch(/class="ka-pick-name ka-rarity-rare">Iron Sword</);
  expect(h).toContain("Weapons");
  // the debug name and number: the row's hover title and its screen-reader description, never a line of text
  expect(h).toMatch(/<button[^>]*title="Weapon_Sword_T2 · #328060575"/);
  expect(h).not.toContain(' hidden=""');
  expect(h).not.toMatch(/<small[^>]*>[^<]*Weapon_Sword_T2/);
  // the chosen item's box: the same as its title and description
  expect(h.match(/<input[^>]*>/)![0]).toContain('title="Weapon_Sword_T2 · #328060575"');
  expect(h.match(/<input[^>]*>/)![0]).not.toContain("aria-describedby");
  // in the page twice: the row's title and the box's, never as text
  expect((h.match(/Weapon_Sword_T2 · #328060575/g) ?? []).length).toBe(2);
  expect(h).not.toContain("ka-pick-id");
});

test("the name players see leads: the host's game names first, a debug name never; a guess is marked", () => {
  // the launcher's own game names, in the UI language, by item number
  const game = { items: { "328060575": "Eisenschwert" } };
  const [sword, logs] = itemOptions([SWORD, LOGS], new Map(), "id", game);
  expect(sword).toMatchObject({ name: "Eisenschwert", guess: false, ref: "Weapon_Sword_T2 · #328060575" });
  expect(sword.data?.name).toBe("Eisenschwert");
  expect(logs).toMatchObject({ name: "Wood Logs", guess: false });
  // an item the server has no name for (it sends the debug name) and nobody else either: a readable guess, marked
  const [ore] = itemOptions([{ id: 5, name: "Material_T2_Ore_Copper", debug: "Material_T2_Ore_Copper", gear: false }]);
  expect(ore).toMatchObject({ name: "Copper Ore (T2)", guess: true, ref: "Material_T2_Ore_Copper · #5", icon: "Material_T2_Ore_Copper" });
  // the same from an older Kiln.Admin, which sends no debug field at all
  expect(itemOptions([{ id: 5, name: "Material_T2_Ore_Copper", gear: false }])[0]).toMatchObject({ name: "Copper Ore (T2)", guess: true, icon: "Material_T2_Ore_Copper" });
});

test("the rarity to give at: one compact line of gems, each named, and the chosen one's word beside them", () => {
  const h = renderToStaticMarkup(<RarityChoice value="Rare" onChange={() => {}} own="Item's own" />);
  expect(h).toMatch(/role="radiogroup"[^>]*aria-label="Rarity"|aria-label="Rarity"[^>]*role="radiogroup"/);
  expect((h.match(/role="radio"/g) ?? []).length).toBe(6);
  expect((h.match(/aria-checked="true"/g) ?? []).length).toBe(1);
  expect(h).toMatch(/aria-checked="true"[^>]*aria-label="Rare"/);
  expect(h).toContain('aria-label="Item&#x27;s own"');
  expect(h).toMatch(/class="ka-rarity-word ka-rarity-rare">Rare</);
  // nothing chosen: the item's own
  expect(renderToStaticMarkup(<RarityChoice value="" onChange={() => {}} own="Item's own" />)).toMatch(/class="ka-rarity-word">Item&#x27;s own</);
});
