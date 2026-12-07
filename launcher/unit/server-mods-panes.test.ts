// The server Mods page's two panes (owner 12-06, 0.2.0-dev.32.25; src/pages/servers/serverModsModel.ts): what the
// Library pane says of each entry against the server's mods, where a server mod is, what the backend's consent_required
// asks, and what "Match a profile" starts ticked (a mod that changes skill costs never comes off, and a mod that changes
// characters when players join never goes on, until the player ticks it).
import { expect, test } from "bun:test";
import type { LibraryEntry, LibraryVersion, MatchPlan, MatchRemoval, ServerAddItem, ServerMod } from "../src/api/commands";

const store = new Map<string, string>();
(globalThis as { localStorage?: unknown }).localStorage ??= {
  getItem: (k: string) => store.get(k) ?? null,
  setItem: (k: string, v: string) => void store.set(k, v),
  removeItem: (k: string) => void store.delete(k),
};
const P = await import("../src/pages/servers/serverModsModel");

const ver = (version: string, side: LibraryVersion["side"] = "both", extra: Partial<LibraryVersion> = {}): LibraryVersion => ({
  version, hash: `kdh1:${version}`, folder: version, imported: "2026-12-06T00:00:00Z", side, clients: null, size: 1, source: null, manifestId: null, manifest: null, ...extra,
});
const entry = (id: string, name: string, versions: LibraryVersion[], kind: LibraryEntry["kind"] = "kiln"): LibraryEntry => ({ kind, id, name, versions });
const mod = (id: string, extra: Partial<ServerMod> = {}): ServerMod => ({
  id, version: "1.0.0", folder: id, enabled: true, source: { kind: "kiln", id, version: "1.0.0", hash: "kdh1:1.0.0" }, clients: null, state: null, kind: "kiln", ...extra,
});
const item = (id: string, extra: Partial<ServerAddItem> = {}): ServerAddItem => ({
  entry: { kind: "kiln", id, version: "1.0.0", hash: "kdh1:1.0.0" }, name: id, action: "new", to: `kiln/mods/${id}`, side: "server", clients: null, ...extra,
});
const removal = (id: string, extra: Partial<MatchRemoval> = {}): MatchRemoval => ({ kind: "kiln", folder: id, id, byHand: false, serverOnly: false, offInProfile: false, ...extra });

test("each Library entry says what it is to the server: to add, there, there at another version, or not needed", () => {
  const lib = [
    entry("weather", "Weather", [ver("2.0.0"), ver("1.0.0")]),
    entry("stacks", "Big Stacks", [ver("1.0.0", "server")]),
    entry("hotbars", "Hotbars", [ver("1.0.0", "client")]),
    entry("lamp", "Lamp", [ver("1.0.0")], "native"),
    entry("plug", "Plug", [ver("1.0.0")], "plugin"),
    entry("emfmod", "EMF mod", [ver("1.0.0")], "emf"),
    entry("ml", "Loader pkg", [ver("1.0.0")], "dllmod"),
  ];
  const server = [mod("weather"), mod("stacks"), mod("lamp", { kind: "native", source: null, version: "0.9.0" })];
  const rows = P.libraryRows(lib, server);
  const state = Object.fromEntries(rows.map((r) => [r.entry.id, r.state]));
  // Weather 1.0.0 is there, the Library's newest is 2.0.0; Big Stacks is there; the native Lamp at another version
  expect(state).toEqual({ weather: "other", stacks: "same", lamp: "other", hotbars: "notNeeded", ml: "notNeeded" });
  // a plugin and an EMF mod are no server's (the backend says why when one is dropped): not in the pane
  expect(rows.map((r) => r.entry.id)).not.toContain("plug");
  // the ones a server never needs go last
  expect(rows.slice(-2).map((r) => r.state)).toEqual(["notNeeded", "notNeeded"]);
  // the search matches the name or the id
  expect(P.libraryRows(lib, server, "big").map((r) => r.entry.id)).toEqual(["stacks"]);
  expect(P.libraryRows(lib, server, "LAMP").map((r) => r.entry.id)).toEqual(["lamp"]);
});

