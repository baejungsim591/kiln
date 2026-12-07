//! `enshrouded_server.json` (the game's server settings): read with the editor's schema, validated writes. The
//! value ranges are the ones the game reported. Unknown keys are kept as they are. The game
//! rewrites the file while it runs, so writes are refused then. A write changes only the values that change in the
//! text ([`apply_edit`]); every other byte stays as the file has it.

use super::instance::ServerInstance;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use serde_json::{json, Map, Value};
use std::path::Path;

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerSettings {
    pub path: String,
    pub values: serde_json::Value,
    /// The editor's schema: `{gameSettings: [{key, group, label, kind, min?, max?, options?, hint}], presets,
    /// permissions: [{key, field, label}], fields}` (kind: factor | bool | enum | minutes | int; minutes are stored as
    /// nanoseconds).
    #[serde(default)]
    pub schema: serde_json::Value,
    /// The game rewrites the file while it runs: edits are refused then.
    #[serde(default)]
    pub running: bool,
    /// Rights an older Kiln wrote under keys the game does not read (the page asks the player to check the groups when
    /// such a key stands beside the game's own).
    #[serde(default)]
    pub legacy_rights: LegacyRights,
}

/// What Kiln up to 0.2.0-dev.32.1 left in a file's user groups: rights under capitalised keys (`CanKickBan`) the game
/// never reads. Counts and rights only (no group names, no passwords: the support report carries this too).
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LegacyRights {
    /// User groups in the file.
    pub groups: usize,
    /// Groups with a capitalised right key.
    pub affected: usize,
    /// Groups with a capitalised right and no game key for it: the value the player chose on the page (moved to the
    /// game's key at the next local start or save of the groups).
    pub only: usize,
    /// Groups with a capitalised right beside the game's key: stale (the game uses its own key; the next save of the
    /// groups drops the capitalised one).
    pub both: usize,
    /// The rights concerned, by the game's key.
    pub rights: Vec<String>,
}

/// [`LegacyRights`] of a parsed file.
pub fn legacy_rights(values: &Value) -> LegacyRights {
    let mut out = LegacyRights::default();
    let groups: Vec<&Map<String, Value>> = values.get("userGroups").and_then(Value::as_array).into_iter().flatten().filter_map(Value::as_object).collect();
    out.groups = groups.len();
    let mut rights = std::collections::BTreeSet::new();
    for g in groups {
        let (mut only, mut both) = (false, false);
        for (_, file_key, _) in PERMISSIONS {
            if g.contains_key(&legacy_key(file_key)) {
                rights.insert(*file_key);
                if g.contains_key(*file_key) { both = true } else { only = true }
            }
        }
        out.affected += usize::from(only || both);
        out.only += usize::from(only);
        out.both += usize::from(both);
    }
    out.rights = PERMISSIONS.iter().map(|(_, k, _)| *k).filter(|k| rights.contains(k)).map(String::from).collect();
    out
}

/// Before a local start (the game reads the file then): a right only an older Kiln wrote, under a capitalised key the
/// game never read and with no game key beside it, gets the game's key, its value as it is (what the player chose on the
/// page); only that key's name changes, every other byte stays. A capitalised key beside the game's is left alone (the
/// game uses its own; the Server settings page asks the player to check, and its next save of the groups drops it), and
/// so is a key written twice. Returns the line for the start's log; None when there is nothing to move or the file is
/// not readable (the game says so itself). Never fails a start.
pub fn repair_legacy_rights(path: &Path) -> Option<String> {
    let text = std::fs::read_to_string(path).ok()?;
    let body = text.strip_prefix('\u{feff}').unwrap_or(&text);
    let tree = crate::jsonc::parse_tree(body).ok()?;
    let groups = tree.get("userGroups")?.elements();
    let mut renames: Vec<(usize, crate::jsonc::Span, String, &str)> = Vec::new();
    let mut moved = 0;
    for (i, g) in groups.iter().enumerate() {
        let members = g.node.members();
        let before = renames.len();
        for (_, file_key, _) in PERMISSIONS {
            let legacy = legacy_key(file_key);
            let mut found = members.iter().filter(|m| m.key == legacy);
            if let (Some(m), None) = (found.next(), found.next())
                && !members.iter().any(|m| m.key == *file_key)
            {
                renames.push((i, m.key_span, legacy, file_key));
            }
        }
        moved += usize::from(renames.len() > before);
    }
    if renames.is_empty() {
        return None;
    }
    // the value the file has, the keys moved: what the new text must read as
    let mut want = crate::admin::parse_jsonc(&text).ok()?;
    for (i, _, legacy, key) in &renames {
        let g = want.get_mut("userGroups")?.get_mut(*i)?.as_object_mut()?;
        let v = g.remove(legacy)?;
        g.insert((*key).to_string(), v);
    }
    let mut out = body.to_string();
    let mut spans: Vec<_> = renames.iter().map(|(_, s, _, k)| (*s, *k)).collect();
    spans.sort_by_key(|(s, _)| std::cmp::Reverse(s.start));
    for (s, k) in spans {
        out.replace_range(s.start..s.end, &crate::jsonc::quote(k));
    }
    if crate::admin::parse_jsonc(&out).ok()? != want {
        return None;
    }
    let out = if text.starts_with('\u{feff}') { format!("\u{feff}{out}") } else { out };
    let rights: std::collections::BTreeSet<&str> = renames.iter().map(|(_, _, _, k)| *k).collect();
    let rights = PERMISSIONS.iter().map(|(_, k, _)| *k).filter(|k| rights.contains(k)).collect::<Vec<_>>().join(", ");
    let file = super::game::CONFIG;
    Some(match write_keeping_permissions(path, out.as_bytes()) {
        Ok(()) => format!("{file}: the user group rights an older Kiln saved under keys the game does not read ({rights}) are \
            now under the game's keys, as they were chosen ({moved} of {} groups)", groups.len()),
        Err(e) => format!("{file}: the user group rights an older Kiln saved under keys the game does not read ({rights}) could \
            not be moved to the game's keys ({}): the game uses its defaults for them; save the groups on the Server settings page",
            e.message),
    })
}

/// A temporary file next to `path`, renamed over it: the old file stays whole until then; its permissions are kept.
fn write_keeping_permissions(path: &Path, bytes: &[u8]) -> Result<()> {
    let perms = std::fs::metadata(path).map_err(crate::util::io_at(path, "inspecting"))?.permissions();
    crate::util::write_atomic_reader_exclusive(path, bytes, Some(perms))
}

fn f(key: &str, group: &str, label: &str, lo: f64, hi: f64, hint: &str) -> Value {
    json!({"key": key, "group": group, "label": label, "kind": "factor", "min": lo, "max": hi, "hint": hint})
}
fn b(key: &str, group: &str, label: &str, hint: &str) -> Value {
    json!({"key": key, "group": group, "label": label, "kind": "bool", "hint": hint})
}
fn e(key: &str, group: &str, label: &str, options: &[&str], hint: &str) -> Value {
    json!({"key": key, "group": group, "label": label, "kind": "enum", "options": options, "hint": hint})
}
fn m(key: &str, group: &str, label: &str, lo: f64, hi: f64, hint: &str) -> Value {
    json!({"key": key, "group": group, "label": label, "kind": "minutes", "min": lo, "max": hi, "hint": hint})
}

