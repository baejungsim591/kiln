// A server's Mods page (owner 12-06, 0.2.0-dev.32.25): the server's mods beside the Library. A Library mod dragged onto
// the server goes on it; a server mod dragged onto the Library comes off into the launcher's backups, with Undo on the
// toast. Right-click on a row opens its menu (Remove, Show in files, Copy id...). Removing a mod that changes skill costs
// (free-airborne-architect's content/skills.json "costs") asks first and offers to keep it; adding a mod that changes
// characters when players join (Kindred Flame) says what it does and asks first; "Match a profile" shows both as warning
// rows that start unticked. The server's folder is on the head and on Overview. Browser mock (src/api/mock.ts
// server_mods_check / _add / _remove / _undo / _match; src/pages/servers/mockServers.ts MOCK_EFFECTS; the lab server runs).
//   bun x playwright test tests/server-mods-panes.spec.ts
import { expect, test, type Locator, type Page } from "@playwright/test";
import { mkdirSync } from "node:fs";

const SHOTS = process.env.SHOTS_DIR;
const shot = async (l: Locator | Page, name: string) => {
  if (!SHOTS) return;
  mkdirSync(SHOTS, { recursive: true });
  await l.screenshot({ path: `${SHOTS}/${name}.png` });
};

async function open(page: Page, route: string) {
  await page.goto(`/#${route}`);
  await page.locator(".k-splash").waitFor({ state: "detached" });
  await page.waitForFunction(() => !!(window as unknown as { __kilnMock?: unknown }).__kilnMock);
  if (await page.evaluate((r) => location.hash !== `#${r}`, route)) await page.evaluate((r) => { location.hash = `#${r}`; }, route);
}
/** To another page as the address bar does (the mock's state stays; tests seed it on a page that reads none of it). */
const go = (page: Page, route: string) => page.evaluate((r) => { location.hash = `#${r}`; }, route);

type Mock = {
  serverMods: { put: (rows: Record<string, unknown>[]) => void; list: () => { id: string }[] };
  addLibraryMod: (kind: string, m: Record<string, unknown>) => { kind: string; id: string; version: string; hash: string };
  profileMod: (profileId: string, ref: unknown) => void;
  openedPaths: () => string[];
};
const mock = <T,>(page: Page, f: (m: Mock) => T) => page.evaluate(`(${f.toString()})(window.__kilnMock)`) as Promise<T>;

/** free-airborne-architect on the lab server, as the Library put it there (its content/skills.json makes a skill free). */
const putArchitect = (page: Page) => mock(page, (m) => m.serverMods.put([{
  id: "free-airborne-architect", name: "Free Airborne Architect", version: "1.0.0", folder: "free-airborne-architect", enabled: true,
  source: { kind: "kiln", id: "free-airborne-architect", version: "1.0.0", hash: "kdh1:" + "f".repeat(64) }, clients: "none", state: "loaded", kind: "kiln",
}]));
/** Kindred Flame in the Library (a server-side Kiln mod that merges progression into each joining character). */
const addKindred = (page: Page) => mock(page, (m) => m.addLibraryMod("kiln", { id: "kiln-kindred-flame", name: "Kindred Flame", version: "1.0.0", side: "server", clients: "none" }));

const toastWith = (page: Page, text: string) => page.locator(".k-toast").filter({ has: page.locator(".k-toast-title", { hasText: text }) });
const serverTable = (page: Page) => page.getByRole("table", { name: "Server mods" });
const serverRow = (page: Page, id: string) => serverTable(page).getByRole("row").filter({ hasText: id });
const libRow = (page: Page, id: string) => page.getByTestId("library-pane").locator(`li[data-entry="${id}"]`);

/** A pointer drag from `from` (its middle) to `to` (its middle), past the 5 px a click may travel; `during` runs while
 *  the pointer is over `to` with the button held. */