test("where a server mod is: the backend's path, else from its kind and folder; joined as the server folder writes paths", () => {
  expect(P.modPath(mod("a", { path: "kiln/mods/a.kiln" }))).toBe("kiln/mods/a.kiln");
  expect(P.modPath(mod("a"))).toBe("kiln/mods/a");
  expect(P.modPath(mod("a", { folder: "a.kiln", enabled: false }))).toBe("kiln/disabled/kiln/a.kiln");
  expect(P.modPath(mod("lamp", { kind: "native" }))).toBe("kiln/native/lamp");
  expect(P.modPath(mod("chests", { kind: "shroudforge", folder: "ShroudForge/mods/chests" }))).toBe("ShroudForge/mods/chests");
  expect(P.joinPath("C:\\Servers\\Lab\\", "kiln/mods/a")).toBe("C:\\Servers\\Lab\\kiln\\mods\\a");
  expect(P.joinPath("/srv/lab/", "kiln/mods/a")).toBe("/srv/lab/kiln/mods/a");
  expect(P.isPackage("a.KILN")).toBe(true);
  expect(P.isAdmin(mod("kiln-admin"))).toBe(true);
  expect(P.isAdmin(mod("x", { folder: "kiln-admin.kiln" }))).toBe(true);
  expect(P.isAdmin(mod("kiln-admin", { kind: "native" }))).toBe(false);
});

test("a folder and a .kiln of one id: the package is the one Kiln does not load, beside the folder that wins", () => {
  const folder = mod("isle");
  const pkg = mod("isle", { folder: "isle.kiln", folderConflict: true });
  expect(P.packageConflicts([folder, pkg, mod("other")])).toEqual([{ pkg, folder }]);
  expect(P.packageConflicts([folder])).toEqual([]);
});

test("the backend's consent_required detail is the ask; other errors are not", () => {
  const e = { code: "consent_required", message: "Confirm first.", detail: {
    byHand: ["by-hand"], skillCosts: [{ id: "faa", name: "Free Airborne Architect", where: ["content/skills.json"] }],
  } };
  expect(P.askOf(e)).toEqual({ byHand: ["by-hand"], skillCosts: [{ id: "faa", name: "Free Airborne Architect", where: ["content/skills.json"] }], changesCharacters: [] });
  expect(P.askOf({ code: "consent_required", detail: { required: ["x"] } })).toBeNull();
  expect(P.askOf({ code: "game_running", detail: { byHand: ["x"] } })).toBeNull();
  expect(P.askOf(new Error("x"))).toBeNull();
  expect(P.askEmpty(P.askOf(e))).toBe(false);
  expect(P.askEmpty({ byHand: [], skillCosts: [], changesCharacters: [] })).toBe(true);
});

test("a removal asks for the mods that change skill costs and the ones put there by hand; an add for the ones that change characters", () => {
  const faa = mod("free-airborne-architect", { name: "Free Airborne Architect", effects: { skillCosts: ["content/skills.json"] } });
  const hand = mod("by-hand", { source: null });
  expect(P.removalAsk([faa, hand, mod("plain")])).toEqual({
    byHand: ["by-hand"], skillCosts: [{ id: "free-airborne-architect", name: "Free Airborne Architect", where: ["content/skills.json"] }], changesCharacters: [],
  });
  expect(P.askEmpty(P.removalAsk([mod("plain")]))).toBe(true);
  const kf = item("kiln-kindred-flame", { name: "Kindred Flame", effects: { changesCharacters: "Merges progression." } });
  const same = item("kiln-kindred-flame", { action: "same", effects: { changesCharacters: "Merges progression." } });
  expect(P.addAsk([kf, item("plain"), item("old", { action: "update", byHand: true })])).toEqual({
    byHand: ["old"], skillCosts: [], changesCharacters: [{ id: "kiln-kindred-flame", name: "Kindred Flame", what: "Merges progression." }],
  });
  // one that is there already changes nothing: no ask
  expect(P.askEmpty(P.addAsk([same]))).toBe(true);
});

// 0.2.0-dev.32.26: a mod's manifest says itself that it changes characters or the world when players join
// ("joinEffects"); the asks show its own words in the language shown, and say the world when it is only the world.
test("a mod's own words for what it does when players join come in the language shown, else in English", async () => {
  const { registerLocale, setLanguage, t } = await import("../src/i18n");
  const english = "Sings a ward onto every joining character.";
  const own = { de: "Singt jedem Charakter einen Schutz zu.", "pt-BR": "Canta uma proteção." };
  // the tags the manifest wrote are compared as the launcher compares them: "pt-BR" is pt-br, "de" answers de-AT too
  expect(P.joinText(english, own, "en")).toBe(english);
  expect(P.joinText(english, own, "de")).toBe(own.de);
  expect(P.joinText(english, own, "de-AT")).toBe(own.de);
  expect(P.joinText(english, own, "pt-br")).toBe(own["pt-BR"]);
  expect(P.joinText(english, own, "fr")).toBe(english);
  expect(P.joinText(english, own, "pt-PT")).toBe(english);
  expect(P.joinText(english, null, "de")).toBe(english);
  expect(P.joinText(english, undefined)).toBe(english);
  // by default the language the launcher shows
  registerLocale("de", {});
  try {
    setLanguage("de");
    expect(P.joinText(english, own)).toBe(own.de);
    setLanguage("en");
    expect(P.joinText(english, own)).toBe(english);
  } finally {
    setLanguage("en");
  }
  // the heading and the line under it say the world for a mod that is only that, characters otherwise
  expect(P.joinTitle(t, "Tide Clock", true)).toBe("Tide Clock changes the world when players join");
  expect(P.joinTitle(t, "Ward Song", false)).toBe("Ward Song changes characters when players join");
  expect(P.joinTitle(t, "Ward Song")).toBe("Ward Song changes characters when players join");
  expect(P.joinHint(t, true)).toContain("to the world");
  expect(P.joinHint(t)).toContain("player's character");
});