/// The game settings the editor offers.
pub fn game_settings() -> Vec<Value> {
    vec![
        f("playerHealthFactor", "Player", "Health", 0.25, 4.0, ""),
        f("playerManaFactor", "Player", "Mana", 0.25, 4.0, ""),
        f("playerStaminaFactor", "Player", "Stamina", 0.25, 4.0, ""),
        f("playerBodyHeatFactor", "Player", "Body heat", 0.5, 2.0, "How long you stay warm in the cold"),
        f("playerDivingTimeFactor", "Player", "Diving time", 0.5, 2.0, ""),
        f("shroudTimeFactor", "Player", "Time in the Shroud", 0.5, 2.0, ""),
        b("enableDurability", "Survival", "Item durability", ""),
        b("enableStarvingDebuff", "Survival", "Starving debuff", ""),
        f("foodBuffDurationFactor", "Survival", "Food buff duration", 0.5, 2.0, ""),
        m("fromHungerToStarving", "Survival", "Hunger to starving", 5.0, 20.0, "Minutes"),
        e("tombstoneMode", "Survival", "On death", &["AddBackpackMaterials", "Everything", "NoTombstone"], "What goes into your tombstone"),
        b("enableGliderTurbulences", "Survival", "Glider turbulence", ""),
        e("weatherFrequency", "World", "Weather", &["Disabled", "Rare", "Normal", "Often"], ""),
        e("randomSpawnerAmount", "World", "Random enemy spawns", &["Few", "Normal", "Many", "Extreme", "Automatic"], ""),
        json!({"key": "flameLevelFogRemoval", "group": "World", "label": "Fog removal flame level", "kind": "int", "min": 0, "max": 20,
               "hint": "Flame level at which Shroud fog lifts"}),
        m("dayTimeDuration", "Time", "Day length", 2.0, 60.0, "Minutes"),
        m("nightTimeDuration", "Time", "Night length", 2.0, 60.0, "Minutes"),
        f("miningDamageFactor", "Rates", "Mining damage", 0.5, 2.0, ""),
        f("plantGrowthSpeedFactor", "Rates", "Plant growth", 0.25, 2.0, ""),
        f("resourceDropStackAmountFactor", "Rates", "Resource drops", 0.25, 2.0, ""),
        f("factoryProductionSpeedFactor", "Rates", "Crafting station speed", 0.25, 2.0, ""),
        f("perkUpgradeRecyclingFactor", "Rates", "Perk recycling refund", 0.0, 1.0, ""),
        f("perkCostFactor", "Rates", "Perk cost", 0.25, 2.0, ""),
        f("experienceCombatFactor", "Rates", "Combat XP", 0.25, 2.0, ""),
        f("experienceMiningFactor", "Rates", "Mining XP", 0.0, 2.0, ""),
        f("experienceExplorationQuestsFactor", "Rates", "Exploration & quest XP", 0.25, 2.0, ""),
        e("aggroPoolAmount", "Enemies", "Simultaneous attackers", &["Few", "Normal", "Many", "Extreme"], ""),
        f("enemyDamageFactor", "Enemies", "Enemy damage", 0.25, 5.0, ""),
        f("enemyHealthFactor", "Enemies", "Enemy health", 0.25, 4.0, ""),
        f("enemyStaminaFactor", "Enemies", "Enemy stamina", 0.5, 2.0, ""),
        f("enemyPerceptionRangeFactor", "Enemies", "Enemy perception", 0.5, 2.0, ""),
        f("bossDamageFactor", "Enemies", "Boss damage", 0.2, 5.0, ""),
        f("bossHealthFactor", "Enemies", "Boss health", 0.2, 5.0, ""),
        f("threatBonus", "Enemies", "Threat bonus", 0.25, 4.0, ""),
        b("pacifyAllEnemies", "Enemies", "Pacify all enemies", "Enemies only fight back"),
        e("curseModifier", "Enemies", "Curse strength", &["Easy", "Normal", "Hard"], ""),
        e("tamingStartleRepercussion", "Other", "Startling a tame", &["KeepProgress", "LoseSomeProgress", "LoseAllProgress"], ""),
        e("fishingDifficulty", "Other", "Fishing difficulty", &["VeryEasy", "Easy", "Normal", "Hard", "VeryHard"], ""),
    ]
}

pub const PRESETS: &[&str] = &["Default", "Relaxed", "Hard", "Survival", "Custom"];
/// (field in the editor, key in the file, label). The game reads the lowercase keys only (case-sensitive): a group without
/// them gets canEditWorld true and every other right false (the dedicated server's reader, 0x140539ce4 in the
/// 2026-11 build). Kiln up to 0.2.0-dev.32.1 wrote `CanKickBan`..`CanExtendBase` here, which the game never read
/// ([`legacy_key`]: still read, and replaced, when a group is saved).
pub const PERMISSIONS: &[(&str, &str, &str)] = &[
    ("canKickBan", "canKickBan", "Kick & ban"),
    ("canAccessInventories", "canAccessInventories", "Open chests"),
    ("canEditWorld", "canEditWorld", "Edit the world"),
    ("canEditBase", "canEditBase", "Build in bases"),
    ("canExtendBase", "canExtendBase", "Extend bases"),
];

/// The capitalised key older Kiln builds wrote for a right (`canKickBan` -> `CanKickBan`).
fn legacy_key(key: &str) -> String {
    let mut c = key.chars();
    c.next().map(|f| f.to_ascii_uppercase().to_string() + c.as_str()).unwrap_or_default()
}

pub fn schema() -> Value {
    json!({
        "gameSettings": game_settings(),
        "presets": PRESETS,
        "permissions": PERMISSIONS.iter().map(|(k, f, l)| json!({"key": k, "field": f, "label": l})).collect::<Vec<_>>(),
        "fields": {
            "name": {"kind": "string", "max": 64}, "slotCount": {"kind": "int", "min": 1, "max": 16},
            "queryPort": {"kind": "int", "min": 1024, "max": 65535}, "enableVoiceChat": {"kind": "bool"},
            "enableTextChat": {"kind": "bool"}, "voiceChatMode": {"kind": "enum", "options": ["Proximity", "Global"]},
            "gameSettingsPreset": {"kind": "enum", "options": PRESETS},
            "userGroups": {"kind": "groups", "max": 16}, "bannedAccounts": {"kind": "steamIds"}
        }
    })
}

fn need(cond: bool, msg: impl Into<String>) -> Result<()> {
    if cond { Ok(()) } else { Err(Error::invalid(msg)) }
}

fn steam_id(s: &str) -> bool {
    s.len() == 17 && s.bytes().all(|b| b.is_ascii_digit())
}

