// The admin pages' pickers in a real page (src/admin/pick): the creature picker where AlphaNovaLight found a text box
// (Kilnwarden's Raids > New group: the web harness with host.kind "kilnwarden" over a fake KAP socket), its keys, the
// stored id's name, the raw-id box and the text box where the server has no catalog; then, in the launcher's mock, the
// Spawn page, Give item, the Content and Game data pages' typed fields, and "Pick on the map".
// Their rows and rules are unit-tested (unit/admin-*-picker.test.tsx, admin-pick-*.test.ts*); here it is the focus,
// the keyboard and the ops that go out.
import { expect, test, type Page } from "@playwright/test";
import { kapServer } from "./fixtures/kapServer";
import { installProtect } from "./fixtures/protectMock";

const HARNESS = (hash: string) => `/src/admin/harness/index.html?kap=ws://kap.test/kap#/servers/lab/admin/${hash}`;
const LOAD = { timeout: 30_000 };
// a picker row by what it is inside the game: never drawn as text (owner 2026-11-29), only the row's hover title and
// its accessible description
const optionByRef = (scope: { locator: Page["locator"] }, ref: string) => scope.locator(`[role="option"][title*="${ref}"]`);

async function kilnwardenHost(page: Page) {
  await page.addInitScript(() => { (window as unknown as { __kilnHarnessHost: unknown }).__kilnHarnessHost = { kind: "kilnwarden" }; });
}

test("the inspector enforces the creature field's own limits", async ({ page }) => {
  await kapServer(page, (world) => {
    world.nextEntity = 90000;
    world.run("creature_spawn", { what: "Enemy_Test_A_Melee", x: 0, y: 0, z: 0 });
  });
  await page.goto(HARNESS("creatures"));
  const card = page.locator(".k-card", { has: page.getByRole("heading", { name: "Inspect", exact: true }) });
  const entity = card.getByRole("textbox", { name: "Entity id" });
  await entity.fill("90000", LOAD);
  await entity.press("Enter");
  const field = card.getByLabel("Field", { exact: true });
  const box = card.getByRole("textbox", { name: "Value" });
  await field.selectOption("speed");
  await box.fill("21");
  await expect(box).toHaveAttribute("aria-invalid", "true");
  await field.selectOption("damage");
  await expect(box).toHaveAttribute("max", "1000");
  await field.selectOption("loot-slots");
  await expect(card.getByRole("textbox", { name: "Loot slots, at most" })).toHaveAttribute("max", "255");
});

test("a session with gamedata_set alone has no reset or first-edit Undo", async ({ page }) => {
  await kapServer(page, (world) => { world.ops = world.ops.filter((op) => op !== "gamedata_reset"); });
  await page.goto(HARNESS("gamedata"));
  await page.getByRole("radiogroup", { name: "Section" }).getByRole("radio", { name: "templates" }).click(LOAD);
  await page.getByRole("table", { name: "Entries" }).locator('[data-raw-id="template_test_A"]').click(LOAD);  // the debug name: the row name's hover title, never drawn
  await page.getByRole("button", { name: "Advanced: set a path by hand" }).click();
  await expect(page.getByRole("button", { name: "Reset", exact: true })).toHaveCount(0);
  await page.getByRole("button", { name: "More: Health.max" }).click();
  await expect(page.getByText("Set: 1 value(s) changed")).toBeVisible(LOAD);
  await expect(page.getByRole("button", { name: "Undo", exact: true })).toHaveCount(0);
});

