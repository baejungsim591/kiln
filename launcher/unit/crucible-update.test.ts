// The pack update screen without the game (owner 12-06; src/crucible/Update.tsx): the steps it shows as the task runs,
// and the one result line after Update (ready to play, waiting for the game to close, not loaded, or the game folder
// catching up at the next Play).   bun test unit/crucible-update.test.ts
import { expect, test } from "bun:test";
import type { Activation, CrucibleUpdateResult, PackPreview, PackUpdateOutcome } from "../src/api/commands";
import { fromFile } from "../src/crucible/Preview";
import { UPDATE_STEPS, resultLine, stepAt, stepsFor, stepWord, tookWords } from "../src/crucible/Update";

const updated = { instance: { version: "1.1.0" } } as unknown as CrucibleUpdateResult;
const outcome = (o: Partial<PackUpdateOutcome>): PackUpdateOutcome => ({ activated: [], notActivated: [], downloaded: 0, tookMs: 3200, ...o });

test("the steps: all five for a loaded profile, no game step when it is loaded nowhere, only the safe part while the game runs", () => {
  expect(stepsFor(false, true)).toEqual([...UPDATE_STEPS]);
  expect(stepsFor(false, false)).toEqual(["download", "check", "import", "apply"]);
  expect(stepsFor(true, true)).toEqual(["download", "check", "import"]);
  for (const s of UPDATE_STEPS) expect(stepWord(s)).not.toContain("crucible.update");
});

test("the step a task is at follows its stage; before the first stage (or an unknown one) the first step", () => {
  const steps = stepsFor(false, true);
  expect(stepAt(steps, undefined)).toBe(0);
  expect(stepAt(steps, null)).toBe(0);
  expect(stepAt(steps, "import")).toBe(2);
  expect(stepAt(steps, "game")).toBe(4);
  expect(stepAt(steps, "something-else")).toBe(0);
});

test("the result line: ready to play when written into the game", () => {
  const r = resultLine(outcome({ updated, activated: [{ gameId: "g1" } as unknown as Activation] }), "Ember run");
  expect(r.tone).toBe("ok");
  expect(r.title).toBe("Ember run is up to date (1.1.0)");
  expect(r.text).toBe("Ready: Play starts the game right away. Took 3 s.");
});

test("the result line: updated but not loaded anywhere, and the game folder catching up later", () => {
  expect(resultLine(outcome({ updated, tookMs: 400 }), "Ember run").text).toBe("Your profile is updated. Load it when you want to play it. Took under a second.");
  const later = resultLine(outcome({ updated, notActivated: ["g1: Close the game first."] }), "Ember run");
  expect(later.tone).toBe("warn");
  expect(later.text).toBe("Your profile is updated. The game folder catches up at the next Play (g1: Close the game first.). Took 3 s.");
});

test("the result line: while the game runs the update waits for the next Play", () => {
  const r = resultLine(outcome({ waiting: { game: "g1", version: "1.1.0", imported: [] } }), "Ember run");
  expect(r.tone).toBe("info");
  expect(r.title).toBe("Ember run 1.1.0 is downloaded");
  expect(r.text).toContain("finishes when you next press Play");
  expect(tookWords(999)).toBe("Took under a second.");
});

test("a .kilnpack of an installed pack offers Update to its version only when it is newer", () => {
  const file = (version: string, installed: string, installedVersion = false) => fromFile({ index: { id: "ember", name: "Ember run", version, mods: [], authors: [] },
    sha256: "", size: 1, missing: [], present: [], code: [], optional: {}, instance: "p1", installed, installedVersion } as unknown as PackPreview, "/p/ember.kilnpack", null);
  expect(file("1.1.0", "1.0.0").fileUpdate).toBe("1.0.0");
  expect(file("1.0.10", "1.0.9").fileUpdate).toBe("1.0.9");
  // an older file, or the installed version itself: no Update (Load it / Download missing mods as before)
  expect(file("0.9.0", "1.0.0").fileUpdate).toBeNull();
  expect(file("1.0.0", "1.0.0", true).fileUpdate).toBeNull();
});