async function dragTo(page: Page, from: Locator, to: Locator, during?: () => Promise<void>) {
  await from.scrollIntoViewIfNeeded();
  const a = (await from.boundingBox())!;
  await page.mouse.move(a.x + Math.min(30, a.width / 2), a.y + a.height / 2);
  await page.mouse.down();
  await page.mouse.move(a.x + Math.min(30, a.width / 2) + 12, a.y + a.height / 2 + 4, { steps: 3 });
  const b = (await to.boundingBox())!;
  await page.mouse.move(b.x + b.width / 2, b.y + b.height / 2, { steps: 10 });
  if (during) await during();
  await page.mouse.up();
}

test("the Library sits beside the server's mods: a drag in adds a mod, a drag out takes it off with an Undo", async ({ page }) => {
  await open(page, "/servers/lab/mods");
  const server = page.getByTestId("server-pane");
  const library = page.getByTestId("library-pane");
  await expect(server).toBeVisible();
  await expect(library.getByRole("list", { name: "Library mods" })).toBeVisible();
  // what each Library mod is to this server: one to add, one players only need
  await expect(libRow(page, "big-stacks")).toHaveAttribute("data-state", "add");
  await expect(libRow(page, "more-hotbars")).toHaveAttribute("data-state", "notNeeded");
  await expect(libRow(page, "more-hotbars")).toContainText("Not needed on a server");
  await expect(serverRow(page, "big-stacks")).toHaveCount(0);
  await shot(page, "server-mods-panes");

  // drag Big Stacks in: the chip follows the pointer, the server's pane says what a drop does
  await dragTo(page, libRow(page, "big-stacks").locator("b"), serverTable(page), async () => {
    await expect(page.locator(".k-mods-chip")).toHaveText("Big Stacks");
    await expect(page.getByTestId("pane-drop-server")).toContainText("Drop here to put it on Lab server");
    await shot(page, "server-mods-drag-in");
  });
  await expect(toastWith(page, "Added to Lab server: Big Stacks")).toBeVisible({ timeout: 8000 });
  await expect(serverRow(page, "big-stacks")).toHaveCount(1);
  await expect(libRow(page, "big-stacks")).toHaveAttribute("data-state", "same");

  // drag it back out: it comes off into the backups, the toast says so and has Undo
  await dragTo(page, serverRow(page, "big-stacks").locator("[data-drag-source]"), page.getByTestId("library-pane"), async () => {
    await expect(page.getByTestId("pane-drop-library")).toBeVisible();
  });
  const gone = toastWith(page, "Took big-stacks off Lab server");
  await expect(gone).toBeVisible({ timeout: 8000 });
  await expect(gone).toContainText("Settings and data stay on the server");
  await expect(serverRow(page, "big-stacks")).toHaveCount(0);
  await expect(libRow(page, "big-stacks")).toHaveAttribute("data-state", "add");
  await gone.getByRole("button", { name: "Undo" }).click();
  await expect(toastWith(page, "Put back: big-stacks")).toBeVisible({ timeout: 8000 });
  await expect(serverRow(page, "big-stacks")).toHaveCount(1);
});

