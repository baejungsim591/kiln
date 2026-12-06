// What the admin pages call an item, a creature or an entry (src/admin/pick/names.ts): the name players see leads
// everywhere; a debug name ("Material_T2_Ore_Copper") is never the name, only the small second line, a search key or
// the raw-id box. The order: the host's game names in the UI language (the launcher's own game art: names/names.json),
// what the server says, what a mod named it, and last a readable guess made from the debug name, marked as a guess.
//   bun test unit/admin-pick-names.test.tsx
import { afterEach, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { configureAdmin } from "../src/api/admin";
import { Name, creatureLabel, entryLabel, gameNamesKey, itemLabel, loadGameNames, looksLikeDebugName, pickGameNames, prettyDebugName } from "../src/admin/pick/names";

afterEach(() => configureAdmin({ transport: null, host: {} }));

test("the last resort: a readable name from a debug name, tier at the end", () => {
  // the owner's own example
  expect(prettyDebugName("Material_T2_Ore_Copper")).toBe("Copper Ore (T2)");
  expect(prettyDebugName("Material_T1_Wood_Logs")).toBe("Wood Logs (T1)");
  expect(prettyDebugName("Weapon_T5_1H_Axe_01")).toBe("1H Axe 01 (T5)");
  expect(prettyDebugName("Armor_T3_Warrior_DPS_Chest")).toBe("Warrior DPS Chest (T3)");
  expect(prettyDebugName("Ammo_T3_Arrow_Ivory_lvl17")).toBe("Ivory Arrow (T3, level 17)");
  expect(prettyDebugName("_Consumable_Potion_Health_T6_HoT")).toBe("Health Potion HoT (T6)");
  expect(prettyDebugName("Prop_Decoration_T5_WinterProps_Snowman01")).toBe("Decoration Winter Props Snowman 01 (T5)");
  expect(prettyDebugName("Recipe_Test_Weapon_Sword_T1")).toBe("Test Weapon Sword (T1)");
  expect(prettyDebugName("Enemy_Wildlife_Wolf_T2")).toBe("Wolf (T2)");
  expect(prettyDebugName("template_test_A")).toBe("Template Test A");
  expect(prettyDebugName("Kiln_Sample_FrostShard")).toBe("Kiln Sample Frost Shard");
  // nothing left to name it by: the text as it is, never an empty name
  expect(prettyDebugName("Material")).toBe("Material");
  expect(prettyDebugName("T2")).toBe("T2");
  expect(prettyDebugName("")).toBe("");
  expect(prettyDebugName("Wolf")).toBe("Wolf");
});

test("a debug name is told from a name players see", () => {
  expect(looksLikeDebugName("Material_T2_Ore_Copper")).toBe(true);
  expect(looksLikeDebugName("Enemy_Test_A_Melee")).toBe(true);
  expect(looksLikeDebugName("Copper Ore")).toBe(false);
  expect(looksLikeDebugName("Wolf")).toBe(false);
  expect(looksLikeDebugName("")).toBe(false);
});

const GAME = { items: { "328060575": "Eisenschwert", "471823515": "Holzscheite" } };

test("an item: the host's game name first, then the server's, then the mod's, then a guess that says it is one", () => {
  // the launcher's game art knows it, in the UI language: that wins over the server's English
  expect(itemLabel({ id: 328060575, debug: "Weapon_Sword_T2", name: "Iron Sword" }, { game: GAME })).toEqual({ name: "Eisenschwert", guess: false });
  // no game names (a web host without them): the server's display name
  expect(itemLabel({ id: 328060575, debug: "Weapon_Sword_T2", name: "Iron Sword" }, {})).toEqual({ name: "Iron Sword", guess: false });
  // the server had no display name and sent the debug name as the name: a mod's own name for it
  const mod = new Map([["Kiln_Sample_FrostShard", "Frost Shard"]]);
  expect(itemLabel({ id: 9, debug: "Kiln_Sample_FrostShard", name: "Kiln_Sample_FrostShard" }, { mod })).toEqual({ name: "Frost Shard", guess: false });
  expect(itemLabel({ id: 9, name: "Kiln_Sample_FrostShard" }, { mod })).toEqual({ name: "Frost Shard", guess: false });
  // nobody knows it: never the debug name itself
  expect(itemLabel({ id: 5, debug: "Material_T2_Ore_Copper", name: "Material_T2_Ore_Copper" }, { game: GAME })).toEqual({ name: "Copper Ore (T2)", guess: true });
  expect(itemLabel({ debug: "Material_T2_Ore_Copper" }, {})).toEqual({ name: "Copper Ore (T2)", guess: true });
  // an id as hex text (a content entry's id) is the item's number
  expect(itemLabel({ id: "0x138dce9f", debug: "Weapon_Sword_T2" }, { game: GAME })).toEqual({ name: "Eisenschwert", guess: false });
  // a raw number nobody has a name for stays a number
  expect(itemLabel({ id: 77, name: "#77" }, {})).toEqual({ name: "#77", guess: false });
});

test("a creature: the catalog's display name first; a template name is only ever a guess", () => {
  expect(creatureLabel({ name: "Enemy_Wildlife_Wolf_T2", display: "Wolf" })).toEqual({ name: "Wolf", guess: false });
  expect(creatureLabel({ name: "Enemy_Wildlife_Wolf_T2" })).toEqual({ name: "Wolf (T2)", guess: true });
  expect(creatureLabel({ name: "Enemy_Wildlife_Wolf_T2", display: "Enemy_Wildlife_Wolf_T2" })).toEqual({ name: "Wolf (T2)", guess: true });
});

test("a registry entry: an item's or a recipe's result's name; any other kind a guess from its debug name", () => {
  expect(entryLabel({ kind: "items", id: "0x138dce9f", name: "Weapon_Sword_T2", display: "Iron Sword" }, { game: GAME })).toEqual({ name: "Eisenschwert", guess: false });
  expect(entryLabel({ kind: "items", id: "0x00000005", name: "Material_T2_Ore_Copper" }, {})).toEqual({ name: "Copper Ore (T2)", guess: true });
  // a recipe is named after what it makes
  expect(entryLabel({ kind: "recipes", id: "0x9d12c556", name: "Recipe_Weapon_Sword_T2", display: "Iron Sword", item: 328060575, icon: "Weapon_Sword_T2" }, { game: GAME })).toEqual({ name: "Eisenschwert", guess: false });
  expect(entryLabel({ kind: "recipes", id: "0x9d12c556", name: "Recipe_Weapon_Sword_T2", display: "Iron Sword" }, {})).toEqual({ name: "Iron Sword", guess: false });
  expect(entryLabel({ kind: "drops", id: "0xb7518750", name: "Drop_Test_Creature_A" }, { game: GAME })).toEqual({ name: "Test Creature A", guess: true });
  // a drop table's id is no item number: the game names are not asked
  expect(entryLabel({ kind: "drops", id: "0x138dce9f", name: "Drop_Test_Creature_A" }, { game: GAME })).toEqual({ name: "Test Creature A", guess: true });
});

test("a guess is drawn as one: the same words, a subtle style and a tooltip that says so", () => {
  const real = renderToStaticMarkup(<Name label={{ name: "Copper Ore", guess: false }} />);
  expect(real).toBe("Copper Ore");
  const guess = renderToStaticMarkup(<Name label={{ name: "Copper Ore (T2)", guess: true }} />);
  expect(guess).toContain('class="ka-name-guess"');
  expect(guess).toContain("Copper Ore (T2)");
  expect(guess).toContain("title=");
  expect(guess).toContain("internal name");
});

test("a name's raw id is only its hover title (its accessible description): no text, hidden or not, in the page", () => {
  // a visually hidden copy was read twice by screen readers (the text, then the title as the description), was found
  // by Ctrl+F and getByText as an invisible match, went into headings' names and was copied with the name
  const real = renderToStaticMarkup(<Name label={{ name: "Wood Acid", guess: false }} rawId="Material_T1_Wood_Acid · #1635234852" />);
  expect(real).toBe('<span title="Material_T1_Wood_Acid · #1635234852" data-raw-id="Material_T1_Wood_Acid · #1635234852">Wood Acid</span>');
  const guess = renderToStaticMarkup(<Name label={{ name: "Copper Ore (T2)", guess: true }} rawId="Material_T2_Ore_Copper" />);
  expect(guess).toMatch(/^<span class="ka-name-guess" title="[^"]*internal name[^"]*\nMaterial_T2_Ore_Copper" data-raw-id="Material_T2_Ore_Copper">Copper Ore \(T2\)<\/span>$/);
  // an id that is the name itself adds nothing
  expect(renderToStaticMarkup(<Name label={{ name: "Wolf", guess: false }} rawId="Wolf" />)).toBe("Wolf");
});

test("the launcher's names file: the UI language's items, English where that language has none", () => {
  const file = { format: 1, languages: { "en-us": { items: { "1": "Twigs", "2": "Flint" }, skills: {} }, "de-de": { items: { "1": "Zweige" } }, "pt-br": { items: { "1": "Gravetos" } } } };
  expect(gameNamesKey("de")).toBe("de-de");
  expect(gameNamesKey("pt-BR")).toBe("pt-br");
  expect(gameNamesKey("zh-cn")).toBe("zh-cn");
  expect(gameNamesKey("en")).toBe("en-us");
  expect(gameNamesKey("xx")).toBe("en-us");
  expect(pickGameNames(file, "de")).toEqual({ items: { "1": "Zweige", "2": "Flint" }, englishItems: file.languages["en-us"].items });
  expect(pickGameNames(file, "pt-BR")?.items["1"]).toBe("Gravetos");
  expect(pickGameNames(file, "ja")?.items["1"]).toBe("Twigs");
  // not this file: no names (the pages then show the server's)
  expect(pickGameNames({ format: 2, languages: {} }, "en")).toBeNull();
  expect(pickGameNames(null, "en")).toBeNull();
  expect(pickGameNames({ format: 1, languages: { "en-us": { items: { "1": 5, "2": "", "3": "Ok" } } } }, "en")).toEqual({ items: { "3": "Ok" } });
});

test("the host seam: asked once per language, a failing host is no names", async () => {
  expect(await loadGameNames("en")).toBeNull();  // no host seam: nothing asked
  let calls = 0;
  configureAdmin({ transport: null, host: { gameNames: async (lang: string) => { calls++; return lang === "de" ? GAME : null; } } });
  expect(await loadGameNames("de")).toEqual(GAME);
  expect(await loadGameNames("de")).toEqual(GAME);
  expect(calls).toBe(1);
  expect(await loadGameNames("fr")).toBeNull();
  configureAdmin({ transport: null, host: { gameNames: () => Promise.reject(new Error("offline")) } });
  expect(await loadGameNames("de")).toBeNull();
});

test("a language with no names yet is asked again: the launcher's game art made while the app runs shows its names", async () => {
  // the Kiln Launcher before its game art is made (no names/names.json), then after: the names are there without a
  // restart; a language that has names is still read once
  let made = false;
  let calls = 0;
  configureAdmin({ transport: null, host: { gameNames: async () => { calls++; return made ? GAME : null; } } });
  expect(await loadGameNames("en")).toBeNull();
  made = true;
  expect(await loadGameNames("en")).toEqual(GAME);
  expect(await loadGameNames("en")).toEqual(GAME);
  expect(calls).toBe(2);
});

test("a new art revision replaces previously loaded names in the same language", async () => {
  const old = { items: { "1": "Камень" } };
  const updated = { items: { ...old.items, "42": "Новый предмет" } };
  configureAdmin({ transport: null, host: { gameNames: async (_lang, revision) => revision === "v1" ? old : updated } });
  expect(await loadGameNames("ru", "v1")).toEqual(old);
  expect(await loadGameNames("ru", "v2")).toEqual(updated);
});

test("newly extracted names win even when an old read finishes after the game update", async () => {
  const added = { items: { "42": "Новый предмет" } };
  let finishOld!: (value: null) => void;
  const slow = new Promise<null>((resolve) => { finishOld = resolve; });
  const reads: string[] = [];
  configureAdmin({ transport: null, host: { gameNames: async (lang, revision) => {
    reads.push(`${lang}:${revision}`);
    return revision === "old" ? slow : added;
  } } });
  const old = loadGameNames("ru", "old");
  expect(await loadGameNames("ru", "new")).toEqual(added);
  finishOld(null);
  await old;
  expect(await loadGameNames("ru", "new")).toEqual(added);
  expect(reads).toEqual(["ru:old", "ru:new"]);
});