test.describe("Kilnwarden's Raids > New group", () => {
  test("the open list is not drawn while its box is scrolled out of sight, and comes back with it", async ({ page }) => {
    // the list is on the body: a box scrolled up under the page's head left its list floating there, with no box
    await page.setViewportSize({ width: 1280, height: 480 });
    await kilnwardenHost(page);
    await kapServer(page);
    await page.goto(HARNESS("raids"));
    await page.getByRole("button", { name: "Add group" }).click(LOAD);
    const box = page.locator(".k-card", { hasText: "New group" }).getByRole("combobox", { name: "Creature" });
    await box.click();
    const list = page.getByRole("listbox", { name: "Creature" });
    await expect(list.getByRole("option").first()).toBeVisible(LOAD);
    // the page's own scroll box (as Kilnwarden's and the launcher's pages scroll) takes the box above its top
    const out = await box.evaluate((el) => {
      let s = el.parentElement;
      while (s && !(s.scrollHeight > s.clientHeight && /auto|scroll/.test(getComputedStyle(s).overflowY))) s = s.parentElement;
      if (!s) return false;
      s.scrollTop += el.getBoundingClientRect().bottom - s.getBoundingClientRect().top + 40;
      return el.getBoundingClientRect().bottom < s.getBoundingClientRect().top;
    });
    expect(out, "the box is scrolled out of sight").toBe(true);
    await expect(list).toBeHidden();
    await expect(box).toBeFocused();
    // scrolled back, the list is there again, under its box
    await box.evaluate((el) => el.scrollIntoView({ block: "center" }));
    await expect(list).toBeVisible();
    const [b, l] = [(await box.boundingBox())!, (await list.boundingBox())!];
    expect(Math.abs(l.y - (b.y + b.height)) <= 8 || Math.abs(l.y + l.height - b.y) <= 8, "the list stands at its box").toBe(true);
  });

  test("the Creature field is a picker: search, arrows, Enter, Esc; the stored id's name; a raw id", async ({ page }) => {
    await kilnwardenHost(page);
    const kap = await kapServer(page);
    await page.goto(HARNESS("raids"));
    await page.getByRole("button", { name: "Add group" }).click(LOAD);
    const form = page.locator(".k-card", { hasText: "New group" });
    const box = form.getByRole("combobox", { name: "Creature" });
    await expect(box).toBeVisible();
    await expect(box).toHaveAttribute("placeholder", "Search creatures by name");
    await expect(box).toHaveAttribute("aria-expanded", "false");

    // a click opens the whole catalog, in groups by kind, with the level beside each name (the template name only its
    // hover title and description)
    await box.click();
    const list = page.getByRole("listbox", { name: "Creature" });
    await expect(list).toBeVisible(LOAD);
    await expect(box).toHaveAttribute("aria-expanded", "true");
    await expect(list.getByRole("group", { name: "Enemies" })).toBeVisible();
    await expect(list.getByRole("option").first()).toContainText("Creature");
    await expect(list.getByRole("option").first()).not.toContainText("Enemy_Test_");
    await expect(list.getByRole("option").first()).toHaveAttribute("title", /^Enemy_Test_/);
    await expect(list.getByRole("option").first()).toHaveAccessibleDescription(/^Enemy_Test_/);
    await expect(list.getByRole("option").first()).toContainText("level");
    // the open list is drawn over the page, not clipped by the picker's own box (an option below it can be clicked
    // where it is shown)
    const third = list.getByRole("option").nth(2);
    expect(await third.evaluate((el) => {
      const r = el.getBoundingClientRect();
      const at = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
      return !!at && el.contains(at);
    })).toBe(true);

    // typing narrows it; the arrows move the highlight the box points at; Enter picks
    await box.fill("creature b");
    await expect(list.getByRole("option", { name: /Creature B/ })).toBeVisible();
    await expect(list.getByRole("option", { name: /Creature A/ })).toHaveCount(0);
    await box.press("ArrowDown");
    const active = await box.getAttribute("aria-activedescendant");
    expect(active).toBeTruthy();
    await expect(page.locator(`[id="${active}"]`)).toHaveAttribute("aria-selected", "true");
    await box.press("Enter");
    await expect(list).toBeHidden();
    await expect(box).toHaveValue("Creature B");
    await expect(form.locator(".ka-pick-id")).toHaveCount(0);
    await expect(box).toHaveAttribute("title", "Enemy_Test_B_Ranged");
    await expect(box).toHaveAccessibleDescription("Enemy_Test_B_Ranged");
    await expect(box).toBeFocused();

    // Esc closes the list and nothing else
    await box.press("ArrowDown");
    await expect(list).toBeVisible();
    await box.press("Escape");
    await expect(list).toBeHidden();
    await expect(form).toBeVisible();
    await expect(box).toHaveValue("Creature B");

    // saved by template name, as before; the list names the creature
    await form.getByRole("textbox").first().fill("Pack B");
    await form.getByRole("button", { name: "Save" }).click();
    await expect(page.getByText("Group Pack B saved")).toBeVisible(LOAD);
    const sent = kap.frames.find((f) => f.t === "req" && f.op === "groups_set")?.args as { name: string; lines: { what: string; count: number }[] };
    expect(sent.name).toBe("Pack B");
    expect(sent.lines[0]).toMatchObject({ what: "Enemy_Test_B_Ranged", count: 3 });
    const row = page.getByRole("row", { name: /Pack B/ });
    await expect(row).toContainText("3× Creature B");

    // editing it shows the stored id's name; the raw-id box holds the id itself and takes another
    await row.getByRole("button", { name: "Edit" }).click();
    const edit = page.locator(".k-card", { hasText: "Edit Pack B" });
    await expect(edit.getByRole("combobox", { name: "Creature" })).toHaveValue("Creature B");
    await edit.getByRole("button", { name: "Advanced: paste a raw id" }).click();
    const raw = edit.getByRole("textbox", { name: "Creature" });
    await expect(raw).toHaveValue("Enemy_Test_B_Ranged");
    await expect(raw).toHaveAttribute("placeholder", "Variant id or template name");
    await raw.fill("Enemy_Test_C_Caster");
    await edit.getByRole("button", { name: "Back to the list" }).click();
    await expect(edit.getByRole("combobox", { name: "Creature" })).toHaveValue("Creature C");
  });

  test("a server without the creature catalog (an older Kiln.Admin, a role without the op): the text box, with a hint", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page, (world) => { world.ops = world.ops.filter((op) => op !== "creature_catalog"); });
    await page.goto(HARNESS("raids"));
    await page.getByRole("button", { name: "Add group" }).click(LOAD);
    const form = page.locator(".k-card", { hasText: "New group" });
    const box = form.getByRole("textbox", { name: "Creature" });
    await expect(box).toBeVisible();
    await expect(box).toHaveAttribute("placeholder", "Variant id or template name");
    await expect(form.getByRole("combobox", { name: "Creature" })).toHaveCount(0);
    await expect(form.getByText("This server doesn't list its creatures")).toBeVisible();
    await box.fill("Enemy_Test_A_Melee");
    await expect(box).toHaveValue("Enemy_Test_A_Melee");
  });
});