test("right-click on a server mod opens its menu; Kiln.Admin can't be removed; Show in files opens the mod's path", async ({ page }) => {
  await open(page, "/servers/lab/mods");
  await serverRow(page, "isle-icons").getByText("isle-icons", { exact: true }).click({ button: "right" });
  const menu = page.getByRole("menu", { name: /More for/ });
  await expect(menu).toBeVisible();
  for (const item of ["Switch off", "Update to…", "Remove", "Show in files", "Copy path", "Copy id", "Open its settings", "Open its log"]) {
    await expect(menu.getByRole("menuitem", { name: item, exact: true })).toBeVisible();
  }
  if (SHOTS) await page.waitForTimeout(400);  // the menu fades in
  await shot(page, "server-mods-menu");
  await menu.getByRole("menuitem", { name: "Show in files", exact: true }).click();
  await expect.poll(() => mock(page, (m) => m.openedPaths())).toContain("kiln/mods/isle-icons");

  await serverRow(page, "kiln-admin").getByText("kiln-admin", { exact: true }).click({ button: "right" });
  const admin = page.getByRole("menu", { name: /More for/ });
  await expect(admin.getByRole("menuitem", { name: "Remove", exact: true })).toBeDisabled();
  await expect(admin.getByRole("menuitem", { name: "Switch off", exact: true })).toBeDisabled();
  await page.keyboard.press("Escape");

  // a Library row's own menu: Add to the server, Show in Library
  await libRow(page, "big-stacks").locator("b").click({ button: "right" });
  const lib = page.getByRole("menu", { name: "More for Big Stacks" });
  await expect(lib.getByRole("menuitem", { name: "Add to Lab server" })).toBeEnabled();
  await expect(lib.getByRole("menuitem", { name: "Show in Library" })).toBeVisible();
});

test("removing a mod that changes skill costs warns first and offers to keep it", async ({ page }) => {
  await open(page, "/about");
  await putArchitect(page);
  await go(page, "/servers/lab/mods");
  const row = serverRow(page, "free-airborne-architect");
  await expect(row.locator('[data-effect="skill-costs"]')).toBeVisible();

  // Remove from the menu: the ask names the mod and what the game does to talent trees; Keep the mod is the safe answer
  await row.getByText("free-airborne-architect", { exact: true }).click({ button: "right" });
  await page.getByRole("menu", { name: "More for Free Airborne Architect" }).getByRole("menuitem", { name: "Remove", exact: true }).click();
  const ask = page.getByRole("dialog", { name: "Remove from Lab server?" });
  await expect(ask).toBeVisible();
  await expect(ask.getByTestId("mods-ask")).toContainText("Free Airborne Architect changes skill costs");
  await expect(ask.getByTestId("mods-ask")).toContainText("Players whose talent trees rely on this mod's cheaper skills will have their whole tree reset by the game when they next join.");
  await expect(ask.getByTestId("ask-keep")).toHaveText("Keep the mod");
  await expect(ask.getByTestId("ask-yes")).toHaveText("Remove anyway");
  await shot(ask, "server-mods-skill-costs");
  await ask.getByTestId("ask-keep").click();
  await expect(ask).toBeHidden();
  await expect(row).toHaveCount(1);
  expect(await mock(page, (m) => m.serverMods.list().map((x) => x.id))).toContain("free-airborne-architect");

  // dragged out with another mod: keep it and remove the rest
  await row.getByRole("checkbox").check();
  await serverRow(page, "isle-icons").getByRole("checkbox").check();
  await dragTo(page, row.locator("[data-drag-source]"), page.getByTestId("library-pane"));
  await expect(ask).toBeVisible();
  await expect(ask.getByTestId("ask-keep")).toHaveText("Keep Free Airborne Architect, remove the rest");
  await ask.getByTestId("ask-keep").click();
  await expect(toastWith(page, "Took isle-icons off Lab server")).toBeVisible({ timeout: 8000 });
  await expect(serverRow(page, "isle-icons")).toHaveCount(0);
  await expect(row).toHaveCount(1);

  // Remove anyway: it goes, with an Undo
  await row.getByText("free-airborne-architect", { exact: true }).click({ button: "right" });
  await page.getByRole("menu", { name: "More for Free Airborne Architect" }).getByRole("menuitem", { name: "Remove", exact: true }).click();
  await ask.getByTestId("ask-yes").click();
  const gone = toastWith(page, "Took Free Airborne Architect off Lab server");
  await expect(gone).toBeVisible({ timeout: 8000 });
  await expect(row).toHaveCount(0);
  await gone.getByRole("button", { name: "Undo" }).click();
  await expect(row).toHaveCount(1, { timeout: 8000 });
});

