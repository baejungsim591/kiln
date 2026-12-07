//! (0.2.0-dev.32.25) What a mod does to players' characters that a change of a server's mods must say first (work-2d,
//! 12-06: on the owner's server a mod that made a skill free, free-airborne-architect, was removed, and both players'
//! talent trees were reset by the game at their next join).
//!
//! - **Skill costs.** A Kiln mod that changes what skill nodes cost: a data pack's `skills` section with `costs`
//!   (`{"skills": {"0x4475e8dd": {"costs": 0}}}`, docs/kiln/services/gamedata.md), a `skills` registry edit of `cost`
//!   (docs/kiln/modding/registries/skills.md), or code that sets `PlayerRules.SkillCost` (Kiln.Rules) or edits the
//!   skills' `costs` (`Content.Skills`). The game checks every character's tree against the costs at each join: a tree
//!   bought at the mod's lower prices costs more than the character has once it is gone, and the game resets the whole
//!   tree. Removing (or switching off) such a mod asks first.
//! - **Changes characters or the world when players join.** A mod that writes into every character that joins (Kindred
//!   Flame merges the world's shared progression into it), or changes the world then. Its code does not show it plainly, so
//!   the mod says so: the manifest's `"joinEffects"` (0.2.0-dev.32.26: `{"changes": ["characters", "world"],
//!   "description": "..." | {"en": "...", "de": "..."}}`, [`crate::manifest::JoinEffects`]) is read first, then the mods of
//!   [`CHANGES_CHARACTERS`], a short list kept here for mods that predate the field (docs/kiln/launcher/servers.md).
//!   Adding (or switching on) such a mod asks first, showing the mod's own words.
//!
//! Read from the mod's files (JSON under its folder, its DLLs, its manifest; a `.kiln` package's entries, never
//! extracted). The reads of a server's list are kept per file (path, size, time) for the launcher's run.

use crate::manifest::{JoinEffects, ModKind};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};
use std::sync::Mutex;

/// Mods known to change characters when players join, and what they do (the manifest has no field for it).
pub const CHANGES_CHARACTERS: &[(&str, &str)] = &[(
    "kiln-kindred-flame",
    "It merges the world's shared progression into every character that joins: quest progress, dialogue, Shroud Roots \
     and Elixir Wells with their skill points, Ancient Obelisks, lore pages and journal collections, places on the map, \
     and experience caught up to the highest in the world.",
)];

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModEffects {
    /// It changes what skill nodes cost: where it does (`content/airborne-architect.json`, `Mod.dll (PlayerRules.SkillCost)`).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub skill_costs: Vec<String>,
    /// It changes characters (or, since 0.2.0-dev.32.26, the world) when players join: what it does, in the mod's own
    /// words (its manifest's `"joinEffects"` description in English) or the built-in list's.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub changes_characters: Option<String>,
    /// (0.2.0-dev.32.26) The same text in the other languages the manifest wrote (tag as written -> text); the launcher
    /// shows its language's text (its own order of fallbacks), else `changes_characters`.
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub changes_characters_in: BTreeMap<String, String>,
    /// (0.2.0-dev.32.26) The manifest declares `world` and not `characters`: the asks say the world, not characters.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub changes_world_only: bool,
}

/// What an ask says of a mod that declares `"joinEffects"` without a `"description"` (English only: the mod gave no words).
const NO_WORDS_CHARACTERS: &str = "It changes the characters of the players who join.";
const NO_WORDS_WORLD: &str = "It changes the world when players join.";

impl ModEffects {
    pub fn is_empty(&self) -> bool {
        self.skill_costs.is_empty() && self.changes_characters.is_none()
    }

    /// What the built-in list says of mod `id` (nothing read from files).
    pub fn built_in(id: &str) -> ModEffects {
        ModEffects { changes_characters: known(id), ..Default::default() }
    }

    /// The mod's own `"joinEffects"` replaces the built-in list's words.
    fn declare(&mut self, join: &JoinEffects) {
        let world_only = !join.changes.iter().any(|c| c == "characters");
        self.changes_characters = Some(join.description.get("en").cloned()
            .unwrap_or_else(|| (if world_only { NO_WORDS_WORLD } else { NO_WORDS_CHARACTERS }).to_string()));
        self.changes_characters_in = join.description.iter().filter(|(tag, _)| tag.as_str() != "en").map(|(k, v)| (k.clone(), v.clone())).collect();
        self.changes_world_only = world_only;
    }