for (const localized of ["Тестовый меч", "Épée", "剣"]) {
  test(`Players > Give an item searches ${localized} and English against the live catalog`, async ({ page }) => {
    const { frames } = await kapServer(page);
    await page.addInitScript((name) => {
      Object.assign(window, { __kilnHarnessHost: { gameNames: async () => ({
        items: { "1588514360": name, "4294967295": name },
        englishItems: { "1588514360": "Training blade" },
      }) } });
    }, localized);
    await page.goto(HARNESS("players"));
    const box = page.getByRole("combobox", { name: "Give an item" });
    for (const query of [localized, "training blade", "Test Sword T1"]) {
      await box.fill(query);
      await expect.poll(() => frames.some(f => f.op === "item_search" && (f.args as { q?: string })?.q === query)).toBe(true);
      const option = page.getByRole("option", { name: new RegExp(localized) });
      await expect(option).toHaveCount(1);
      await expect(option).toHaveAttribute("title", /#1588514360$/);
    }
    await page.getByRole("option", { name: new RegExp(localized) }).click();
    await expect(box).toHaveValue(localized);
    await expect(page.getByRole("radiogroup", { name: "Rarity" })).toBeVisible();
  });
}

test.describe("the launcher's own pages (mock mode)", () => {
  test("Spawn: a creature from the list, spawned by its template GUID", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/spawn");
    const box = page.getByRole("combobox", { name: "Creature" });
    await expect(box).toBeVisible(LOAD);
    await box.fill("creature a");
    await expect(page.getByRole("listbox").getByRole("option", { name: /Creature A/ })).toBeVisible(LOAD);
    await box.press("ArrowDown");
    await box.press("Enter");
    await expect(box).toHaveValue("Creature A");
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect(page.getByText("Spawned 1 × Creature A")).toBeVisible(LOAD);
    // the types seen near players: each by the name it goes by here, its template name only the name box's hover title
    const seen = page.getByRole("table", { name: "Seen enemy types" });
    await expect(seen.getByRole("textbox").first()).toHaveAttribute("title", /^Enemy_Test_/, LOAD);
    await expect(seen.getByRole("columnheader", { name: "Template" })).toHaveCount(0);
    await expect(seen).not.toContainText("Enemy_Test_");
  });

  test("Players > Give an item: the item picker lists category and rarity; the amount is a stepper", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/players");
    const box = page.getByRole("combobox", { name: "Give an item" });
    await expect(box).toBeVisible(LOAD);
    await box.fill("sword");
    const list = page.getByRole("listbox");
    const first = list.getByRole("option").first();
    await expect(first).toContainText("Test Sword T1", LOAD);
    await expect(first).toContainText("Weapons");
    // its debug name and number: the row's hover title and description, never drawn
    await expect(first).not.toContainText("#");
    await expect(first).toHaveAttribute("title", /^Test_Weapon_Sword_T1 · #\d+$/);
    await expect(first).toHaveAccessibleDescription(/^Test_Weapon_Sword_T1 · #\d+$/);
    await first.click();
    await expect(box).toHaveValue("Test Sword T1");
    const amount = page.getByRole("group", { name: "Amount" });
    await amount.getByRole("button", { name: "More: Amount" }).click();
    await expect(amount.getByRole("textbox")).toHaveValue("2");
    await expect(page.getByRole("radiogroup", { name: "Rarity" })).toBeVisible();
    // the level stepper has its label, the rarity is one line of named gems, and Give is the form's one filled button
    // on a row of its own, saying what it gives
    await expect(page.getByRole("group", { name: "Level" })).toBeVisible();
    await expect(page.locator(".ka-give").getByText("Level", { exact: true })).toBeVisible();
    const gems = page.getByRole("radiogroup", { name: "Rarity" });
    await gems.getByRole("radio", { name: "Epic", exact: true }).click();
    await expect(page.locator(".ka-rarity-word")).toHaveText("Epic");
    const tops = await gems.getByRole("radio").evaluateAll((els) => [...new Set(els.map((e) => Math.round(e.getBoundingClientRect().top)))]);
    expect(tops.length, "the rarity choice is one line").toBe(1);
    const give = page.getByRole("button", { name: "Give 2 × Test Sword T1" });
    await expect(give).toHaveClass(/k-btn-primary/);
    const row = await give.evaluate((el) => { const r = el.getBoundingClientRect(); const p = el.parentElement!.getBoundingClientRect(); return { w: Math.round(r.width), pw: Math.round(p.width) }; });
    expect(row.w, "Give has a row of its own").toBe(row.pw);
    await give.click();
    await expect(page.getByText(/Gave 2 × Test Sword T1/)).toBeVisible(LOAD);
  });

  test("a picker in a narrow column: every row shows its whole name, the list is wider than its box and stays in the window", async ({ page }) => {
    // Give an item sits in a 300 px aside: the rows' facts and ids took the whole row there and the names were gone
    await page.goto("/#/servers/lab/admin/players");
    const box = page.getByRole("combobox", { name: "Give an item" });
    await expect(box).toBeVisible(LOAD);
    await box.fill("sword");
    const list = page.getByRole("listbox");
    await expect(list.getByRole("option").first()).toContainText("Test Sword T1", LOAD);
    const names = await list.locator(".ka-pick-name").evaluateAll((els) => els.map((e) => ({ text: e.textContent ?? "", w: e.getBoundingClientRect().width, cut: e.scrollWidth > Math.ceil(e.getBoundingClientRect().width) + 1 })));
    expect(names.length).toBeGreaterThanOrEqual(5);
    for (const n of names) {
      expect(n.w, `"${n.text}" is drawn`).toBeGreaterThan(60);
      expect(n.cut, `"${n.text}" is whole`).toBe(false);
    }
    // the name is the row's first line: above its facts and its id
    const order = await list.getByRole("option").first().evaluate((el) => {
      const top = (sel: string) => el.querySelector(sel)!.getBoundingClientRect().top;
      return top(".ka-pick-name") < top(".ka-pick-meta");
    });
    expect(order).toBe(true);
    const frame = await page.evaluate(() => {
      const l = document.querySelector("[role=listbox]")!.getBoundingClientRect();
      const b = document.querySelector(".ka-give .ka-pick-box")!.getBoundingClientRect();
      return { list: l.width, box: b.width, left: l.left, right: l.right, bottom: l.bottom, vw: innerWidth, vh: innerHeight };
    });
    expect(frame.list).toBeGreaterThan(frame.box);
    expect(frame.list).toBeGreaterThanOrEqual(360);
    expect(frame.left).toBeGreaterThanOrEqual(0);
    expect(frame.right).toBeLessThanOrEqual(frame.vw);
    expect(frame.bottom).toBeLessThanOrEqual(frame.vh);
    // an icon has its tile (here the fallback glyph: the mock has no game art), larger than the 26 px it was
    const tile = await list.locator(".ka-tile").first().evaluate((e) => e.getBoundingClientRect().width);
    expect(tile).toBeGreaterThanOrEqual(36);
  });

  test("a search on its way shows skeleton rows; nothing found says so and what to do", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/players");
    const box = page.getByRole("combobox", { name: "Give an item" });
    await expect(box).toBeVisible(LOAD);
    await box.click();
    await expect(page.getByRole("listbox")).toContainText("Type 2 letters or more to search.");
    await box.pressSequentially("sw");
    // the answer is debounced: the rows that stand for it are there at once
    await expect(page.locator(".ka-pick-skel").first()).toBeVisible();
    await expect(page.getByRole("listbox").getByRole("option").first()).toContainText("Test Sword", LOAD);
    await expect(page.locator(".ka-pick-skel")).toHaveCount(0);
    await box.fill("zzzzzz");
    await expect(page.getByRole("listbox")).toContainText("No match for “zzzzzz”", LOAD);
    await expect(page.getByRole("listbox")).toContainText("Try another word");
  });

  test("Content: an entry found by name in groups by kind; its fields are typed controls with the game's value and a reset", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/content");
    const box = page.getByRole("combobox", { name: "Look up" });
    await expect(box).toBeVisible(LOAD);
    await box.fill("sword_t1");
    const list = page.getByRole("listbox");
    await expect(list.getByRole("group", { name: "Items" })).toBeVisible(LOAD);
    await expect(list.getByRole("group", { name: "Recipes" })).toBeVisible();
    // a row leads with the name players see, its kind and rarity as words, on a tile; the debug name is only its hover
    // title and its description
    const hit = optionByRef(list.getByRole("group", { name: "Items" }), "Test_Weapon_Sword_T1");
    await expect(hit.locator(".ka-pick-name")).toHaveText("Test Sword T1");
    await expect(hit.locator(".ka-pick-meta")).toContainText("Weapons");
    await expect(hit).toHaveAttribute("title", /^Test_Weapon_Sword_T1 · 0x/);
    await expect(hit).toHaveAccessibleDescription(/^Test_Weapon_Sword_T1 · 0x/);
    await expect(hit).not.toContainText("Test_Weapon_Sword_T1");
    await expect(hit.locator("small")).toHaveCount(0);
    await expect(hit.locator(".ka-tile")).toBeVisible();
    // a recipe is named after what it makes, and shows that item's tile
    const recipe = optionByRef(list.getByRole("group", { name: "Recipes" }), "Recipe_Test_Weapon_Sword_T1");
    await expect(recipe.locator(".ka-pick-name")).toHaveText("Test Sword T1");
    await expect(recipe.locator(".ka-tile")).toBeVisible();
    await hit.click();
    // the entry's card too: the name players see, then its kind; its debug name and ids only the name's hover title,
    // which is its accessible description (no hidden copy: Ctrl+F, getByText and a heading's name never see it)
    const entryName = page.locator(".ka-entry .ka-entry-name");
    await expect(entryName).toHaveText("Test Sword T1", LOAD);
    await expect(entryName.locator("[title]")).toHaveAttribute("title", /^Test_Weapon_Sword_T1 · 0x/);
    await expect(entryName.locator("[title]")).toHaveAccessibleDescription(/^Test_Weapon_Sword_T1 · 0x/);
    await expect(page.getByText("Test_Weapon_Sword_T1")).toHaveCount(0);
    await expect(page.locator(".ka-entry .ka-entry-sub")).not.toContainText("Test_Weapon_Sword_T1");
    await expect(page.locator(".ka-entry .ka-entry-sub .k-mono")).toHaveCount(0);
    // an enum is a segmented choice: one click changes it, and the row then shows the game's value and Reset
    const rarity = page.getByRole("row", { name: /^rarity/ });
    await expect(rarity.getByRole("radiogroup")).toBeVisible(LOAD);
    const was = await rarity.getByRole("radio", { checked: true }).innerText();
    const other = was === "Rare" ? "Epic" : "Rare";
    await rarity.getByRole("radio", { name: other, exact: true }).click();
    // the toast names the entry as players do, never by its debug name
    await expect(page.getByText(`Test Sword T1: rarity = ${other}`)).toBeVisible(LOAD);
    await expect(rarity.getByRole("radio", { name: other, exact: true })).toBeChecked();
    await expect(rarity).toContainText(was);
    await rarity.getByRole("button", { name: "Reset" }).click();
    await expect(rarity.getByRole("radio", { name: was, exact: true })).toBeChecked(LOAD);
    // Kiln.Admin lists recipe quantities separately from writable scalar fields.
    await box.fill("Recipe_Test_Weapon_Sword_T1");
    await optionByRef(list.getByRole("group", { name: "Recipes" }), "Recipe_Test_Weapon_Sword_T1").click(LOAD);
    const needs = page.getByRole("group", { name: "Needs" });
    await expect(needs).toContainText("Test Logs T1", LOAD);
    await expect(needs).toContainText("× 6");
    await expect(needs.getByRole("button")).toHaveCount(0);
    // an ingredient row: its tile, the name players see; the debug name only its hover title (its description)
    const logs = needs.locator(".ka-ingredient").first();
    await expect(logs.locator(".ka-ingredient-shown")).toHaveText("Test Logs T1");
    await expect(logs.locator("small")).toHaveCount(0);
    await expect(logs.locator(".ka-ingredient-shown [title]")).toHaveAttribute("title", "Test_Material_Logs_T1");
    await expect(page.getByText("Test_Material_Logs_T1")).toHaveCount(0);
    await expect(logs.locator(".ka-tile")).toBeVisible();
    // an entry is found by the name players see, not only by its debug name
    await box.fill("test axe");
    await expect(list.getByRole("group", { name: "Items" }).getByRole("option").first().locator(".ka-pick-name")).toHaveText(/^Test Axe T\d$/, LOAD);
    // and a recipe by the name of what it makes (its row is named after it): Recipe_Test_Weapon_Axe_T1 for "test axe t1",
    // first, as the item whose name that is
    await expect(list.getByRole("group", { name: "Recipes" }).getByRole("option").first().locator(".ka-pick-name")).toHaveText(/^Test Axe T\d$/, LOAD);
    await box.fill("test axe t1");
    await expect(list.getByRole("group", { name: "Recipes" }).getByRole("option").first()).toHaveAttribute("title", /^Recipe_Test_Weapon_Axe_T1 /, LOAD);
    await expect(list.getByRole("group", { name: "Items" }).getByRole("option").first()).toHaveAttribute("title", /^Test_Weapon_Axe_T1 /);
    // an entry nobody has a display name for (a drop table): a readable guess, marked as one; found by its debug name,
    // which is only its hover title
    await box.fill("Drop_Test_Creature_A");
    const drop = optionByRef(list, "Drop_Test_Creature_A");
    await expect(drop.locator(".ka-pick-name")).toHaveText("Test Creature A", LOAD);
    await expect(drop.locator(".ka-pick-name")).toHaveClass(/ka-name-guess/);
  });

  test("Content > New content: what a mod's item is based on reads as a name; its debug name only the hover title", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/content");
    await page.getByRole("tab", { name: /New content/ }).click(LOAD);
    const table = page.getByRole("table", { name: "Definitions" });
    const shard = table.getByRole("row", { name: /Test Shard/ });
    await expect(shard).toBeVisible(LOAD);
    // a game item nobody named here: a marked guess, the debug name after the guess note
    await expect(shard.locator('[data-raw-id="Test_Material_Resin_T1"]')).toHaveText("Test Material Resin (T1)", LOAD);
    await expect(shard.locator('[data-raw-id="Test_Material_Resin_T1"]')).toHaveAttribute("title", /\nTest_Material_Resin_T1$/);
    await expect(table).not.toContainText("Test_Material_Resin_T1");
    // the open definition's card says the same
    await shard.click();
    const card = page.locator(".k-card", { has: page.locator(".ka-entry-name", { hasText: "Test Shard" }) });
    await expect(card.locator('[data-raw-id="Test_Material_Resin_T1"]')).toBeVisible(LOAD);
    await expect(card).not.toContainText("Test_Material_Resin_T1");
  });

  test("Content on an older Kiln.Admin (one field at a time): the card and its toast name the entry, never by its debug name", async ({ page }) => {
    await kapServer(page, (world) => { world.ops = world.ops.filter((op) => op !== "content_entry"); });
    await page.goto(HARNESS("content"));
    const box = page.getByRole("combobox", { name: "Look up" });
    await box.fill("Test_Weapon_Sword_T1", LOAD);
    await optionByRef(page.getByRole("listbox").getByRole("group", { name: "Items" }), "Test_Weapon_Sword_T1 ").click(LOAD);
    const card = page.locator(".k-card", { hasText: "one field at a time" });
    await expect(card).toBeVisible(LOAD);
    await expect(card.locator('[data-raw-id="Test_Weapon_Sword_T1"]')).toHaveAttribute("title", /Test_Weapon_Sword_T1$/);
    await expect(card).not.toContainText("Test_Weapon_Sword_T1");
    await card.getByRole("textbox", { name: "Field" }).fill("rarity");
    await card.getByRole("button", { name: "Read" }).click();
    await card.getByRole("textbox", { name: "New value" }).fill("Epic", LOAD);
    await card.getByRole("button", { name: "Set", exact: true }).click();
    const done = page.getByText(/\.rarity = Epic \(temporary\)/);
    await expect(done).toBeVisible(LOAD);
    await expect(done).not.toContainText("Test_Weapon_Sword_T1");
  });

  test("a drop stack edit addresses the selected stack's native field", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/content");
    await page.getByRole("combobox", { name: "Look up" }).fill("Drop_Test_Creature_A", LOAD);
    await optionByRef(page.getByRole("listbox"), "Drop_Test_Creature_A").click(LOAD);
    const table = page.getByRole("table").filter({ has: page.getByRole("columnheader", { name: "Chance" }) });
    await table.getByRole("button", { name: "More: [1].countMax", exact: true }).click();
    await expect(page.getByText("Test Creature A: [1].countMax = 2")).toBeVisible(LOAD);
  });

  test("Game data: a section's entries, values as steppers, a reset per field", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/gamedata");
    await page.getByRole("radiogroup", { name: "Section" }).getByRole("radio", { name: "templates" }).click(LOAD);
    await page.getByRole("table", { name: "Entries" }).locator('[data-raw-id="template_test_A"]').click(LOAD);  // the debug name: the row name's hover title, never drawn
    const health = page.getByRole("row", { name: /^Health\.max/ });
    await expect(health.getByRole("textbox")).toHaveValue("100", LOAD);
    await expect(health.getByRole("button", { name: "Reset" })).toHaveCount(0);
    await health.getByRole("button", { name: "More: Health.max" }).click();
    await expect(page.getByText("Set: 1 value(s) changed")).toBeVisible(LOAD);
    await expect(health.getByRole("textbox")).toHaveValue("105", LOAD);  // a fraction of that size steps by 5
    await health.getByRole("button", { name: "Reset" }).click();
    await expect(health.getByRole("textbox")).toHaveValue("100", LOAD);
    // another section: the rows are the entry's own leaves (gamedata_get answers the entry's node around them), and a
    // step sets that path
    await page.getByRole("radiogroup", { name: "Section" }).getByRole("radio", { name: "buffs" }).click();
    await page.getByRole("table", { name: "Entries" }).locator('[data-raw-id="buff_test_A"]').click(LOAD);  // the debug name: the row name's hover title, never drawn
    const buffHealth = page.getByRole("row", { name: /^Health\.max/ });
    await expect(buffHealth.getByRole("textbox")).toHaveValue("100", LOAD);
    await expect(page.getByRole("row", { name: /^address/ })).toHaveCount(0);
    await buffHealth.getByRole("button", { name: "More: Health.max" }).click();
    await expect(buffHealth.getByRole("textbox")).toHaveValue("101", LOAD);  // no type named here: a whole number steps by 1
    // the picker finds an entry of any section by name
    const box = page.getByRole("combobox", { name: "Search" });
    await page.getByRole("radiogroup", { name: "Section" }).getByRole("radio", { name: "All" }).click();
    await box.fill("buff_test_B");
    await optionByRef(page.getByRole("listbox"), "buff_test_B").click(LOAD);
    // the card's heading is the (guessed) name and its section; the debug name only the name's hover title
    const heading = page.getByRole("heading", { name: /^Buff Test B buffs$/ });
    await expect(heading).toBeVisible(LOAD);
    await expect(heading.locator('[data-raw-id^="buff_test_B"]')).toHaveAttribute("title", /\nbuff_test_B/);
  });

  test("coordinates: Pick on the map opens the map in a dialog, and Use this spot fills the boxes", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/spawn");
    await page.getByLabel("Where").selectOption({ label: "At coordinates" }, LOAD);
    await page.getByRole("button", { name: "Pick on the map" }).click();
    const dialog = page.getByRole("dialog", { name: /Pick a spot on the map/ });
    await expect(dialog).toBeVisible();
    const map = dialog.locator(".ka-map.leaflet-container");
    await expect(map).toBeVisible(LOAD);
    await page.waitForTimeout(500); // the dialog's fade in, the map's first size
    const b = (await map.boundingBox())!;
    await page.mouse.click(b.x + b.width / 2, b.y + b.height / 2, { button: "right" });
    await dialog.locator(".ka-map-menu").getByText("Use this spot", { exact: true }).click(LOAD);
    await expect(dialog).toBeHidden();
    await expect(page.locator("input[aria-label=x]")).not.toHaveValue("");
    await expect(page.locator("input[aria-label=z]")).not.toHaveValue("");
  });

  test("Zones: the centre from where a player stands is one click on the player; Pick on the map is a button", async ({ page }) => {
    await page.goto("/#/servers/lab/admin/zones");
    const who = page.getByRole("group", { name: "Where a player stands" });
    await expect(who).toBeVisible(LOAD);
    // no native select beside the pickers any more
    await expect(page.locator(".k-aside select")).toHaveCount(0);
    await who.getByRole("button", { name: "Where Brannoc stands" }).click();
    await expect(page.locator("input[aria-label=x]")).not.toHaveValue("");
    await expect(page.locator("input[aria-label=z]")).not.toHaveValue("");
    const map = page.getByRole("button", { name: "Pick on the map" });
    await expect(map.locator("svg")).toBeVisible();
    // it has a button's ring (it was a ghost: bare words)
    expect(await map.evaluate((el) => getComputedStyle(el).boxShadow)).not.toBe("none");
  });
});