test("switching off a mod that changes skill costs asks first, even when the page's list did not know it yet", async ({ page }) => {
  await open(page, "/about");
  // the list read before the mod's files said so (no effects on the row): the backend asks on the files (dev.32.25 review)
  await mock(page, (m) => m.serverMods.put([{
    id: "free-airborne-architect", name: "Free Airborne Architect", version: "1.0.0", folder: "free-airborne-architect", enabled: true,
    source: { kind: "kiln", id: "free-airborne-architect", version: "1.0.0", hash: "kdh1:" + "f".repeat(64) }, clients: "none", state: "loaded", kind: "kiln", effects: {},
  }]));
  await go(page, "/servers/lab/mods");
  const row = serverRow(page, "free-airborne-architect");
  await expect(row).toHaveCount(1);
  await expect(row.locator('[data-effect="skill-costs"]')).toHaveCount(0);
  const off = async () => {
    await row.getByText("free-airborne-architect", { exact: true }).click({ button: "right" });
    await page.getByRole("menu", { name: "More for Free Airborne Architect" }).getByRole("menuitem", { name: "Switch off", exact: true }).click();
  };
  await off();
  const ask = page.getByRole("dialog", { name: "Switch off for Lab server?" });
  await expect(ask).toBeVisible({ timeout: 8000 });
  await expect(ask.getByTestId("mods-ask")).toContainText("Free Airborne Architect changes skill costs");
  await expect(ask.getByTestId("ask-keep")).toHaveText("Keep it on");
  await ask.getByTestId("ask-keep").click();
  await expect(ask).toBeHidden();
  const enabled = () => mock(page, (m) => (m.serverMods.list() as unknown as { id: string; enabled: boolean }[]).find((x) => x.id === "free-airborne-architect")?.enabled);
  expect(await enabled()).toBe(true);
  // the yes switches it off
  await off();
  await ask.getByTestId("ask-yes").click();
  await expect(toastWith(page, "Put out: Free Airborne Architect")).toBeVisible({ timeout: 8000 });
  expect(await enabled()).toBe(false);
});

test("Match a profile asks before it stops the running server for a mod that needs it stopped", async ({ page }) => {
  await open(page, "/servers/lab/mods");
  await page.getByTestId("match-profile").click();
  await page.getByRole("dialog", { name: "Match a profile on Lab server" }).locator('[data-profile="vanilla-plus"]').click();
  const preview = page.getByTestId("match-preview");
  await expect(preview).toBeVisible({ timeout: 8000 });
  const match = page.getByRole("dialog", { name: "Match Vanilla plus on Lab server" });
  // FPS Unlock (a native mod) stays ticked: taking it off needs the server stopped, which disconnects its players
  await expect(preview.locator('li[data-match="remove:fps-unlock"]').getByRole("switch")).toBeChecked();
  await match.getByTestId("match-apply").click();
  const stop = page.getByRole("dialog", { name: "Stop the server first" });
  await expect(stop).toBeVisible({ timeout: 8000 });
  await expect(stop).toContainText("players on it are disconnected until it is back");
  await expect(stop.getByRole("button", { name: "Stop, apply, start again" })).toBeVisible();
  await stop.getByRole("button", { name: "Cancel" }).click();
  await expect(stop).toBeHidden();
  // nothing changed: the server runs, its mods are as they were, the preview is still open
  await expect(match).toBeVisible();
  const ids = await mock(page, (m) => m.serverMods.list().map((x) => x.id));
  expect(ids).toContain("fps-unlock");
  expect(ids).toContain("isle-icons");
  await expect(page.getByText("Running", { exact: true }).first()).toBeVisible();
});