/// Merges an edit onto the current config (validated). Unknown keys are kept.
pub fn validate(new: &Value, old: &Value) -> Result<Value> {
    let new = new.as_object().ok_or_else(|| Error::invalid("Config must be an object."))?;
    let mut out = old.clone();
    if !out.is_object() {
        out = json!({});
    }
    let o = out.as_object_mut().unwrap();
    if let Some(v) = new.get("name") {
        let s = v.as_str().map(str::trim).unwrap_or("");
        need(!s.is_empty() && s.chars().count() <= 64, "Server name: 1 to 64 characters.")?;
        o.insert("name".into(), json!(s));
    }
    if let Some(v) = new.get("slotCount") {
        need(v.as_i64().is_some_and(|n| (1..=16).contains(&n)) && v.is_i64(), "Player slots: 1 to 16.")?;
        o.insert("slotCount".into(), v.clone());
    }
    if let Some(v) = new.get("queryPort") {
        need(v.as_i64().is_some_and(|n| (1024..=65535).contains(&n)) && v.is_i64(), "Query port: 1024 to 65535.")?;
        o.insert("queryPort".into(), v.clone());
    }
    for key in ["enableVoiceChat", "enableTextChat"] {
        if let Some(v) = new.get(key) {
            need(v.is_boolean(), format!("{key} must be true or false."))?;
            o.insert(key.into(), v.clone());
        }
    }
    if let Some(v) = new.get("voiceChatMode") {
        need(matches!(v.as_str(), Some("Proximity" | "Global")), "Voice chat mode: Proximity or Global.")?;
        o.insert("voiceChatMode".into(), v.clone());
    }
    if let Some(v) = new.get("gameSettingsPreset") {
        need(v.as_str().is_some_and(|p| PRESETS.contains(&p)), "Unknown difficulty preset.")?;
        o.insert("gameSettingsPreset".into(), v.clone());
    }
    if let Some(gs) = new.get("gameSettings") {
        let gs = gs.as_object().ok_or_else(|| Error::invalid("gameSettings must be an object."))?;
        let cur = o.entry("gameSettings").or_insert_with(|| json!({}));
        if !cur.is_object() {
            *cur = json!({});
        }
        let cur = cur.as_object_mut().unwrap();
        for spec in game_settings() {
            let k = spec["key"].as_str().unwrap();
            let Some(v) = gs.get(k) else { continue };
            let label = spec["label"].as_str().unwrap();
            let (lo, hi) = (spec["min"].as_f64().unwrap_or(0.0), spec["max"].as_f64().unwrap_or(0.0));
            let v = match spec["kind"].as_str().unwrap() {
                "bool" => {
                    need(v.is_boolean(), format!("{label}: on or off."))?;
                    v.clone()
                }
                "enum" => {
                    let ok = spec["options"].as_array().unwrap().iter().any(|x| x == v) || cur.get(k) == Some(v);
                    need(ok, format!("{label}: unknown option."))?;
                    v.clone()
                }
                "minutes" => {
                    let ok = v.is_i64() || v.is_u64();
                    let n = v.as_f64().unwrap_or(-1.0);
                    need(ok && lo * 60e9 <= n && n <= hi * 60e9, format!("{label}: {lo} to {hi} minutes."))?;
                    v.clone()
                }
                "int" => {
                    need(v.is_i64() && v.as_f64().is_some_and(|n| lo <= n && n <= hi), format!("{label}: {lo} to {hi}."))?;
                    v.clone()
                }
                _ => {
                    let n = v.as_f64().filter(|_| v.is_number()).unwrap_or(f64::NAN);
                    need(lo <= n && n <= hi, format!("{label}: {lo} to {hi}."))?;
                    let r = (n * 1000.0).round() / 1000.0;
                    if r.fract() == 0.0 { json!(r as i64) } else { json!(r) }
                }
            };
            // the value the file already has (4 for `4.000000`): left as the file spells it
            if !cur.get(k).is_some_and(|c| c == &v || c.is_number() && v.is_number() && c.as_f64() == v.as_f64()) {
                cur.insert(k.into(), v);
            }
        }
    }
    if let Some(groups) = new.get("userGroups") {
        let groups = groups.as_array().filter(|g| (1..=16).contains(&g.len())).ok_or_else(|| Error::invalid("1 to 16 user groups."))?;
        let slots = o.get("slotCount").and_then(|v| v.as_i64()).unwrap_or(16);
        // the file's groups by name, in file order: two groups with one name are matched in turn, never both to one
        let mut old_groups: std::collections::HashMap<String, std::collections::VecDeque<Map<String, Value>>> = Default::default();
        for g in o.get("userGroups").and_then(|g| g.as_array()).into_iter().flatten() {
            if let (Some(n), Some(m)) = (g.get("name").and_then(|n| n.as_str()), g.as_object()) {
                old_groups.entry(n.to_string()).or_default().push_back(m.clone());
            }
        }
        let mut names = std::collections::HashSet::new();
        let mut result = Vec::new();
        for g in groups {
            let g = g.as_object().ok_or_else(|| Error::invalid("Bad user group."))?;
            let name = g.get("name").and_then(|n| n.as_str()).map(str::trim).unwrap_or("");
            need(!name.is_empty() && name.chars().count() <= 32, "Group names: 1 to 32 characters.")?;
            need(names.insert(name.to_lowercase()), format!("Duplicate group name {name}."))?;
            // A group is matched by name (originalName after a rename; "" = a group new on the page), never by
            // position. Of an existing group only what the edit carries changes: a right, the password or the reserved
            // slots it leaves out (or sends as null) stay as the file has them (never a default), and a value sent as
            // the file already has it is not checked again (a hand edit the game takes never blocks a save). A new
            // group gets what the editor shows for it: every right off, no password, no reserved slot.
            let named = g.get("originalName").and_then(|n| n.as_str());
            let original = named.unwrap_or(name);
            let old = old_groups.get_mut(original).and_then(|q| q.pop_front());
            // a group the page read from the file that is no longer there: the file changed under the page, and what
            // the save leaves out would come from nowhere (an empty password)
            need(old.is_some() || named.is_none_or(str::is_empty),
                format!("The group {original} is no longer in the file (it changed after the page read it): open the page again, then save."))?;
            let is_new = old.is_none();
            let mut base = old.unwrap_or_default();
            let given = |k: &str| g.get(k).filter(|v| !v.is_null());
            base.insert("name".into(), json!(name));
            match given("password") {
                Some(p) if base.get("password") == Some(p) => {}
                Some(p) => {
                    let pw = p.as_str().ok_or_else(|| Error::invalid(format!("{name}: the password must be text.")))?;
                    need(pw.chars().count() <= 64 && !pw.chars().any(|c| "\"\\\n\r\t".contains(c)), format!("{name}: password up to 64 characters, no quotes, backslashes or tabs."))?;
                    base.insert("password".into(), json!(pw));
                }
                None if is_new => {
                    base.insert("password".into(), json!(""));
                }
                None => {}
            }
            for (key, file_key, label) in PERMISSIONS {
                let legacy = legacy_key(key);
                // the game's key wins over the capitalised one, in the edit and in the file
                let sent = given(key).or_else(|| given(file_key)).or_else(|| given(&legacy)).cloned();
                let kept = base.get(*file_key).or_else(|| base.get(&legacy)).cloned();
                if let Some(v) = &sent
                    && kept.as_ref() != Some(v)
                {
                    need(v.is_boolean(), format!("{name}: {label} must be on or off."))?;
                }
                let Some(v) = sent.or(kept).or(is_new.then_some(json!(false))) else { continue };
                base.remove(&legacy);
                base.insert((*file_key).into(), v);
            }
            match given("reservedSlots") {
                Some(rs) if base.get("reservedSlots") == Some(rs) => {}
                Some(rs) => {
                    need(rs.as_i64().is_some_and(|n| (0..=slots).contains(&n)), format!("{name}: reserved slots out of range."))?;
                    base.insert("reservedSlots".into(), rs.clone());
                }
                None if is_new => {
                    base.insert("reservedSlots".into(), json!(0));
                }
                None => {}
            }
            result.push(Value::Object(base));
        }
        let pws: Vec<&str> = result.iter().filter_map(|g| g["password"].as_str()).filter(|p| !p.is_empty()).collect();
        let unique: std::collections::HashSet<&&str> = pws.iter().collect();
        need(pws.len() == unique.len(), "Each group needs its own password: the server picks the group from the password a player types.")?;
        o.insert("userGroups".into(), Value::Array(result));
    }
    if let Some(bans) = new.get("bannedAccounts") {
        let bans = bans.as_array().ok_or_else(|| Error::invalid("Bans must be 17-digit SteamID64 numbers."))?;
        let mut v: Vec<String> = Vec::new();
        for b in bans {
            let s = b.as_str().map(str::trim).unwrap_or("");
            need(steam_id(s), "Bans must be 17-digit SteamID64 numbers.")?;
            v.push(s.to_string());
        }
        v.sort();
        v.dedup();
        o.insert("bannedAccounts".into(), json!(v));
    }
    Ok(out)
}

/// JSON with tab indentation (the game's own style), trailing newline.
pub fn render(v: &Value) -> Result<String> {
    let mut buf = Vec::new();
    let fmt = serde_json::ser::PrettyFormatter::with_indent(b"\t");
    let mut ser = serde_json::Serializer::with_formatter(&mut buf, fmt);
    v.serialize(&mut ser)?;
    buf.push(b'\n');
    String::from_utf8(buf).map_err(|e| Error::new(ErrorCode::Internal, e.to_string()))
}

fn read_value(path: &Path) -> Result<Value> {
    let text = std::fs::read_to_string(path).map_err(crate::util::io_at(path, "reading"))?;
    crate::admin::parse_jsonc(&text).map_err(|e| Error::new(ErrorCode::Parse, format!("{}: {}", path.display(), e.message)))
}

/// The file's values the way the editor shows them: each group's rights under the game's keys. A right only an older
/// Kiln wrote (capitalised, [`legacy_key`]) is shown under the game's key, because the next save of the groups writes
/// it there. With both spellings the game's key wins (as in [`validate`]): it is the one the game uses. The capitalised
/// keys are left out, so the editor never sends them back. A right with neither shows what the game uses then (its
/// reader: canEditWorld on, every other right off); the editor sends only what changed, so that is not written.
fn editor_view(mut values: Value) -> Value {
    if let Some(groups) = values.get_mut("userGroups").and_then(Value::as_array_mut) {
        for g in groups.iter_mut().filter_map(Value::as_object_mut) {
            for (_, file_key, _) in PERMISSIONS {
                if let Some(v) = g.remove(&legacy_key(file_key)) {
                    g.entry(*file_key).or_insert(v);
                }
                g.entry(*file_key).or_insert(json!(*file_key == "canEditWorld"));
            }
        }
    }
    values
}