test.describe("Kilnwarden's Teams and Bases", () => {
  test("Teams: the colour swatches are a grid whose last one is never alone on a row", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page, (world) => installProtect(world));
    await page.goto(HARNESS("teams"));
    await page.getByRole("button", { name: "New team" }).click(LOAD);
    const rows = await page.getByRole("radiogroup", { name: "Colour" }).locator(".ka-swatch").evaluateAll((els) => {
      const by = new Map<number, number>();
      for (const e of els) { const t = Math.round(e.getBoundingClientRect().top); by.set(t, (by.get(t) ?? 0) + 1); }
      return [...by.values()];
    });
    expect(rows).toEqual([6, 5]);
    // a row's buttons stand on the row, side by side
    const row = page.getByRole("row", { name: /Ember Guard/ });
    const tops = await row.getByRole("button").evaluateAll((els) => els.map((e) => Math.round(e.getBoundingClientRect().top)));
    expect(new Set(tops).size).toBe(1);
  });

  test("Raids: a group row's Launch now, Edit and Remove stand on its row; a line's remove button is on the line's head", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page, (world) => { world.run("groups_set", { name: "Wolf pack", lines: [{ what: "Enemy_Test_A_Melee", count: 3, loot: "game" }] }); });
    await page.goto(HARNESS("raids"));
    const row = page.getByRole("row", { name: /Wolf pack/ });
    await expect(row).toBeVisible(LOAD);
    const box = (await row.boundingBox())!;
    for (const name of ["Launch now", "Edit", "Remove"]) {
      const b = (await row.getByRole("button", { name, exact: true }).boundingBox())!;
      expect(b.y, `${name} is on the row`).toBeGreaterThanOrEqual(box.y);
      expect(b.y + b.height, `${name} is on the row`).toBeLessThanOrEqual(box.y + box.height + 1);
    }
    await page.getByRole("button", { name: "Add group" }).click();
    const line = page.getByRole("group", { name: "Line 1" });
    const head = (await line.locator(".ka-line-head").boundingBox())!;
    const x = (await line.getByRole("button", { name: "Remove line 1" }).boundingBox())!;
    expect(x.y).toBeGreaterThanOrEqual(head.y - 1);
    expect(x.y + x.height).toBeLessThanOrEqual(head.y + head.height + 1);
  });

  test("Bases: the owner team is a picker with the teams' colours; a lock's object is picked from the world's chests nearby", async ({ page }) => {
    await kilnwardenHost(page);
    const kap = await kapServer(page, (world) => installProtect(world));
    await page.goto(HARNESS("bases"));
    await page.getByRole("row", { name: /Brannoc's hall/ }).getByRole("button", { name: "Edit" }).click(LOAD);
    const base = page.locator(".k-card", { hasText: "Base Brannoc's hall" });
    await expect(base.locator("select")).toHaveCount(0);
    const team = base.getByRole("combobox", { name: "Owner team" });
    await expect(team).toHaveValue("Tidewardens");
    await team.click();
    const list = page.getByRole("listbox", { name: "Owner team" });
    await expect(list.getByRole("option", { name: /No team/ })).toBeVisible();
    await expect(list.getByRole("option", { name: /Ember Guard/ }).locator(".ka-team-tile")).toBeVisible();
    await list.getByRole("option", { name: /Ember Guard/ }).click();
    await expect(team).toHaveValue("Ember Guard");
    await base.getByRole("button", { name: "Save" }).click();
    await expect.poll(() => (kap.frames.find((f) => f.t === "req" && f.op === "bases_set")?.args as { team?: string } | undefined)?.team).toBe("t-ember");

    await page.getByRole("button", { name: "Lock an object" }).click();
    const lock = page.locator(".k-card", { has: page.getByRole("heading", { name: "Lock an object" }) });
    const near = lock.getByRole("group", { name: "World chests near" });
    await near.getByRole("button", { name: "World chests near Brannoc" }).click();
    const chests = lock.locator(".ka-nearby-list").getByRole("button");
    await expect(chests).toHaveCount(4, LOAD);
    await expect(chests.nth(3)).toBeDisabled();  // nobody is near it: no entity now
    // a chest's row is its name and facts; its template, entity and loot id only the row's hover title
    await expect(chests.nth(1)).toHaveAttribute("title", "Prop_Loot_T2_Chest_Iron · #7202");
    await expect(chests.nth(3)).toHaveAttribute("title", /\nProp_Loot_T2_Chest_Iron · 0x51c0a004$/);
    await expect(lock.locator(".ka-nearby-list")).not.toContainText("#720");
    await expect(lock.locator(".ka-nearby-list")).not.toContainText("0x51c0a0");
    await chests.nth(1).click();
    await expect(lock.getByRole("textbox", { name: "Entity" })).toHaveValue("7202");
    await lock.getByRole("button", { name: "Lock", exact: true }).click();
    await expect.poll(() => (kap.frames.find((f) => f.t === "req" && f.op === "objects_protect")?.args as { entity?: number } | undefined)?.entity).toBe(7202);
  });

  test("Bases: a server that lists no objects near a spot keeps the entity id box and says why", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page, (world) => installProtect(world, { chests: false }));
    await page.goto(HARNESS("bases"));
    await page.getByRole("button", { name: "Lock an object" }).click(LOAD);
    const lock = page.locator(".k-card", { has: page.getByRole("heading", { name: "Lock an object" }) });
    await expect(lock.getByRole("textbox", { name: "Entity" })).toBeVisible();
    await expect(lock.getByText("This server can't list objects near a spot")).toBeVisible();
    await expect(lock.getByRole("group", { name: "World chests near" })).toHaveCount(0);
  });
});