test("adding a mod that changes characters when players join says what it does and asks first", async ({ page }) => {
  await open(page, "/about");
  await addKindred(page);
  await go(page, "/servers/lab/mods");
  const lib = libRow(page, "kiln-kindred-flame");
  await expect(lib).toHaveAttribute("data-state", "add");

  await lib.getByRole("button", { name: "Add Kindred Flame to Lab server" }).click();
  const ask = page.getByRole("dialog", { name: "Add to Lab server?" });
  await expect(ask.getByTestId("mods-ask")).toContainText("Kindred Flame changes characters when players join");
  await expect(ask.getByTestId("mods-ask")).toContainText("It merges the world's shared progression into every character that joins");
  await shot(ask, "server-mods-changes-characters");
  await ask.getByRole("button", { name: "Cancel" }).click();
  await expect(ask).toBeHidden();
  await expect(serverRow(page, "kiln-kindred-flame")).toHaveCount(0);

  // the drag asks the same; yes puts it on
  await dragTo(page, lib.locator("b"), serverTable(page));
  await expect(ask).toBeVisible();
  await ask.getByTestId("ask-yes").click();
  await expect(toastWith(page, "Added to Lab server: Kindred Flame")).toBeVisible({ timeout: 8000 });
  await expect(serverRow(page, "kiln-kindred-flame").locator('[data-effect="characters"]')).toBeVisible();
});

test("Match a profile shows what goes on and comes off, with the skill-cost and character warnings as unticked rows", async ({ page }) => {
  await open(page, "/about");
  const ref = await addKindred(page);
  await page.evaluate((r) => (window as unknown as { __kilnMock: Mock }).__kilnMock.profileMod("vanilla-plus", r), ref);
  await putArchitect(page);
  await go(page, "/servers/lab/mods");

  await page.getByTestId("match-profile").click();
  const dialog = page.getByRole("dialog", { name: "Match a profile on Lab server" });
  await expect(dialog.getByRole("list", { name: "Profiles" })).toBeVisible();
  await dialog.locator('[data-profile="vanilla-plus"]').click();
  const preview = page.getByTestId("match-preview");
  await expect(preview).toBeVisible({ timeout: 8000 });
  const match = page.getByRole("dialog", { name: "Match Vanilla plus on Lab server" });

  // goes on: Weather Plus (ticked), Kindred Flame (unticked, with what it does to characters)
  const weather = preview.locator('li[data-match="add:weather-plus"]');
  const kindred = preview.locator('li[data-match="add:kiln-kindred-flame"]');
  await expect(weather).toHaveAttribute("data-default", "on");
  await expect(weather.getByRole("switch")).toBeChecked();
  await expect(kindred).toHaveAttribute("data-default", "off");
  await expect(kindred.getByRole("switch")).not.toBeChecked();
  await expect(kindred.locator('[data-warn="characters"]')).toContainText("Kindred Flame changes characters when players join");
  await expect(kindred.locator('[data-warn="characters"]')).toContainText("It merges the world's shared progression");
  // comes off: Isle Icons (ticked), Free Airborne Architect (unticked, with the talent-tree warning); never Kiln.Admin
  const isle = preview.locator('li[data-match="remove:isle-icons"]');
  const architect = preview.locator('li[data-match="remove:free-airborne-architect"]');
  await expect(isle.getByRole("switch")).toBeChecked();
  await expect(architect).toHaveAttribute("data-default", "off");
  await expect(architect.getByRole("switch")).not.toBeChecked();
  await expect(architect.locator('[data-warn="skill-costs"]')).toContainText("Players whose talent trees rely on this mod's cheaper skills will have their whole tree reset by the game when they next join.");
  await expect(preview.locator('li[data-match="remove:kiln-admin"]')).toHaveCount(0);
  await shot(match, "server-mods-match");

  // only Weather Plus and Isle Icons: untick the native mod (it would need a stop), apply
  const fps = preview.locator('li[data-match="remove:fps-unlock"]');
  await fps.getByRole("switch").uncheck({ force: true });  // the track covers the input
  await expect(match.getByTestId("match-apply")).toHaveText("Apply 2 changes");
  await match.getByTestId("match-apply").click();
  await expect(match).toBeHidden({ timeout: 8000 });
  await expect(toastWith(page, "Added to Lab server: Weather Plus")).toBeVisible({ timeout: 8000 });
  const ids = await mock(page, (m) => m.serverMods.list().map((x) => x.id));
  expect(ids).toContain("weather-plus");
  expect(ids).toContain("free-airborne-architect");
  expect(ids).not.toContain("kiln-kindred-flame");
  expect(ids).not.toContain("isle-icons");
});

