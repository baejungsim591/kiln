// The host seams of 0.2.0-dev.32.17 (Kilnwarden's KILN-ASK 5: they replace its DOM bridge, which found the pickers and
// the map's menu by their labels): AdminHost.creatureBrowse, a "Browse" button in every creature picker whose answer
// goes in through the page's own state, and AdminHost.mapSpotItems, a host's entries in the map's "This spot" menu.
// The host is the test's, in the web harness (src/admin/harness) over a fake KAP socket; the launcher (mock mode) has
// neither. Rules without a page: unit/admin-host-seams.test.tsx.
import { expect, test, type Page } from "@playwright/test";
import { kapServer } from "./fixtures/kapServer";

const HARNESS = (hash: string) => `/src/admin/harness/index.html?kap=ws://kap.test/kap#/servers/lab/admin/${hash}`;
const LOAD = { timeout: 30_000 };
const B = { template: "Enemy_Test_B_Ranged", guid: "4aee896f-4c86-44b9-ac74-d2b081bb8930" };

type Win = { __kilnHarnessHost: unknown; __browseAsked: unknown[]; __browseAnswer: unknown; __spotsAsked: unknown[]; __spotsChosen: unknown[] };

/** Kilnwarden's host with a creature browser that answers `__browseAnswer` (and keeps what it was asked) and one map
 *  entry, "Place a Flame Altar here…", that keeps the spots it was asked for and chosen with. */
async function host(page: Page, answer: unknown) {
  await page.addInitScript(({ answer }) => {
    const w = window as unknown as Win;
    w.__browseAsked = [];
    w.__browseAnswer = answer;
    w.__spotsAsked = [];
    w.__spotsChosen = [];
    w.__kilnHarnessHost = {
      kind: "kilnwarden",
      creatureBrowse: async (ctx: unknown) => { w.__browseAsked.push(ctx); return w.__browseAnswer; },
      mapSpotItems: (spot: unknown) => {
        w.__spotsAsked.push(spot);
        return [{ id: "kw-altar", label: "Place a Flame Altar here…", onSelect: (s: unknown) => { w.__spotsChosen.push(s); } }];
      },
    };
  }, { answer });
}
const asked = (page: Page) => page.evaluate(() => (window as unknown as Win).__browseAsked);