test.describe("a phone (390 px), as a web host shows the pages", () => {
  test.use({ viewport: { width: 390, height: 844 } });

  test("a picker opens as a sheet: the window's width, to the window's foot; the page does not scroll sideways", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page);
    await page.goto(HARNESS("raids"));
    // the page's columns stack, nothing is wider than the window
    await expect(page.getByRole("button", { name: "Add group" })).toBeVisible(LOAD);
    const wide = await page.evaluate(() => Math.max(...[...document.querySelectorAll(".ka-page, .ka-page .k-card")].map((e) => e.getBoundingClientRect().right)));
    expect(wide).toBeLessThanOrEqual(390);
    await page.getByRole("button", { name: "Add group" }).click();
    const box = page.locator(".k-card", { hasText: "New group" }).getByRole("combobox", { name: "Creature" });
    await box.click();
    const list = page.getByRole("listbox", { name: "Creature" });
    await expect(list).toBeVisible(LOAD);
    await expect(list).toHaveClass(/sheet/);
    // (once it has slid in)
    await expect.poll(async () => { const b = (await list.boundingBox())!; return Math.round(b.y + b.height); }).toBe(844);
    const r = (await list.boundingBox())!;
    expect(Math.round(r.x)).toBe(0);
    expect(Math.round(r.width)).toBe(390);
    // the box it belongs to is still on the screen, above the sheet
    const b = (await box.boundingBox())!;
    expect(b.y).toBeGreaterThanOrEqual(0);
    expect(b.y + b.height).toBeLessThanOrEqual(r.y + 1);
    // more than the three rows it showed, and its close button closes it
    expect(await list.getByRole("option").count()).toBeGreaterThan(5);
    await list.getByRole("button", { name: "Close" }).click();
    await expect(list).toBeHidden();
    // Close is the phone's Escape: what was typed goes, even a whole name or an id (leaving the box would take those)
    for (const typed of ["Creature A", "Enemy_Test_A_Melee"]) {
      await box.click();
      await box.fill(typed);
      await expect(list.getByRole("option").first()).toBeVisible(LOAD);
      await list.getByRole("button", { name: "Close" }).click();
      await expect(list).toBeHidden();
      await expect(box).toHaveValue("");
    }
  });

  test("the map dialog shows the map, its side panel under it", async ({ page }) => {
    await kilnwardenHost(page);
    await kapServer(page);
    await page.goto(HARNESS("zones"));
    await page.getByRole("button", { name: "Pick on the map" }).click(LOAD);
    const dialog = page.getByRole("dialog", { name: /Pick a spot on the map/ });
    const map = dialog.locator(".ka-map-area");
    await expect(map).toBeVisible(LOAD);
    const m = (await map.boundingBox())!;
    const side = (await dialog.locator(".ka-map-side").boundingBox())!;
    expect(m.width, "the map has the dialog's width").toBeGreaterThan(300);
    expect(m.height, "the map has room").toBeGreaterThan(220);
    expect(side.y, "the side panel is under the map").toBeGreaterThanOrEqual(m.y + m.height - 1);
  });
});