    /// This mod's entry in a `consent_required` detail's `changesCharacters` (`{id, name, what, whatIn?, world?}`); None when it
    /// changes nothing when players join.
    pub fn ask_item(&self, id: &str, name: &str) -> Option<serde_json::Value> {
        let what = self.changes_characters.as_ref()?;
        let mut item = serde_json::json!({ "id": id, "name": name, "what": what });
        if !self.changes_characters_in.is_empty() {
            item["whatIn"] = serde_json::json!(self.changes_characters_in);
        }
        if self.changes_world_only {
            item["world"] = serde_json::json!(true);
        }
        Some(item)
    }
}

/// The sentence of a `consent_required` message for one entry of `changesCharacters` ([`ModEffects::ask_item`]).
pub fn said(item: &serde_json::Value) -> String {
    let what = if item["world"].as_bool() == Some(true) { "the world" } else { "characters" };
    format!("{} changes {what} when players join: {}", item["name"].as_str().unwrap_or(""), item["what"].as_str().unwrap_or(""))
}

/// The skill-cost and character changes of mod `id` whose files are at `path` (a Kiln mod's folder or `.kiln` package;
/// other kinds: only the known list). A Kiln mod's own `"joinEffects"` comes before the known list.
pub fn of(kind: ModKind, id: &str, path: &Path) -> ModEffects {
    let mut effects = ModEffects::built_in(id);
    if kind != ModKind::Kiln {
        return effects;
    }
    if let Some(join) = declared(path) {
        effects.declare(&join);
    }
    effects.skill_costs = if crate::mod_package::is_package(path) { cached(path, || package_costs(path)) } else { folder_costs(path) };
    effects
}

/// What the manifest of the mod at `path` (its folder or `.kiln` package) says it changes when players join; None when it
/// says nothing or can't be read (then the known list answers).
fn declared(path: &Path) -> Option<JoinEffects> {
    if crate::mod_package::is_package(path) {
        memo(&DECLARED, path, || crate::mod_package::manifest(path).ok().and_then(|m| m.join_effects))
    } else {
        memo(&DECLARED, &path.join(crate::manifest::KILN_MANIFEST), || crate::manifest::read_kiln(path).ok().and_then(|m| m.join_effects))
    }
}

/// What the known list says mod `id` does to joining characters.
pub fn known(id: &str) -> Option<String> {
    CHANGES_CHARACTERS.iter().find(|(known, _)| known.eq_ignore_ascii_case(id)).map(|(_, what)| what.to_string())
}

/// The effects of a Library entry (its folder, or the package in it).
pub fn of_entry(dirs: &crate::paths::DataDirs, r: &crate::library::LibraryRef) -> ModEffects {
    let Ok(dir) = crate::library::path_of(dirs, r) else { return ModEffects::built_in(&r.id) };
    let package = crate::library::record(dirs, r).ok().and_then(|rec| crate::mod_package::payload(&rec).map(String::from));
    match package {
        Some(name) => of(r.kind, &r.id, &dir.join(name)),
        None => of(r.kind, &r.id, &dir),
    }
}

/// A JSON file's text that changes skill costs: a `skills` section with `costs`, or a `skills` registry edit of `cost`.
fn json_changes_costs(text: &str) -> bool {
    let t: String = text.chars().filter(|c| !c.is_whitespace()).collect();
    (t.contains("\"skills\":{") && t.contains("\"costs\":"))
        || (t.contains("\"registry\":\"skills\"") && t.contains("\"field\":\"cost\""))
}

/// A DLL that changes skill costs: `PlayerRules.SkillCost` (its metadata names `set_SkillCost`), a `skills` registry
/// edit of `Cost` from C# (`stage.Skills[...].Cost = 0`: a `SkillNodeEntry` and its `set_Cost`), or the skills' `costs`
/// through `Content.Skills` (`get_Skills` with the string "costs").
fn dll_changes_costs(bytes: &[u8]) -> Option<&'static str> {
    let has = |needle: &[u8]| bytes.windows(needle.len()).any(|w| w == needle);
    if has(b"set_SkillCost") {
        return Some("PlayerRules.SkillCost");
    }
    if has(b"SkillNodeEntry") && has(b"set_Cost") {
        return Some("skills registry Cost");
    }
    let costs: Vec<u8> = "costs".encode_utf16().flat_map(u16::to_le_bytes).collect();
    (has(b"get_Skills") && has(&costs)).then_some("Content.Skills costs")
}