test.describe("AdminHost.creatureBrowse", () => {
  test("Summon now: Browse puts the creature, its level and health in the form; the game's damage stays; the op gets them", async ({ page }) => {
    await host(page, { ...B, level: 30, health: 2.5, damage: null });
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawners"));
    const card = page.locator(".k-card", { has: page.getByRole("heading", { name: "Summon now" }) });
    const box = card.getByRole("combobox", { name: "Creature" });
    await expect(box).toBeVisible(LOAD);
    // its row: the box, the picker's own "#", then Browse
    await card.getByRole("button", { name: "Browse", exact: true }).click();
    await expect(box).toHaveValue("Creature B", LOAD);
    await expect(box).toHaveAttribute("title", "Enemy_Test_B_Ranged");
    await expect(card.getByRole("textbox", { name: "Level", exact: true })).toHaveValue("30");
    await expect(card.getByRole("textbox", { name: "Health", exact: true })).toHaveValue("2.5");
    await expect(card.getByRole("textbox", { name: "Damage", exact: true })).toHaveValue("");
    expect(await asked(page)).toEqual([{ byGuid: false, hasStrength: true }]);
    await card.getByRole("button", { name: "Summon", exact: true }).click();
    await expect.poll(() => kap.frames.filter((f) => f.t === "req" && f.op === "creature_spawn").map((f) => f.args)).toEqual([
      expect.objectContaining({ what: "Enemy_Test_B_Ranged", count: 1, level: 30, health: 2.5 }),
    ]);
    expect((kap.frames.find((f) => f.t === "req" && f.op === "creature_spawn")!.args as Record<string, unknown>).damage).toBeUndefined();
    // asked again, the browser is told the picker's creature now
    await page.evaluate(() => { (window as unknown as Win).__browseAnswer = null; });
    await card.getByRole("button", { name: "Browse", exact: true }).click();
    await expect.poll(() => asked(page)).toHaveLength(2);
    expect((await asked(page))[1]).toEqual({ current: "Enemy_Test_B_Ranged", byGuid: false, hasStrength: true });
    // a null answer (the browser closed) changes nothing
    await expect(box).toHaveValue("Creature B");
  });

  test("Raids > New group: each line's Browse fills that line only", async ({ page }) => {
    await host(page, { ...B, level: 12 });
    await kapServer(page);
    await page.goto(HARNESS("raids"));
    await page.getByRole("button", { name: "Add group" }).click(LOAD);
    const form = page.locator(".k-card", { hasText: "New group" });
    await form.getByRole("button", { name: "Add a line" }).click();
    const line2 = form.getByRole("group", { name: "Line 2" });
    await line2.getByRole("button", { name: "Browse", exact: true }).click();
    await expect(line2.getByRole("combobox", { name: "Creature" })).toHaveValue("Creature B", LOAD);
    await expect(line2.getByRole("textbox", { name: "Level", exact: true })).toHaveValue("12");
    const line1 = form.getByRole("group", { name: "Line 1" });
    await expect(line1.getByRole("combobox", { name: "Creature" })).toHaveValue("");
    await expect(line1.getByRole("textbox", { name: "Level", exact: true })).toHaveValue("");
  });

  test("the Spawn page: by GUID; Browse puts the creature and its strength in the form; the op gets them", async ({ page }) => {
    await host(page, { ...B, level: 50, health: 9 });
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    const box = page.getByRole("combobox", { name: "Creature" });
    await expect(box).toBeVisible(LOAD);
    await page.getByRole("button", { name: "Browse", exact: true }).click();
    await expect(box).toHaveValue("Creature B", LOAD);
    // since the release after 0.2.0-dev.32.27 the Spawn page has Level, Health and Damage: the browser is told so
    expect(await asked(page)).toEqual([{ byGuid: true, hasStrength: true }]);
    await expect(page.getByRole("textbox", { name: "Level", exact: true })).toHaveValue("50");
    await expect(page.getByRole("textbox", { name: "Health", exact: true })).toHaveValue("9");
    await expect(page.getByRole("textbox", { name: "Damage", exact: true })).toHaveValue("");
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect.poll(() => kap.frames.filter((f) => f.t === "req" && f.op === "spawn").map((f) => f.args)).toEqual([
      expect.objectContaining({ guid: B.guid, count: 1, level: 50, health: 9 }),
    ]);
    expect((kap.frames.find((f) => f.t === "req" && f.op === "spawn")!.args as Record<string, unknown>).damage).toBeUndefined();
  });

  test("Spawn recovers a name in Browse's GUID field and explains an answer with no template id", async ({ page }) => {
    await host(page, { template: B.template, guid: B.template });
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    const box = page.getByRole("combobox", { name: "Creature" });
    await expect(box).toBeVisible(LOAD);
    await page.getByRole("button", { name: "Browse", exact: true }).click();
    await expect(box).toHaveValue("Creature B", LOAD);
    await page.evaluate(() => { (window as unknown as Win).__browseAnswer = { template: "Enemy_Unknown", guid: "Enemy_Unknown" }; });
    await page.getByRole("button", { name: "Browse", exact: true }).click();
    await expect(page.getByText("This creature has no template id. Try another creature or refresh the creature list.", { exact: true })).toBeVisible(LOAD);
    await expect(box).toHaveValue("Creature B");
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect.poll(() => kap.frames.filter((f) => f.t === "req" && f.op === "spawn").map((f) => (f.args as { guid: string }).guid)).toEqual([B.guid]);
  });

  test("a browser that fails says so in a toast; the picker keeps its creature", async ({ page }) => {
    await page.addInitScript(() => {
      (window as unknown as Win).__kilnHarnessHost = { kind: "kilnwarden", creatureBrowse: async () => { throw { code: "internal", message: "The browser broke" }; } };
    });
    await kapServer(page);
    await page.goto(HARNESS("spawners"));
    const card = page.locator(".k-card", { has: page.getByRole("heading", { name: "Summon now" }) });
    await card.getByRole("button", { name: "Browse", exact: true }).click(LOAD);
    await expect(page.getByText("The browser broke")).toBeVisible(LOAD);
    await expect(card.getByRole("combobox", { name: "Creature" })).toHaveValue("");
    await expect(card.getByRole("button", { name: "Browse", exact: true })).toBeEnabled();
  });

  test("no browser, no button: the launcher, and a host without one", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/spawn");
    await expect(page.getByRole("combobox", { name: "Creature" })).toBeVisible(LOAD);
    await expect(page.getByRole("button", { name: "Browse", exact: true })).toHaveCount(0);
    await expect(page.locator(".ka-browsebtn")).toHaveCount(0);
  });
});

