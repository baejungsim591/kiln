// The Admin > Spawn page's Level, Health and Damage (AlphaNovaLight's ask: Raids had them, Spawn did not): the same
// steppers and checks as Raids' lines and Summon now, empty for the game's own value, sent with the `spawn` op only when
// set. The web harness (src/admin/harness) over a fake KAP socket, whose world is the launcher's mock (its `spawn` op takes
// and checks the three as Kiln.Admin does). A host's Browse filling them: admin-host-seams.spec.ts.
import { expect, test, type Page } from "@playwright/test";
import { kapServer, type Frame } from "./fixtures/kapServer";

const HARNESS = (hash: string) => `/src/admin/harness/index.html?kap=ws://kap.test/kap#/servers/lab/admin/${hash}`;
const LOAD = { timeout: 30_000 };
const spawnArgs = (frames: Frame[]) => frames.filter((f) => f.t === "req" && f.op === "spawn").map((f) => f.args as Record<string, unknown>);
const field = (page: Page, name: "Level" | "Health" | "Damage") => page.getByRole("textbox", { name, exact: true });

async function pickCreatureA(page: Page) {
  const box = page.getByRole("combobox", { name: "Creature" });
  await expect(box).toBeVisible(LOAD);
  await box.fill("creature a");
  await expect(page.getByRole("listbox").getByRole("option", { name: /Creature A/ })).toBeVisible(LOAD);
  await box.press("ArrowDown");
  await box.press("Enter");
  await expect(box).toHaveValue("Creature A");
}

test.describe("Admin > Spawn: level, health and damage", () => {
  test("the three are on the form, empty (the game's own), and nothing is sent when they are", async ({ page }) => {
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    await pickCreatureA(page);
    for (const name of ["Level", "Health", "Damage"] as const) {
      await expect(field(page, name)).toHaveValue("");
      await expect(field(page, name)).toHaveAttribute("placeholder", "game");
    }
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect(page.getByText("Spawned 1 × Creature A")).toBeVisible(LOAD);
    const [args] = spawnArgs(kap.frames);
    expect(args).toMatchObject({ count: 1 });
    expect(Object.keys(args)).toEqual(expect.not.arrayContaining(["level", "health", "damage"]));
    // an answer that carries them empty is a server that knows them: no warning
    await expect(page.getByText(/too old to set a level/)).toHaveCount(0);
  });

  test("typed values go out with the spawn: a whole level, health and damage as factors", async ({ page }) => {
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    await pickCreatureA(page);
    await field(page, "Level").fill("25");
    await field(page, "Level").blur();
    await field(page, "Health").fill("2.5");
    await field(page, "Health").blur();
    await field(page, "Damage").fill("0.5");
    await field(page, "Damage").blur();
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect.poll(() => spawnArgs(kap.frames)).toEqual([expect.objectContaining({ count: 1, level: 25, health: 2.5, damage: 0.5 })]);
    await expect(page.getByText("Spawned 1 × Creature A")).toBeVisible(LOAD);
  });

  test("a level alone: only the level goes; and the seen types' Spawn button uses the form's too", async ({ page }) => {
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    await pickCreatureA(page);
    await field(page, "Level").fill("40");
    await field(page, "Level").blur();
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect.poll(() => spawnArgs(kap.frames)).toHaveLength(1);
    const [args] = spawnArgs(kap.frames);
    expect(args).toMatchObject({ level: 40 });
    expect(Object.keys(args)).toEqual(expect.not.arrayContaining(["health", "damage"]));
    // the form's strength is the form's: a row of the seen types spawns one with it too
    const seen = page.getByRole("table", { name: "Seen enemy types" });
    await expect(seen.getByRole("button", { name: "Spawn 1" }).first()).toBeVisible(LOAD);
    await seen.getByRole("button", { name: "Spawn 1" }).first().click();
    await expect.poll(() => spawnArgs(kap.frames)).toHaveLength(2);
    expect(spawnArgs(kap.frames)[1]).toMatchObject({ count: 1, level: 40 });
  });

  test("a value that means nothing (a host's Browse can put one in) is refused in the page, and nothing is sent", async ({ page }) => {
    await page.addInitScript(() => {
      (window as unknown as { __kilnHarnessHost: unknown }).__kilnHarnessHost = {
        kind: "kilnwarden",
        creatureBrowse: async () => ({ template: "Enemy_Test_B_Ranged", guid: "4aee896f-4c86-44b9-ac74-d2b081bb8930", level: 0, health: 3 }),
      };
    });
    const kap = await kapServer(page);
    await page.goto(HARNESS("spawn"));
    await page.getByRole("button", { name: "Browse", exact: true }).click(LOAD);
    await expect(field(page, "Health")).toHaveValue("3", LOAD);
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect(page.getByText("Level: 1 or more")).toBeVisible(LOAD);
    expect(spawnArgs(kap.frames)).toEqual([]);
  });

  test("a server whose Kiln is too old to take them says so, as the creatures came without", async ({ page }) => {
    // Kiln.Admin from before the fields ignores them and answers {spawned, failed, reason} only
    await kapServer(page, (world) => {
      (world as unknown as { op_spawn: (req: Record<string, unknown>) => unknown }).op_spawn = () => ({ spawned: 1, failed: 0, reason: null });
    });
    await page.goto(HARNESS("spawn"));
    await pickCreatureA(page);
    await field(page, "Health").fill("3");
    await field(page, "Health").blur();
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect(page.getByText("Spawned 1 × Creature A")).toBeVisible(LOAD);
    await expect(page.getByText(/too old to set a level, health or damage/)).toBeVisible(LOAD);
  });

  test("health and damage 1 (the game's own) on a server too old for them: no warning, nothing was lost", async ({ page }) => {
    await kapServer(page, (world) => {
      (world as unknown as { op_spawn: (req: Record<string, unknown>) => unknown }).op_spawn = () => ({ spawned: 1, failed: 0, reason: null });
    });
    await page.goto(HARNESS("spawn"));
    await pickCreatureA(page);
    await field(page, "Health").fill("1");
    await field(page, "Health").blur();
    await field(page, "Damage").fill("1");
    await field(page, "Damage").blur();
    await page.getByRole("button", { name: "Spawn", exact: true }).click();
    await expect(page.getByText("Spawned 1 × Creature A")).toBeVisible(LOAD);
    await expect(page.getByText(/too old to set a level, health or damage/)).toHaveCount(0);
  });
});