fn is_json(name: &str) -> bool {
    let l = name.to_ascii_lowercase();
    (l.ends_with(".json") || l.ends_with(".jsonc")) && !l.ends_with("kiln.mod.json") && !l.ends_with(".deps.json") && !l.ends_with(".runtimeconfig.json")
}

/// A DLL of the mod's own (Kiln's shared assemblies are never a mod's code).
fn is_mod_dll(name: &str) -> bool {
    let file = name.rsplit(['/', '\\']).next().unwrap_or(name);
    file.to_ascii_lowercase().ends_with(".dll") && !file.starts_with("Kiln.") && !file.starts_with("System.") && !file.starts_with("Microsoft.")
}

fn package_costs(path: &Path) -> Vec<String> {
    let Ok(files) = crate::mod_package::read_files(path, &|n| is_json(n) || is_mod_dll(n)) else { return Vec::new() };
    let mut out = Vec::new();
    for (name, bytes) in files {
        if is_json(&name) {
            if json_changes_costs(&crate::manifest::decode_text(&bytes)) { out.push(name); }
        } else if let Some(what) = dll_changes_costs(&bytes) {
            out.push(format!("{name} ({what})"));
        }
    }
    out.sort();
    out
}

fn folder_costs(dir: &Path) -> Vec<String> {
    let mut out = Vec::new();
    let mut stack = vec![dir.to_path_buf()];
    while let Some(d) = stack.pop() {
        let Ok(rd) = std::fs::read_dir(&d) else { continue };
        for e in rd.flatten() {
            let p = e.path();
            let Ok(meta) = std::fs::symlink_metadata(&p) else { continue };
            let name = e.file_name().to_string_lossy().into_owned();
            if name.starts_with('.') || meta.file_type().is_symlink() { continue; }
            if meta.is_dir() {
                // bin/obj of a build copied there by hand hold copies of what the mod's folder has
                if !matches!(name.as_str(), "bin" | "obj") { stack.push(p); }
                continue;
            }
            let rel = p.strip_prefix(dir).unwrap_or(&p).components().map(|c| c.as_os_str().to_string_lossy()).collect::<Vec<_>>().join("/");
            // what the file says, kept per file: "" for a JSON file that changes costs, the way for a DLL
            let found = if is_json(&name) {
                cached(&p, || std::fs::read(&p).is_ok_and(|b| json_changes_costs(&crate::manifest::decode_text(&b))).then(String::new).into_iter().collect())
            } else if is_mod_dll(&name) {
                cached(&p, || std::fs::read(&p).ok().and_then(|b| dll_changes_costs(&b)).map(String::from).into_iter().collect())
            } else {
                continue;
            };
            if let Some(what) = found.first() {
                out.push(if what.is_empty() { rel } else { format!("{rel} ({what})") });
            }
        }
    }
    out.sort();
    out
}

type Key = (PathBuf, u64, Option<std::time::SystemTime>);
type Memo<T> = Mutex<Option<HashMap<Key, T>>>;
static SEEN: Memo<Vec<String>> = Mutex::new(None);
static DECLARED: Memo<Option<JoinEffects>> = Mutex::new(None);

/// What `read` found in file `path`, read again only when the file changed (size or time).
fn cached(path: &Path, read: impl FnOnce() -> Vec<String>) -> Vec<String> {
    memo(&SEEN, path, read)
}