pub fn read(instance: &ServerInstance) -> Result<ServerSettings> {
    let path = instance.local_dir()?.join(super::game::CONFIG);
    let raw = read_value(&path)?;
    let legacy_rights = legacy_rights(&raw);
    let values = editor_view(raw);
    let running = super::run::status(instance).map(|s| s.pid.is_some()).unwrap_or(false);
    Ok(ServerSettings { path: path.display().to_string(), values, schema: schema(), running, legacy_rights })
}

/// Validates and writes an edit (merged onto the current file). Refuses while the server runs.
pub fn write(instance: &ServerInstance, values: &serde_json::Value) -> Result<ServerSettings> {
    if super::run::status(instance)?.pid.is_some() {
        return Err(Error::new(ErrorCode::Conflict, "The server is running and rewrites this file: stop it first."));
    }
    let path = instance.local_dir()?.join(super::game::CONFIG);
    edit_file(&path, values)?;
    read(instance)
}

/// Sets `name` and `queryPort` of a config file (server creation).
pub fn set_name_port(path: &Path, name: &str, port: u16) -> Result<()> {
    edit_file(path, &json!({"name": name, "queryPort": port}))
}

/// (0.2.0-dev.32.25 review) [`write`]'s checks, nothing written: the file read and the edit made in memory (a pack put
/// on the server checks its game settings before a mod moves, modpack::pack::install_server).
pub fn check_write(instance: &ServerInstance, values: &Value) -> Result<()> {
    edited(&instance.local_dir()?.join(super::game::CONFIG), values).map(|_| ())
}

fn edit_file(path: &Path, values: &Value) -> Result<()> {
    let (text, out) = edited(path, values)?;
    if out != text {
        write_keeping_permissions(path, out.as_bytes())?;
    }
    Ok(())
}

/// The file at `path` and the file with `values` edited in.
fn edited(path: &Path, values: &Value) -> Result<(String, String)> {
    let text = std::fs::read_to_string(path).map_err(crate::util::io_at(path, "reading"))?;
    let out = apply_edit(&text, values).map_err(|e| match e.code {
        ErrorCode::Parse => Error::new(ErrorCode::Parse, format!("{}: {}", path.display(), e.message)),
        _ => e,
    })?;
    Ok((text, out))
}

/// A key written twice in an object on the way to `path` (the game reads only one of them, and which one Kiln cannot
/// tell): `"key" in <where>` for the message, a group by its name. Values are never named.
fn duplicate_on(root: &crate::jsonc::Node, path: &[crate::jsonc::PathSeg]) -> Option<String> {
    use crate::jsonc::PathSeg;
    let mut node = root;
    let mut at = String::from("the file");
    for seg in path {
        match seg {
            PathSeg::Key(k) => {
                if node.members().iter().filter(|m| &m.key == k).count() > 1 {
                    return Some(format!("\"{k}\" in {at}"));
                }
                node = node.get(k)?;
                at = k.clone();
            }
            PathSeg::Index(i) => {
                node = node.index(*i)?;
                at = match node.get("name").and_then(|n| n.as_str()) {
                    Some(n) => format!("{at} \"{n}\""),
                    None => format!("{at}[{i}]"),
                };
            }
        }
    }
    None
}

/// The file text after an edit (validated, merged onto `text`). Only the values that change are spliced into the text:
/// every other byte (the game's layout, key order, numbers like `4.000000`, keys Kiln does not know) stays.
pub fn apply_edit(text: &str, values: &Value) -> Result<String> {
    let old = crate::admin::parse_jsonc(text).map_err(|e| Error::new(ErrorCode::Parse, e.message))?;
    let merged = validate(values, &old)?;
    if merged == old {
        return Ok(text.to_string());
    }
    let mut edits = Vec::new();
    diff(&old, &merged, &mut Vec::new(), &mut edits);
    let mut out = text.strip_prefix('\u{feff}').unwrap_or(text).to_string();
    if let Ok(tree) = crate::jsonc::parse_tree(&out)
        && let Some(d) = edits.iter().find_map(|(p, _)| duplicate_on(&tree, p))
    {
        return Err(Error::new(ErrorCode::Parse, format!("{d} is written twice and the game reads only one of them: remove one, then save again.")));
    }
    for (path, v) in &edits {
        let next = match v {
            Some(v) => crate::jsonc::set_value(&out, path, v),
            None => crate::jsonc::remove_value(&out, path),
        };
        match next {
            Ok(t) => out = t,
            // text the splicer cannot take: the whole file, as before
            Err(_) => return render(&merged),
        }
    }
    match crate::admin::parse_jsonc(&out) {
        Ok(v) if v == merged => Ok(if text.starts_with('\u{feff}') { format!("\u{feff}{out}") } else { out }),
        _ => render(&merged),
    }
}

type Edit = (Vec<crate::jsonc::PathSeg>, Option<Value>);

