// Every link to Discord the launcher opens goes through the one command (app_open_discord: the Discord app when this PC
// has it, else the browser). "Send to Kiln support"'s Join (the invite) and the Community page's Join opened the browser
// through app_open_url, so a player with the Discord app never reached it (a player's report 2026-12-07, Windows).
import { expect, test } from "bun:test";
import { readdirSync, readFileSync, statSync } from "node:fs";
import { join } from "node:path";
import * as api from "../src/api/commands";
import { INVITE, openInDiscord } from "../src/community/state";

const SRC = join(import.meta.dir, "../src");
const sources = (dir: string): string[] => readdirSync(dir).flatMap((n) => {
  const p = join(dir, n);
  return statSync(p).isDirectory() ? (n === "i18n" ? [] : sources(p)) : /\.tsx?$/.test(n) && !/^mock/.test(n) ? [p] : [];
});

test("no call hands a Discord link to the plain browser opener", () => {
  // the opener's own names here: appOpenUrl, and the local `open(...)` / `openUrl(...)` wrappers around it
  const bypass = /\b(?:appOpenUrl|openUrl|open)\(\s*(?:INVITE\b|["'`]https:\/\/discord\.)/;
  const found = sources(SRC).flatMap((f) => readFileSync(f, "utf8").split("\n").flatMap((line, i) => bypass.test(line) ? [`${f.slice(SRC.length + 1)}:${i + 1}`] : []));
  expect(found).toEqual([]);
});

test("the invite opens in the Discord app when this PC has it, else as the web link", async () => {
  const had = (globalThis as { location?: unknown }).location;
  try {
    expect(await api.appOpenDiscord(INVITE)).toBe("web");
    (globalThis as { location?: unknown }).location = { search: "?mock=1&discordapp=1" };
    expect(await api.appOpenDiscord(INVITE)).toBe("app");
    expect(await api.appOpenDiscord("https://discord.com/invite/kiln-mods")).toBe("app");
    expect(await api.appOpenDiscord("https://discord.com/events/1/2")).toBe("web");
    // the button's own helper, as the Join buttons call it
    openInDiscord(INVITE, INVITE);
  } finally {
    (globalThis as { location?: unknown }).location = had;
  }
});