fn memo<T: Clone>(store: &Memo<T>, path: &Path, read: impl FnOnce() -> T) -> T {
    let Ok(meta) = std::fs::metadata(path) else { return read() };
    let key: Key = (path.to_path_buf(), meta.len(), meta.modified().ok());
    if let Some(found) = store.lock().ok().and_then(|g| g.as_ref().and_then(|m| m.get(&key).cloned())) {
        return found;
    }
    let found = read();
    if let Ok(mut g) = store.lock() {
        let m = g.get_or_insert_with(HashMap::new);
        if m.len() > 4096 { m.clear(); }
        m.insert(key, found.clone());
    }
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn skill_cost_changes_are_found_in_data_packs_registry_edits_and_code() {
        assert!(json_changes_costs(r#"{ "format": 1, "skills": { "0x4475e8dd": { "costs": 0 } } }"#));
        assert!(json_changes_costs("{\n // free\n \"registry\": { \"alter\": [ { \"registry\": \"skills\", \"select\": {}, \"field\": \"cost\", \"op\": 0 } ] } }"));
        assert!(!json_changes_costs(r#"{ "registry": { "alter": [ { "registry": "skills", "field": "amount", "op": { "mul": 2 } } ] } }"#));
        assert!(!json_changes_costs(r#"{ "items": { "Torch": { "costs": 1 } } }"#));
        assert_eq!(dll_changes_costs(b"MZ....set_SkillCost...."), Some("PlayerRules.SkillCost"));
        let mut code = b"MZ get_Skills ".to_vec();
        code.extend("costs".encode_utf16().flat_map(u16::to_le_bytes));
        assert_eq!(dll_changes_costs(&code), Some("Content.Skills costs"));
        assert_eq!(dll_changes_costs(b"MZ get_SkillCount get_Skills"), None);
        // the C# registry edit (mods/samples/RegistryEdits: `stage.Skills["game:skill_4475e8dd"].Cost = 0`)
        assert_eq!(dll_changes_costs(b"MZ get_Skills RegistryEntries`1 SkillNodeEntry get_Item set_Cost"), Some("skills registry Cost"));
        assert_eq!(dll_changes_costs(b"MZ SkillNodeEntry get_Cost get_Amount"), None);
        assert!(is_mod_dll("lib/Mod.dll") && !is_mod_dll("Kiln.Api.dll") && !is_json("kiln.mod.json") && is_json("content/a.JSONC"));
    }

    struct Tmp(PathBuf);
    impl Drop for Tmp {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }
    fn tmp(tag: &str) -> Tmp {
        let p = std::env::temp_dir().join(format!("km-join-effects-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&p);
        std::fs::create_dir_all(&p).unwrap();
        Tmp(p)
    }
    fn manifest(id: &str, extra: &str) -> String {
        format!(r#"{{ "id": "{id}", "version": "1.0.0", "apiVersion": "0.2", "side": "server", "clients": "none"{extra} }}"#)
    }
    /// A mod folder `<root>/<dir>` whose manifest is `manifest(id, extra)`.
    fn folder(root: &Path, dir: &str, id: &str, extra: &str) -> PathBuf {
        let d = root.join(dir);
        std::fs::create_dir_all(&d).unwrap();
        std::fs::write(d.join("kiln.mod.json"), manifest(id, extra)).unwrap();
        d
    }
    const BOTH: &str = r#", "joinEffects": { "changes": ["characters", "world"], "description": { "en": "Sings to everyone.", "de": "Singt allen vor.", "pt-BR": "Canta para todos." } }"#;

    #[test]
    fn a_mods_own_join_effects_come_before_the_known_list_and_the_known_list_stays_for_older_mods() {
        let t = tmp("folder");
        // both codes, the words in three languages: English is the text, the others ride along
        let fx = of(ModKind::Kiln, "ward-song", &folder(&t.0, "ward-song", "ward-song", BOTH));
        assert_eq!(fx.changes_characters.as_deref(), Some("Sings to everyone."));
        assert_eq!(fx.changes_characters_in, BTreeMap::from([("de".to_string(), "Singt allen vor.".to_string()), ("pt-BR".to_string(), "Canta para todos.".to_string())]));
        assert!(!fx.changes_world_only && fx.skill_costs.is_empty() && !fx.is_empty());
        // only the world, no words: the ask says the world, in a plain English line
        let fx = of(ModKind::Kiln, "tide-clock", &folder(&t.0, "tide-clock", "tide-clock", r#", "joinEffects": { "changes": ["world"] }"#));
        assert_eq!(fx.changes_characters.as_deref(), Some(NO_WORDS_WORLD));
        assert!(fx.changes_world_only && fx.changes_characters_in.is_empty());
        // "characters" with no words: the characters line
        let fx = of(ModKind::Kiln, "x", &folder(&t.0, "x", "x", r#", "joinEffects": { "changes": ["characters"] }"#));
        assert_eq!(fx.changes_characters.as_deref(), Some(NO_WORDS_CHARACTERS));
        // a plain text is the English one
        let fx = of(ModKind::Kiln, "y", &folder(&t.0, "y", "y", r#", "joinEffects": { "changes": ["world"], "description": "Plain words." }"#));
        assert_eq!(fx.changes_characters.as_deref(), Some("Plain words."));

        // Kindred Flame's own manifest says it itself: its words win over the built-in list's
        let own = folder(&t.0, "kf-own", "kiln-kindred-flame", r#", "joinEffects": { "changes": ["characters"], "description": "Its own words." }"#);
        assert_eq!(of(ModKind::Kiln, "kiln-kindred-flame", &own).changes_characters.as_deref(), Some("Its own words."));
        // an older Kindred Flame without the field is still on the list, and a mod with neither says nothing
        let old = folder(&t.0, "kf-old", "kiln-kindred-flame", "");
        assert!(of(ModKind::Kiln, "kiln-kindred-flame", &old).changes_characters.unwrap().contains("every character that joins"));
        assert!(of(ModKind::Kiln, "plain", &folder(&t.0, "plain", "plain", "")).is_empty());
        // a joinEffects Kiln can't read is no declaration (the mod loads: the known list answers, here nothing)
        for bad in [r#", "joinEffects": "yes""#, r#", "joinEffects": { "changes": ["spawn"] }"#, r#", "joinEffects": { "description": "x" }"#] {
            assert!(of(ModKind::Kiln, "broken", &folder(&t.0, "broken", "broken", bad)).is_empty(), "{bad}");
        }
        // a description Kiln can't read keeps the declaration, with the plain line
        let fx = of(ModKind::Kiln, "z", &folder(&t.0, "z", "z", r#", "joinEffects": { "changes": ["characters"], "description": { "de": "Nur Deutsch" } }"#));
        assert_eq!(fx.changes_characters.as_deref(), Some(NO_WORDS_CHARACTERS));
        assert!(fx.changes_characters_in.is_empty());
        // only Kiln mods have a kiln.mod.json: another kind answers from the known list alone
        assert!(of(ModKind::Native, "ward-song", &folder(&t.0, "ward-song", "ward-song", BOTH)).is_empty());
    }

    /// A `.kiln` package is read where it lies: its manifest comes out of the zip, nothing is extracted.
    #[cfg(feature = "zip")]
    #[test]
    fn a_kiln_packages_join_effects_are_read_from_the_package_and_kept_per_file() {
        use std::io::Write;
        let t = tmp("package");
        let write = |name: &str, extra: &str| {
            let path = t.0.join(name);
            let mut z = zip::ZipWriter::new(std::fs::File::create(&path).unwrap());
            z.start_file("kiln.mod.json", zip::write::SimpleFileOptions::default()).unwrap();
            z.write_all(manifest("moon-gate", extra).as_bytes()).unwrap();
            z.finish().unwrap();
            path
        };
        let pkg = write("moon-gate.kiln", BOTH);
        let fx = of(ModKind::Kiln, "moon-gate", &pkg);
        assert_eq!(fx.changes_characters.as_deref(), Some("Sings to everyone."));
        assert_eq!(fx.changes_characters_in.get("de").map(String::as_str), Some("Singt allen vor."));
        // the same path with other contents (another size) is read again, not remembered
        let pkg = write("moon-gate.kiln", r#", "joinEffects": { "changes": ["world"], "description": "Changed." }, "description": "more bytes""#);
        let fx = of(ModKind::Kiln, "moon-gate", &pkg);
        assert_eq!((fx.changes_characters.as_deref(), fx.changes_world_only), (Some("Changed."), true));
        // no declaration: nothing
        assert!(of(ModKind::Kiln, "moon-gate", &write("plain.kiln", "")).is_empty());
    }

    #[test]
    fn an_ask_names_the_mod_its_words_its_other_languages_and_whether_it_is_only_the_world() {
        let kf = ModEffects::built_in("kiln-kindred-flame").ask_item("kiln-kindred-flame", "Kindred Flame").unwrap();
        assert_eq!(kf["id"], "kiln-kindred-flame");
        assert!(kf["what"].as_str().unwrap().contains("every character that joins"));
        assert!(kf.get("whatIn").is_none() && kf.get("world").is_none(), "the built-in list adds nothing: {kf}");
        assert_eq!(said(&kf), format!("Kindred Flame changes characters when players join: {}", kf["what"].as_str().unwrap()));

        let t = tmp("ask");
        let both = of(ModKind::Kiln, "ward-song", &folder(&t.0, "a", "ward-song", BOTH)).ask_item("ward-song", "Ward Song").unwrap();
        assert_eq!(both["whatIn"]["de"], "Singt allen vor.");
        assert!(both.get("world").is_none(), "characters and the world: the characters wording: {both}");
        let world = of(ModKind::Kiln, "tide-clock", &folder(&t.0, "b", "tide-clock", r#", "joinEffects": { "changes": ["world"], "description": "Turns the tide." }"#))
            .ask_item("tide-clock", "Tide Clock").unwrap();
        assert_eq!(world["world"], true);
        assert_eq!(said(&world), "Tide Clock changes the world when players join: Turns the tide.");
        assert!(ModEffects::default().ask_item("plain", "Plain").is_none());
    }
}
