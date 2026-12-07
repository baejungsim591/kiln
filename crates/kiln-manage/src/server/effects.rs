//! (0.2.0-dev.32.26) What a mod does to players' characters that a change of a server's mods must say first (work-2d,
//! 12-06: on the owner's server a mod that made a skill free, free-airborne-architect, was removed, and both players'
//! talent trees were reset by the game at their next join).
//!
//! - **Skill costs.** A Kiln mod that changes what skill nodes cost: a data pack's `skills` section with `costs`
//!   (`{"skills": {"0x4475e8dd": {"costs": 0}}}`, docs/kiln/services/gamedata.md), a `skills` registry edit of `cost`
//!   (docs/kiln/modding/registries/skills.md), or code that sets `PlayerRules.SkillCost` (Kiln.Rules) or edits the
//!   skills' `costs` (`Content.Skills`). The game checks every character's tree against the costs at each join: a tree
//!   bought at the mod's lower prices costs more than the character has once it is gone, and the game resets the whole
//!   tree. Removing (or switching off) such a mod asks first.
//! - **Changes characters when players join.** A mod that writes into every character that joins (Kindred Flame merges
//!   the world's shared progression into it). A manifest has no field that says so, and its code does not show it
//!   plainly, so these are the mods of [`CHANGES_CHARACTERS`], a short list kept here (docs/kiln/launcher/servers.md).
//!   Adding (or switching on) such a mod asks first.
//!
//! Read from the mod's files (JSON under its folder, its DLLs; a `.kiln` package's entries, never extracted). The
//! reads of a server's list are kept per file (path, size, time) for the launcher's run.

use crate::manifest::ModKind;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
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
    /// It changes characters when players join: what it does.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub changes_characters: Option<String>,
}

impl ModEffects {
    pub fn is_empty(&self) -> bool {
        self.skill_costs.is_empty() && self.changes_characters.is_none()
    }
}

/// The skill-cost and character changes of mod `id` whose files are at `path` (a Kiln mod's folder or `.kiln` package;
/// other kinds: only the known list).
pub fn of(kind: ModKind, id: &str, path: &Path) -> ModEffects {
    let changes_characters = known(id);
    let skill_costs = if kind != ModKind::Kiln {
        Vec::new()
    } else if crate::mod_package::is_package(path) {
        cached(path, || package_costs(path))
    } else {
        folder_costs(path)
    };
    ModEffects { skill_costs, changes_characters }
}

/// What the known list says mod `id` does to joining characters.
pub fn known(id: &str) -> Option<String> {
    CHANGES_CHARACTERS.iter().find(|(known, _)| known.eq_ignore_ascii_case(id)).map(|(_, what)| what.to_string())
}

/// The effects of a Library entry (its folder, or the package in it).
pub fn of_entry(dirs: &crate::paths::DataDirs, r: &crate::library::LibraryRef) -> ModEffects {
    let Ok(dir) = crate::library::path_of(dirs, r) else { return ModEffects { skill_costs: Vec::new(), changes_characters: known(&r.id) } };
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
static SEEN: Mutex<Option<HashMap<Key, Vec<String>>>> = Mutex::new(None);

/// What `read` found in file `path`, read again only when the file changed (size or time).
fn cached(path: &Path, read: impl FnOnce() -> Vec<String>) -> Vec<String> {
    let Ok(meta) = std::fs::metadata(path) else { return read() };
    let key: Key = (path.to_path_buf(), meta.len(), meta.modified().ok());
    if let Some(found) = SEEN.lock().ok().and_then(|g| g.as_ref().and_then(|m| m.get(&key).cloned())) {
        return found;
    }
    let found = read();
    if let Ok(mut g) = SEEN.lock() {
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
}