test("the asks carry a mod's own words, its other languages and whether it is only the world", () => {
  const fx = { changesCharacters: "Sings a ward.", changesCharactersIn: { de: "Singt einen Schutz." } };
  const ward = item("ward-song", { name: "Ward Song", effects: fx });
  const tide = item("tide-clock", { name: "Tide Clock", effects: { changesCharacters: "Sets the tide.", changesWorldOnly: true } });
  expect(P.addAsk([ward, tide, item("plain")]).changesCharacters).toEqual([
    { id: "ward-song", name: "Ward Song", what: "Sings a ward.", whatIn: { de: "Singt einen Schutz." } },
    { id: "tide-clock", name: "Tide Clock", what: "Sets the tide.", world: true },
  ]);
  // consent_required's detail (kiln_manage::server::effects::ModEffects::ask_item) comes through as it is
  const detail = { byHand: [], skillCosts: [], changesCharacters: [{ id: "tide-clock", name: "Tide Clock", what: "Sets the tide.", whatIn: { de: "Stellt die Gezeiten." }, world: true }] };
  expect(P.askOf({ code: "consent_required", detail })?.changesCharacters).toEqual(detail.changesCharacters);
  // a mod in the Mods list switched on again asks in the same words
  expect(P.joinAsk("tide-clock", "Tide Clock", { changesCharacters: "Sets the tide.", changesWorldOnly: true })).toEqual({ id: "tide-clock", name: "Tide Clock", what: "Sets the tide.", world: true });
  // Match a profile leaves both off until ticked
  expect(P.addDefault(ward) || P.addDefault(tide)).toBe(false);
});

test("Match a profile: the mods that change skill costs stay and the ones that change characters stay off until ticked", () => {
  const kf = item("kiln-kindred-flame", { name: "Kindred Flame", effects: { changesCharacters: "Merges progression." } });
  const weather = item("weather");
  const faa = removal("free-airborne-architect", { effects: { skillCosts: ["content/skills.json"] } });
  const warden = removal("kilnwarden", { serverOnly: true });
  const isle = removal("isle-icons");
  const plan: MatchPlan = { profileId: "p", profile: "P", add: [kf, weather], same: [], remove: [faa, warden, isle], notNeeded: [], refused: [], running: false };
  const ticked = P.matchDefaults(plan);
  expect([...ticked].sort()).toEqual(["add:kiln:weather", "remove:kiln:isle-icons"]);
  expect(P.matchChoice(plan, ticked)).toEqual({ add: [weather.entry], addItems: [weather], remove: [{ kind: "kiln", folder: "isle-icons" }], removals: [isle] });
  // the player ticks them: they go
  const all = new Set([...ticked, P.addKey(kf), P.removalKey(faa)]);
  const c = P.matchChoice(plan, all);
  expect(c.add.map((r) => r.id)).toEqual(["kiln-kindred-flame", "weather"]);
  expect(c.remove.map((r) => r.folder)).toEqual(["free-airborne-architect", "isle-icons"]);
});

test("Update to… offers the Library's versions with the server's own marked", () => {
  const e = entry("weather", "Weather", [ver("2.0.0"), ver("1.0.0")]);
  expect(P.updateChoices(e, mod("weather")).map((c) => [c.version.version, c.current])).toEqual([["2.0.0", false], ["1.0.0", true]]);
  // a copy put there by hand: its version
  expect(P.updateChoices(e, mod("weather", { source: null, version: "2.0.0" })).map((c) => c.current)).toEqual([true, false]);
  expect(P.updateChoices(null, mod("weather"))).toEqual([]);
});