/// The leaf edits that turn `old` into `new` (None = remove), in an order that keeps later paths valid.
fn diff(old: &Value, new: &Value, path: &mut Vec<crate::jsonc::PathSeg>, out: &mut Vec<Edit>) {
    use crate::jsonc::PathSeg;
    if old == new {
        return;
    }
    match (old, new) {
        (Value::Object(a), Value::Object(b)) => {
            for k in a.keys().filter(|k| !b.contains_key(*k)) {
                out.push(([path.as_slice(), &[PathSeg::Key(k.clone())]].concat(), None));
            }
            for (k, vb) in b {
                path.push(PathSeg::Key(k.clone()));
                match a.get(k) {
                    Some(va) => diff(va, vb, path, out),
                    None => out.push((path.clone(), Some(vb.clone()))),
                }
                path.pop();
            }
        }
        (Value::Array(a), Value::Array(b)) => {
            for (i, (va, vb)) in a.iter().zip(b).enumerate() {
                path.push(PathSeg::Index(i));
                diff(va, vb, path, out);
                path.pop();
            }
            for i in (b.len()..a.len()).rev() {
                out.push(([path.as_slice(), &[PathSeg::Index(i)]].concat(), None));
            }
            for (i, vb) in b.iter().enumerate().skip(a.len()) {
                out.push(([path.as_slice(), &[PathSeg::Index(i)]].concat(), Some(vb.clone())));
            }
        }
        _ => out.push((path.clone(), Some(new.clone()))),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validation_rules() {
        let old = json!({"name": "A", "slotCount": 4, "unknown": 1, "gameSettings": {"playerHealthFactor": 1, "weatherFrequency": "Normal"},
                         "userGroups": [{"name": "Admin", "password": "x", "CanKickBan": true, "reservedSlots": 0, "extra": 5}]});
        let new = json!({"name": " B ", "gameSettings": {"playerHealthFactor": 1.23456, "dayTimeDuration": 1_800_000_000_000i64, "weatherFrequency": "Rare"},
                         "userGroups": [{"name": "Admins", "originalName": "Admin", "password": "y", "canKickBan": true}], "bannedAccounts": ["76561198000000002", "76561198000000001"]});
        let out = validate(&new, &old).unwrap();
        assert_eq!(out["name"], "B");
        assert_eq!(out["unknown"], 1);
        assert_eq!(out["gameSettings"]["playerHealthFactor"], 1.235);
        assert_eq!(out["gameSettings"]["weatherFrequency"], "Rare");
        assert_eq!(out["userGroups"][0]["extra"], 5, "kept from the renamed group");
        assert_eq!(out["userGroups"][0]["canKickBan"], true, "the game's own key");
        assert!(out["userGroups"][0].get("CanKickBan").is_none(), "the capitalised key older builds wrote is replaced");
        assert_eq!(out["bannedAccounts"], json!(["76561198000000001", "76561198000000002"]));
        assert!(validate(&json!({"slotCount": 17}), &old).is_err());
        assert!(validate(&json!({"gameSettings": {"enemyDamageFactor": 9}}), &old).is_err());
        assert!(validate(&json!({"gameSettings": {"dayTimeDuration": 60}}), &old).is_err(), "minutes are nanoseconds");
        assert!(validate(&json!({"userGroups": [{"name": "a", "password": "p"}, {"name": "b", "password": "p"}]}), &old).is_err());
        let text = render(&out).unwrap();
        assert!(text.contains("\n\t\"name\": \"B\""), "{text}");
    }

    /// A file like the game writes it (tabs, `4.000000`, the game's lowercase keys), an Admin group with every right,
    /// an unknown key in a group and at the top, and a fifth, custom group.
    const GAME_FILE: &str = "{\n\t\"name\": \"Fury\",\n\t\"saveDirectory\": \"./savegame\",\n\t\"logDirectory\": \"./logs\",\n\
        \t\"ip\": \"0.0.0.0\",\n\t\"queryPort\": 15637,\n\t\"slotCount\": 16,\n\t\"tags\": [\n\t],\n\
        \t\"voiceChatMode\": \"Proximity\",\n\t\"enableVoiceChat\": false,\n\t\"enableTextChat\": true,\n\
        \t\"useAlternativeP2P\": true,\n\t\"gameSettingsPreset\": \"Custom\",\n\t\"gameSettings\": {\n\
        \t\t\"playerHealthFactor\": 1,\n\t\t\"playerStaminaFactor\": 4.000000,\n\t\t\"shroudTimeFactor\": 1.650000,\n\
        \t\t\"dayTimeDuration\": 3600000000000\n\t},\n\t\"userGroups\": [\n\
        \t\t{\n\t\t\t\"name\": \"Admin\",\n\t\t\t\"password\": \"adm\",\n\t\t\t\"canKickBan\": true,\n\
        \t\t\t\"canAccessInventories\": true,\n\t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": true,\n\
        \t\t\t\"canExtendBase\": true,\n\t\t\t\"reservedSlots\": 2,\n\t\t\t\"futureRight\": true\n\t\t},\n\
        \t\t{\n\t\t\t\"name\": \"Friend\",\n\t\t\t\"password\": \"fr\",\n\t\t\t\"canKickBan\": false,\n\
        \t\t\t\"canAccessInventories\": true,\n\t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": true,\n\
        \t\t\t\"canExtendBase\": false,\n\t\t\t\"reservedSlots\": 0\n\t\t},\n\
        \t\t{\n\t\t\t\"name\": \"Guest\",\n\t\t\t\"password\": \"gu\",\n\t\t\t\"canKickBan\": false,\n\
        \t\t\t\"canAccessInventories\": false,\n\t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": false,\n\
        \t\t\t\"canExtendBase\": false,\n\t\t\t\"reservedSlots\": 0\n\t\t},\n\
        \t\t{\n\t\t\t\"name\": \"Visitor\",\n\t\t\t\"password\": \"vi\",\n\t\t\t\"canKickBan\": false,\n\
        \t\t\t\"canAccessInventories\": false,\n\t\t\t\"canEditWorld\": false,\n\t\t\t\"canEditBase\": false,\n\
        \t\t\t\"canExtendBase\": false,\n\t\t\t\"reservedSlots\": 0\n\t\t},\n\
        \t\t{\n\t\t\t\"name\": \"Builders\",\n\t\t\t\"password\": \"bu\",\n\t\t\t\"canKickBan\": false,\n\
        \t\t\t\"canAccessInventories\": true,\n\t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": true,\n\
        \t\t\t\"canExtendBase\": true,\n\t\t\t\"reservedSlots\": 1\n\t\t}\n\t],\n\t\"bannedAccounts\": [\n\t]\n}\n";

    /// The groups the way the launcher's Server settings page sends them: every group as read (spread from the file),
    /// `originalName` added, and a toggled right under both schema names.
    fn page_groups(change: impl Fn(usize, &mut Map<String, Value>)) -> Value {
        let file = crate::admin::parse_jsonc(GAME_FILE).unwrap();
        let mut gs = file["userGroups"].as_array().unwrap().clone();
        for (i, g) in gs.iter_mut().enumerate() {
            let o = g.as_object_mut().unwrap();
            let name = o["name"].clone();
            o.insert("originalName".into(), name);
            change(i, o);
        }
        Value::Array(gs)
    }

    #[test]
    fn untouched_bytes_stay_and_user_groups_keep_the_games_keys() {
        // a game setting only: one value changes, every other byte stays (tabs, 4.000000, key order, the groups)
        let out = apply_edit(GAME_FILE, &json!({"gameSettings": {"playerHealthFactor": 1.5}})).unwrap();
        assert_eq!(out, GAME_FILE.replace("\"playerHealthFactor\": 1,", "\"playerHealthFactor\": 1.5,"));

        // name and port (server creation, set_name_port)
        let out = apply_edit(GAME_FILE, &json!({"name": "Fury 2", "queryPort": 15640})).unwrap();
        assert_eq!(out, GAME_FILE.replace("\"Fury\"", "\"Fury 2\"").replace("15637", "15640"));

        // the page saves the groups after one password changed: only that password changes. Admin keeps every right
        // under the game's own lowercase keys (the game reads those only; a missing canEditWorld becomes true and the
        // other rights false: the "Guest" row BeerdedFury got), its reserved slots and its unknown key.
        let groups = page_groups(|i, g| {
            if i == 1 {
                g.insert("password".into(), json!("fr2"));
            }
        });
        let out = apply_edit(GAME_FILE, &json!({"userGroups": groups})).unwrap();
        assert_eq!(out, GAME_FILE.replace("\"password\": \"fr\"", "\"password\": \"fr2\""));

        // a right toggled on the page (sent under both schema names): only that value changes
        let groups = page_groups(|i, g| {
            if i == 2 {
                for p in schema()["permissions"].as_array().unwrap() {
                    if p["key"] == "canEditBase" {
                        g.insert(p["key"].as_str().unwrap().into(), json!(true));
                        g.insert(p["field"].as_str().unwrap().into(), json!(true));
                    }
                }
            }
        });
        let out = apply_edit(GAME_FILE, &json!({"userGroups": groups})).unwrap();
        let guest = GAME_FILE.find("\"Guest\"").unwrap();
        let mut want = GAME_FILE.to_string();
        let at = guest + want[guest..].find("\"canEditBase\": false").unwrap();
        want.replace_range(at..at + "\"canEditBase\": false".len(), "\"canEditBase\": true");
        assert_eq!(out, want);
    }

    #[test]
    fn a_group_edit_never_writes_rights_it_was_not_given() {
        // a client that sends only name and password: the rights and reserved slots of the file stay
        let mut groups = page_groups(|_, _| {});
        for g in groups.as_array_mut().unwrap() {
            let o = g.as_object_mut().unwrap();
            o.retain(|k, _| matches!(k.as_str(), "name" | "password" | "originalName"));
        }
        let out = apply_edit(GAME_FILE, &json!({"userGroups": groups})).unwrap();
        assert_eq!(out, GAME_FILE);
        // a new group gets what the page shows for it: every right off, no reserved slot
        let mut groups = page_groups(|_, _| {});
        groups.as_array_mut().unwrap().push(json!({"name": "Group 6", "password": "g6", "reservedSlots": 0}));
        let out: Value = serde_json::from_str(&apply_edit(GAME_FILE, &json!({"userGroups": groups})).unwrap()).unwrap();
        let old: Value = serde_json::from_str(GAME_FILE).unwrap();
        assert_eq!(out["userGroups"].as_array().unwrap()[..5], old["userGroups"].as_array().unwrap()[..]);
        assert_eq!(out["userGroups"][5], json!({"name": "Group 6", "password": "g6", "canKickBan": false,
            "canAccessInventories": false, "canEditWorld": false, "canEditBase": false, "canExtendBase": false, "reservedSlots": 0}));
    }

    #[test]
    fn a_single_admin_group_with_its_own_rights_survives_every_write() {
        // BeerdedFury's shape: one group only (no Friend/Guest/Visitor), Admin with every right and 2 reserved slots
        let one = "{\n\t\"name\": \"Fury\",\n\t\"queryPort\": 15637,\n\t\"slotCount\": 4,\n\t\"userGroups\": [\n\t\t{\n\
            \t\t\t\"name\": \"Admin\",\n\t\t\t\"password\": \"adm\",\n\t\t\t\"canKickBan\": true,\n\t\t\t\"canAccessInventories\": true,\n\
            \t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": true,\n\t\t\t\"canExtendBase\": true,\n\t\t\t\"reservedSlots\": 2\n\
            \t\t}\n\t],\n\t\"bannedAccounts\": [\n\t]\n}\n";
        assert_eq!(apply_edit(one, &json!({"name": "Fury", "queryPort": 15637})).unwrap(), one, "creation path: nothing to change");
        // a new key goes at the end: every byte before it stays
        let out = apply_edit(one, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap();
        assert!(out.starts_with(&one[..one.len() - 3]), "{out}");
        assert_eq!(crate::admin::parse_jsonc(&out).unwrap()["gameSettings"], json!({"playerHealthFactor": 2}));
        let mut g = crate::admin::parse_jsonc(one).unwrap()["userGroups"].clone();
        g[0]["originalName"] = json!("Admin");
        assert_eq!(apply_edit(one, &json!({"userGroups": g.clone()})).unwrap(), one, "the page's save of the same group");
        g[0]["password"] = json!("new");
        assert_eq!(apply_edit(one, &json!({"userGroups": g})).unwrap(), one.replace("\"adm\"", "\"new\""));
    }

    #[test]
    fn rights_an_older_kiln_wrote_capitalised_come_back_under_the_games_keys() {
        // dev.32.1 and older wrote CanKickBan..CanExtendBase, which the game does not read
        let old = GAME_FILE.replacen("\"canKickBan\": true,\n\t\t\t\"canAccessInventories\": true,\n\t\t\t\"canEditWorld\": true,\n\t\t\t\"canEditBase\": true,\n\t\t\t\"canExtendBase\": true,",
            "\"CanKickBan\": true,\n\t\t\t\"CanAccessInventories\": true,\n\t\t\t\"CanEditWorld\": true,\n\t\t\t\"CanEditBase\": true,\n\t\t\t\"CanExtendBase\": true,", 1);
        assert_ne!(old, GAME_FILE);
        let groups: Vec<Value> = crate::admin::parse_jsonc(&old).unwrap()["userGroups"].as_array().unwrap().iter()
            .map(|g| { let mut g = g.clone(); g["originalName"] = g["name"].clone(); g }).collect();
        let out: Value = serde_json::from_str(&apply_edit(&old, &json!({"userGroups": groups})).unwrap()).unwrap();
        let admin = out["userGroups"][0].as_object().unwrap();
        for (k, _, _) in PERMISSIONS {
            assert_eq!(admin.get(*k), Some(&json!(true)), "{k}: {admin:?}");
            let cap = format!("C{}", &k[1..]);
            assert!(!admin.contains_key(&cap), "{cap} left behind: {admin:?}");
        }
        assert_eq!(admin["reservedSlots"], 2);
        assert_eq!(admin["futureRight"], true);
    }

    fn parsed(text: &str) -> Value {
        crate::admin::parse_jsonc(text).unwrap()
    }

    /// The groups the way the page sends them after it read `text`: the editor's view of each group, `originalName`
    /// added.
    fn viewed_groups(text: &str) -> Vec<Value> {
        let v = editor_view(parsed(text));
        v["userGroups"].as_array().unwrap().iter().map(|g| {
            let mut g = g.clone();
            g["originalName"] = g["name"].clone();
            g
        }).collect()
    }

    const ADMIN_RIGHTS: &str = "\"canKickBan\": true,\n\t\t\t\"canAccessInventories\": true,\n\t\t\t\"canEditWorld\": true,\n\
        \t\t\t\"canEditBase\": true,\n\t\t\t\"canExtendBase\": true,";
    const ADMIN_CAPITALISED: &str = "\"CanKickBan\": true,\n\t\t\t\"CanAccessInventories\": true,\n\t\t\t\"CanEditWorld\": true,\n\
        \t\t\t\"CanEditBase\": true,\n\t\t\t\"CanExtendBase\": true,";
    /// What the game writes back for a group without its keys: canEditWorld on, every other right off.
    const GAME_DEFAULTS: &str = "\"canKickBan\": false,\n\t\t\t\"canAccessInventories\": false,\n\t\t\t\"canEditWorld\": true,\n\
        \t\t\t\"canEditBase\": false,\n\t\t\t\"canExtendBase\": false,";

    fn block(text: &str, group: &str) -> std::ops::Range<usize> {
        let start = text.find(&format!("\t\t{{\n\t\t\t\"name\": \"{group}\"")).unwrap();
        let end = start + text[start..].find("\t\t}").unwrap() + 3;
        let end = if text[end..].starts_with(",\n") { end + 2 } else { end };
        start..end
    }

    #[test]
    fn the_page_shows_what_a_save_writes_for_each_key_spelling() {
        let rights = |g: &Value| PERMISSIONS.iter().map(|(k, _, _)| g.get(*k).cloned().unwrap_or(Value::Null)).collect::<Vec<_>>();
        let capitalised = |g: &Value| g.as_object().unwrap().keys().any(|k| k.starts_with("Can"));
        // capitalised only (saved on the page by an older Kiln, server not started since): the page shows those values
        // under the game's keys, and the next save of the groups writes them there
        let only = GAME_FILE.replacen(ADMIN_RIGHTS, ADMIN_CAPITALISED, 1);
        let view = viewed_groups(&only);
        assert_eq!(rights(&view[0]), vec![json!(true); 5]);
        assert!(!capitalised(&view[0]), "{:?}", view[0]);
        let mut sent = view.clone();
        sent[1]["password"] = json!("fr2");
        let out = parsed(&apply_edit(&only, &json!({"userGroups": sent})).unwrap());
        assert_eq!(rights(&out["userGroups"][0]), rights(&view[0]), "a save writes what the page showed");
        assert!(!capitalised(&out["userGroups"][0]));
        assert_eq!(out["userGroups"][0]["futureRight"], true);
        // both (the game wrote its defaults at start, the capitalised keys still sit beside them, or the player fixed
        // the lowercase ones by hand): the game's keys win, on the page and in the file; the capitalised ones go
        let both = GAME_FILE.replacen(ADMIN_RIGHTS, &format!("{GAME_DEFAULTS}\n\t\t\t{ADMIN_CAPITALISED}"), 1);
        let view = viewed_groups(&both);
        let used = vec![json!(false), json!(false), json!(true), json!(false), json!(false)];
        assert_eq!(rights(&view[0]), used, "the page shows what the game uses");
        assert!(!capitalised(&view[0]));
        let mut sent = view.clone();
        sent[1]["password"] = json!("fr2");
        let text = apply_edit(&both, &json!({"userGroups": sent})).unwrap();
        assert_eq!(text, GAME_FILE.replacen(ADMIN_RIGHTS, GAME_DEFAULTS, 1).replace("\"fr\"", "\"fr2\""), "only the stale keys go");
        // a client that sends the rows exactly as the file has them (both spellings): the same
        let mut raw: Vec<Value> = parsed(&both)["userGroups"].as_array().unwrap().clone();
        for g in &mut raw {
            g["originalName"] = g["name"].clone();
        }
        assert_eq!(apply_edit(&both, &json!({"userGroups": raw})).unwrap(), GAME_FILE.replacen(ADMIN_RIGHTS, GAME_DEFAULTS, 1));
        // lowercase only: shown and kept as they are
        assert_eq!(rights(&viewed_groups(GAME_FILE)[0]), vec![json!(true); 5]);
        // neither (a group written by hand without rights): the page shows what the game uses then, and a save that
        // does not change them (the page sends only changes) writes nothing for them
        let none = GAME_FILE.replacen(&format!("{ADMIN_RIGHTS}\n\t\t\t"), "", 1);
        let view = viewed_groups(&none);
        assert_eq!(rights(&view[0]), used);
        let mut sent = view.clone();
        for g in &mut sent {
            g.as_object_mut().unwrap().retain(|k, _| k == "name" || k == "originalName");
        }
        sent[1]["password"] = json!("fr2");
        assert_eq!(apply_edit(&none, &json!({"userGroups": sent})).unwrap(), none.replace("\"fr\"", "\"fr2\""));
        // a save that is not about the groups never touches them, capitalised keys included
        let out = apply_edit(&only, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap();
        assert_eq!(out, only.replace("\"playerHealthFactor\": 1,", "\"playerHealthFactor\": 2,"));
    }

    #[test]
    fn crlf_bom_comments_and_a_missing_final_newline_stay() {
        let f = format!("\u{feff}{}", GAME_FILE.trim_end().replace("\t\"userGroups\"", "\t// the groups\n\t\"userGroups\"")
            .replace("\"slotCount\": 16,", "\"slotCount\": 16, /* max */").replace('\n', "\r\n"));
        let mut sent = viewed_groups(&f);
        sent[1]["password"] = json!("fr2");
        assert_eq!(apply_edit(&f, &json!({"userGroups": sent.clone()})).unwrap(), f.replace("\"fr\"", "\"fr2\""));
        assert_eq!(apply_edit(&f, &json!({"gameSettings": {"shroudTimeFactor": 2}})).unwrap(), f.replace("1.650000", "2"));
        // a new group: CRLF like the rest, the comments and the BOM stay, still no final newline
        sent.push(json!({"name": "New", "originalName": "", "password": "nw", "reservedSlots": 0}));
        let out = apply_edit(&f, &json!({"userGroups": sent})).unwrap();
        assert!(out.starts_with('\u{feff}') && out.contains("// the groups") && out.contains("/* max */") && out.ends_with('}'), "{out}");
        assert!(!out.replace("\r\n", "").contains('\n'), "{out:?}");
        assert_eq!(parsed(&out)["userGroups"][5]["canKickBan"], false);
    }

    #[test]
    fn numbers_strings_and_unknown_keys_stay_as_written() {
        let f = GAME_FILE.replace("\"Fury\"", "\"F\\u00fcry \\u2603\"")
            .replace("\t\"ip\"", "\t\"big\": 123456789012345678901234567890,\n\t\"tiny\": -1.0e-7,\n\t\"ip\"");
        // a value sent as it already is changes nothing, whatever its spelling in the file (4.000000, \u00fc)
        assert_eq!(apply_edit(&f, &json!({"gameSettings": {"playerStaminaFactor": 4, "shroudTimeFactor": 1.65}})).unwrap(), f);
        assert_eq!(apply_edit(&f, &json!({"name": "F\u{fc}ry \u{2603}", "slotCount": 16})).unwrap(), f);
        let mut sent = viewed_groups(&f);
        sent[4]["reservedSlots"] = json!(3);
        let out = apply_edit(&f, &json!({"userGroups": sent})).unwrap();
        let at = block(&f, "Builders").start;
        let mut want = f.clone();
        want.replace_range(at.., &f[at..].replacen("\"reservedSlots\": 1", "\"reservedSlots\": 3", 1));
        assert_eq!(out, want);
    }

    #[test]
    fn renamed_deleted_and_reordered_groups() {
        let mut sent = viewed_groups(GAME_FILE);
        sent[1]["name"] = json!("Pals");
        assert_eq!(apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap(), GAME_FILE.replace("\"Friend\"", "\"Pals\""));
        // Guest deleted: the file as if that block was cut out
        let mut sent = viewed_groups(GAME_FILE);
        sent.remove(2);
        let mut want = GAME_FILE.to_string();
        want.replace_range(block(GAME_FILE, "Guest"), "");
        assert_eq!(apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap(), want);
        // Friend and Guest swapped
        let mut sent = viewed_groups(GAME_FILE);
        sent.swap(1, 2);
        let out = parsed(&apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap());
        let old = parsed(GAME_FILE);
        assert_eq!(out["userGroups"][1], old["userGroups"][2]);
        assert_eq!(out["userGroups"][2], old["userGroups"][1]);
        // the first group (the one with an unknown key) deleted: every other group exactly as it was
        let mut sent = viewed_groups(GAME_FILE);
        sent.remove(0);
        let out = parsed(&apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap());
        assert_eq!(out["userGroups"].as_array().unwrap()[..], old["userGroups"].as_array().unwrap()[1..]);
    }

    #[test]
    fn two_groups_with_one_name_each_keep_their_own_values() {
        let f = GAME_FILE.replace("\"name\": \"Visitor\"", "\"name\": \"Guest\"");
        // the page refuses the duplicate name; after the second one is renamed each keeps its own password and rights,
        // even when the save carries only names (what the page now sends for a group it did not change)
        let mut sent = viewed_groups(&f);
        assert!(apply_edit(&f, &json!({"userGroups": sent.clone()})).is_err());
        for g in &mut sent {
            g.as_object_mut().unwrap().retain(|k, _| k == "name" || k == "originalName");
        }
        sent[3]["name"] = json!("Visitor");
        assert_eq!(apply_edit(&f, &json!({"userGroups": sent})).unwrap(), GAME_FILE);
    }

    #[test]
    fn an_unchanged_value_never_blocks_a_save_and_a_password_is_never_defaulted() {
        // a hand-edited password with a quote and more reserved slots than player slots: the game's business; a save
        // of another group still goes through and leaves them as they are
        let f = GAME_FILE.replace("\"password\": \"gu\"", "\"password\": \"g\\\"u\"").replace("\"slotCount\": 16", "\"slotCount\": 1")
            .replace("\"reservedSlots\": 2", "\"reservedSlots\": 5");
        let mut sent = viewed_groups(&f);
        sent[1]["password"] = json!("fr2");
        assert_eq!(apply_edit(&f, &json!({"userGroups": sent.clone()})).unwrap(), f.replace("\"fr\"", "\"fr2\""));
        // a changed value is still checked, and the message never repeats the password
        sent[2]["password"] = json!("ab\"cd");
        let e = apply_edit(&f, &json!({"userGroups": sent})).unwrap_err();
        assert!(e.message.contains("Guest") && !e.message.contains("ab\"cd"), "{}", e.message);
        // no password (or null) for an existing group: it keeps its own; a password that is not text is refused
        let mut sent = viewed_groups(GAME_FILE);
        sent[0].as_object_mut().unwrap().remove("password");
        sent[1]["password"] = Value::Null;
        assert_eq!(apply_edit(GAME_FILE, &json!({"userGroups": sent.clone()})).unwrap(), GAME_FILE);
        sent[1]["password"] = json!(4711);
        let e = apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap_err();
        assert!(e.message.contains("Friend") && !e.message.contains("4711"), "{}", e.message);
    }

    #[test]
    fn a_group_gone_from_the_file_since_the_page_read_it_is_not_made_up() {
        // the page read the file; then Friend was renamed by hand. The page's save (Friend unchanged, so name only)
        // would otherwise make a new Friend with an empty password: refused, the file stays
        let mut sent = viewed_groups(GAME_FILE);
        for g in &mut sent {
            g.as_object_mut().unwrap().retain(|k, _| k == "name" || k == "originalName");
        }
        sent[2]["name"] = json!("Guests");
        let now = GAME_FILE.replace("\"Friend\"", "\"Pals\"");
        let e = apply_edit(&now, &json!({"userGroups": sent.clone()})).unwrap_err();
        assert!(e.message.contains("Friend") && e.message.contains("open the page again"), "{}", e.message);
        // a group new on the page ("" or no originalName) is new, not missing
        sent.truncate(1);
        sent.push(json!({"name": "Late", "originalName": "", "password": "la"}));
        sent.push(json!({"name": "Later", "password": "lt"}));
        let out = parsed(&apply_edit(GAME_FILE, &json!({"userGroups": sent})).unwrap());
        assert_eq!(out["userGroups"][1]["canEditWorld"], false);
        assert_eq!(out["userGroups"][2]["reservedSlots"], 0);
    }

    #[test]
    fn zero_and_twenty_groups() {
        let none = GAME_FILE.replace(&GAME_FILE[block(GAME_FILE, "Admin").start..block(GAME_FILE, "Builders").end + 1], "");
        assert!(none.contains("\"userGroups\": [\n\t],"), "{none}");
        let out = apply_edit(&none, &json!({"userGroups": [{"name": "Admin", "originalName": "", "password": "a", "canKickBan": true}]})).unwrap();
        let at = none.find("\"userGroups\"").unwrap();
        assert_eq!(out[..at], none[..at]);
        assert_eq!(parsed(&out)["userGroups"], json!([{"name": "Admin", "password": "a", "canKickBan": true, "canAccessInventories": false,
            "canEditWorld": false, "canEditBase": false, "canExtendBase": false, "reservedSlots": 0}]));
        let b = &GAME_FILE[block(GAME_FILE, "Builders")];
        let many = GAME_FILE.replacen(b, &vec![b; 16].join(",\n"), 1);
        assert_eq!(parsed(&many)["userGroups"].as_array().unwrap().len(), 20);
        let e = apply_edit(&many, &json!({"userGroups": viewed_groups(&many)})).unwrap_err();
        assert!(e.message.contains("1 to 16"), "{}", e.message);
        assert_eq!(apply_edit(&many, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap(),
            many.replace("\"playerHealthFactor\": 1,", "\"playerHealthFactor\": 2,"));
    }

    #[test]
    fn a_malformed_or_ambiguous_file_is_never_written() {
        let dir = crate::library::TempDir::new(&std::env::temp_dir(), "kiln-settings-bad").unwrap();
        let path = dir.path().join(super::super::game::CONFIG);
        let listing = || {
            let mut v: Vec<String> = std::fs::read_dir(dir.path()).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
            v.sort();
            v
        };
        // cut off inside a password: refused with the place, the file and the folder as they were
        let cut = &GAME_FILE[..GAME_FILE.find("\"adm\"").unwrap() + 3];
        let cut = cut.replace("\"ad", "\"s3cr3t-pw");
        std::fs::write(&path, &cut).unwrap();
        let e = edit_file(&path, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap_err();
        assert_eq!(e.code, ErrorCode::Parse);
        assert!(e.message.contains(&path.display().to_string()) && !e.message.contains("s3cr3t"), "{}", e.message);
        assert_eq!(std::fs::read_to_string(&path).unwrap(), cut);
        assert_eq!(listing(), [super::super::game::CONFIG]);
        // a key written twice where the save would change it: the game reads one of them, Kiln cannot tell which, so
        // nothing is written and the message says where
        let twice = GAME_FILE.replace("\"password\": \"fr\",", "\"password\": \"fr\",\n\t\t\t\"password\": \"fr-old\",");
        std::fs::write(&path, &twice).unwrap();
        let mut sent = viewed_groups(&twice);
        sent[1]["password"] = json!("fr2");
        let e = edit_file(&path, &json!({"userGroups": sent})).unwrap_err();
        assert!(e.message.contains("password") && e.message.contains("twice") && !e.message.contains("fr-old"), "{}", e.message);
        assert_eq!(std::fs::read_to_string(&path).unwrap(), twice);
        // elsewhere in the file it is left alone
        edit_file(&path, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap();
        assert_eq!(std::fs::read_to_string(&path).unwrap(), twice.replace("\"playerHealthFactor\": 1,", "\"playerHealthFactor\": 2,"));
        assert_eq!(listing(), [super::super::game::CONFIG]);
    }

    #[cfg(unix)]
    #[test]
    fn a_write_keeps_the_files_permissions() {
        use std::os::unix::fs::PermissionsExt;
        let dir = crate::library::TempDir::new(&std::env::temp_dir(), "kiln-settings-mode").unwrap();
        let path = dir.path().join(super::super::game::CONFIG);
        std::fs::write(&path, GAME_FILE).unwrap();
        std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600)).unwrap();
        edit_file(&path, &json!({"gameSettings": {"playerHealthFactor": 2}})).unwrap();
        assert_eq!(std::fs::metadata(&path).unwrap().permissions().mode() & 0o777, 0o600);
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary file left");
    }

    #[test]
    fn a_start_moves_capitalised_only_rights_and_leaves_stale_ones_for_the_page() {
        let dir = crate::library::TempDir::new(&std::env::temp_dir(), "kiln-settings-repair").unwrap();
        let path = dir.path().join(super::super::game::CONFIG);
        let read = || std::fs::read_to_string(&path).unwrap();
        // capitalised only (saved on the page by an older Kiln, not started since): the keys get the game's names in
        // place, values as they were, every other byte as it was; the start's line names no group and no password
        let only = GAME_FILE.replacen(ADMIN_RIGHTS, ADMIN_CAPITALISED, 1);
        std::fs::write(&path, &only).unwrap();
        #[cfg(unix)]
        std::fs::set_permissions(&path, std::os::unix::fs::PermissionsExt::from_mode(0o640)).unwrap();
        let line = repair_legacy_rights(&path).unwrap();
        assert!(line.contains("(canKickBan, canAccessInventories, canEditWorld, canEditBase, canExtendBase)") && line.contains("1 of 5 groups")
            && !line.contains("Admin") && !line.contains("adm"), "{line}");
        assert_eq!(read(), GAME_FILE);
        #[cfg(unix)]
        assert_eq!(std::os::unix::fs::PermissionsExt::mode(&std::fs::metadata(&path).unwrap().permissions()) & 0o777, 0o640);
        assert_eq!(repair_legacy_rights(&path), None, "nothing left to move");
        assert_eq!(std::fs::read_dir(dir.path()).unwrap().count(), 1, "no temporary file left");
        // with a BOM and CRLF, and only some rights capitalised
        let some = format!("\u{feff}{}", GAME_FILE.replacen("\"canKickBan\": true", "\"CanKickBan\": true", 1).replace('\n', "\r\n"));
        std::fs::write(&path, &some).unwrap();
        assert!(repair_legacy_rights(&path).unwrap().contains("(canKickBan)"));
        assert_eq!(read(), format!("\u{feff}{}", GAME_FILE.replace('\n', "\r\n")));
        // both spellings: the game uses its own keys; the stale ones stay for the page to point at (its save drops them)
        let both = GAME_FILE.replacen(ADMIN_RIGHTS, &format!("{GAME_DEFAULTS}\n\t\t\t{ADMIN_CAPITALISED}"), 1);
        std::fs::write(&path, &both).unwrap();
        assert_eq!(repair_legacy_rights(&path), None);
        assert_eq!(read(), both);
        // a capitalised key written twice, or a file that does not parse: left to the game
        let twice = GAME_FILE.replacen("\"canKickBan\": true,", "\"CanKickBan\": true,\n\t\t\t\"CanKickBan\": false,", 1);
        for f in [twice.as_str(), &GAME_FILE[..200]] {
            std::fs::write(&path, f).unwrap();
            assert_eq!(repair_legacy_rights(&path), None);
            assert_eq!(read(), f);
        }
    }

    #[test]
    fn legacy_rights_count_groups_not_names() {
        let only = GAME_FILE.replacen(ADMIN_RIGHTS, ADMIN_CAPITALISED, 1);
        let both = only.replacen("\"canEditBase\": true,\n\t\t\t\"canExtendBase\": true,\n\t\t\t\"reservedSlots\": 1",
            "\"canEditBase\": true,\n\t\t\t\"canExtendBase\": true,\n\t\t\t\"CanEditBase\": false,\n\t\t\t\"reservedSlots\": 1", 1);
        assert_eq!(legacy_rights(&parsed(&both)), LegacyRights { groups: 5, affected: 2, only: 1, both: 1,
            rights: PERMISSIONS.iter().map(|(_, k, _)| k.to_string()).collect() });
        assert_eq!(legacy_rights(&parsed(GAME_FILE)), LegacyRights { groups: 5, ..Default::default() });
        assert_eq!(legacy_rights(&json!({})), LegacyRights::default());
    }

    #[test]
    fn server_creation_leaves_the_groups_alone() {
        let dir = crate::library::TempDir::new(&std::env::temp_dir(), "kiln-settings-create").unwrap();
        let path = dir.path().join(super::super::game::CONFIG);
        // the first file (a new server), then its name and port
        let first = super::super::game::default_config("Fury", 15637).unwrap();
        std::fs::write(&path, &first).unwrap();
        set_name_port(&path, "Fury 2", 15640).unwrap();
        assert_eq!(std::fs::read_to_string(&path).unwrap(), first.replace("\"Fury\"", "\"Fury 2\"").replace("15637", "15640"));
        // an existing file with an older Kiln's capitalised keys: creation does not migrate them (not asked)
        let only = GAME_FILE.replacen(ADMIN_RIGHTS, ADMIN_CAPITALISED, 1);
        std::fs::write(&path, &only).unwrap();
        set_name_port(&path, "Fury", 15640).unwrap();
        assert_eq!(std::fs::read_to_string(&path).unwrap(), only.replace("15637", "15640"));
    }
}