test("the server's folder is on its head and its Overview, with Open folder and Copy path", async ({ page }) => {
  await open(page, "/servers/lab/mods");
  const folder = page.getByTestId("server-folder").first();
  await expect(folder).toBeVisible();
  await expect(folder.getByRole("button", { name: "Copy path" })).toBeVisible();
  await folder.getByRole("button", { name: "Open folder" }).click();
  await expect.poll(() => mock(page, (m) => m.openedPaths())).toContain("/home/player/srv/enshrouded/lab");
  await go(page, "/servers/lab");
  await expect(page.locator(".k-sov-folder").getByTestId("server-folder")).toContainText("Server folder");
  await shot(page.locator(".k-sov-folder"), "server-folder-overview");
});

test("a rented server asks the same before a mod that changes skill costs comes off, then plans the removal", async ({ page }) => {
  await open(page, "/servers");
  await page.getByTestId("rented-open").click();
  const d = page.getByRole("dialog", { name: "Link a rented server" });
  await d.getByTestId("rented-name").fill("GTX Ember");
  await d.getByTestId("rented-protocol").selectOption("sftp");
  await d.getByTestId("rented-host").fill("203.0.113.7");
  await d.getByTestId("rented-user").fill("u123");
  await d.getByTestId("rented-password").fill("hunter2");
  await d.getByTestId("rented-link").click();
  await d.getByTestId("rented-trust").click();
  await d.getByTestId("rented-link").click();
  await expect(page.getByTestId("rented-server")).toBeVisible();
  const id = await page.evaluate(() => decodeURIComponent(location.hash.replace(/^#\/servers\//, "").split(/[/?]/)[0]));
  await page.evaluate((sid) => (window as unknown as { __kilnMock: { rentedMod: (s: string, r: unknown) => void } }).__kilnMock.rentedMod(sid, {
    id: "free-airborne-architect", version: "1.0.0", folder: "free-airborne-architect", enabled: true, clients: null, state: null, kind: "kiln",
    source: { kind: "kiln", id: "free-airborne-architect", version: "1.0.0", hash: "kdh1:" + "f".repeat(64) },
  }), id);
  // the page reads the server again when it opens
  await go(page, "/servers");
  await go(page, `/servers/${encodeURIComponent(id)}`);
  const row = page.locator("li[data-folder=free-airborne-architect]");
  await expect(row.locator('[data-effect="skill-costs"]')).toBeVisible({ timeout: 8000 });

  const remove = async () => {
    await row.getByRole("button", { name: "More for free-airborne-architect" }).click();
    await page.getByRole("menu", { name: "More for free-airborne-architect" }).getByRole("menuitem", { name: "Remove", exact: true }).click();
  };
  await remove();
  const ask = page.getByRole("dialog", { name: "Remove from GTX Ember?" });
  await expect(ask.getByTestId("mods-ask")).toContainText("Players whose talent trees rely on this mod's cheaper skills will have their whole tree reset by the game when they next join.");
  await ask.getByTestId("ask-keep").click();
  await expect(ask).toBeHidden();
  await expect(page.getByTestId("rented-plan").locator("li[data-op=remove]")).toHaveCount(0);

  await remove();
  await ask.getByTestId("ask-yes").click();
  const plan = page.getByTestId("rented-plan");
  await expect(plan.locator("li[data-op=remove]")).toContainText("kiln/mods/free-airborne-architect");
  await page.getByTestId("rented-write").click();
  await expect(row).toHaveCount(0, { timeout: 8000 });
});