test.describe("AdminHost.mapSpotItems", () => {
  test("the host's entry is in This spot's menu after the map's own; chosen, the menu closes and the host gets the spot", async ({ page }) => {
    await host(page, null);
    await kapServer(page);
    await page.goto(HARNESS("map"));
    const map = page.locator(".ka-map.leaflet-container");
    await expect(map).toBeVisible(LOAD);
    await map.click({ button: "right", position: { x: 300, y: 300 } });
    const menu = page.locator(".ka-map-menu");
    await expect(menu.locator(".ka-map-mh b")).toHaveText("This spot", LOAD);
    const entry = menu.getByRole("menuitem", { name: "Place a Flame Altar here…" });
    await expect(entry).toBeVisible();
    await expect(entry).toHaveAttribute("data-host-item", "kw-altar");
    // after the spot's own entries, right before the first line across
    expect(await entry.evaluate((el) => el.nextElementSibling?.tagName)).toBe("HR");
    const spots = await page.evaluate(() => (window as unknown as Win).__spotsAsked as { x: number; z: number; ground?: number }[]);
    expect(spots.length).toBeGreaterThanOrEqual(1);
    expect(typeof spots[0].x).toBe("number");
    expect(typeof spots[0].z).toBe("number");
    await entry.click();
    await expect(menu).toHaveCount(0);
    const chosen = await page.evaluate(() => (window as unknown as Win).__spotsChosen as { x: number; z: number }[]);
    expect(chosen).toHaveLength(1);
    expect(chosen[0]).toMatchObject({ x: spots[0].x, z: spots[0].z });
  });

  test("only in a spot's menu: not a marker's or a player's, not in the Pick on the map dialog", async ({ page }) => {
    await host(page, null);
    await kapServer(page);
    await page.goto(HARNESS("map"));
    await page.locator(".ka-altar", { hasText: "Brannoc's hall" }).first().click({ button: "right", ...LOAD });
    await expect(page.locator(".ka-map-menu .ka-map-mh")).toBeVisible(LOAD);
    await expect(page.locator(".ka-map-menu .ka-map-mh b")).not.toHaveText("This spot");
    await expect(page.getByRole("menuitem", { name: "Place a Flame Altar here…" })).toHaveCount(0);
    await page.keyboard.press("Escape");

    await page.goto(HARNESS("spawn"));
    await page.getByLabel("Where").selectOption({ label: "At coordinates" }, LOAD);
    await page.getByRole("button", { name: "Pick on the map" }).click();
    const dialog = page.getByRole("dialog", { name: /Pick a spot on the map/ });
    const map = dialog.locator(".ka-map.leaflet-container");
    await expect(map).toBeVisible(LOAD);
    await page.waitForTimeout(500); // the dialog's fade in, the map's first size
    const b = (await map.boundingBox())!;
    await page.mouse.click(b.x + b.width / 2, b.y + b.height / 2, { button: "right" });
    await expect(dialog.locator(".ka-map-menu").getByText("Use this spot", { exact: true })).toBeVisible(LOAD);
    await expect(dialog.getByRole("menuitem", { name: "Place a Flame Altar here…" })).toHaveCount(0);
  });

  test("the launcher's spot menu has no host entries", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/map");
    const map = page.locator(".ka-map.leaflet-container");
    await expect(map).toBeVisible(LOAD);
    await map.click({ button: "right", position: { x: 300, y: 300 } });
    await expect(page.locator(".ka-map-menu .ka-map-mh b")).toHaveText("This spot", LOAD);
    await expect(page.locator(".ka-map-menu [data-host-item]")).toHaveCount(0);
  });
});
