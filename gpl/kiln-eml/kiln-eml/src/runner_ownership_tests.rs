// SPDX-License-Identifier: GPL-3.0-or-later
//! The runner's ownership gates on real archives: a valid KFC pair, its sealed backups, and output a real EML run
//! published (header, resource file, a new container). Each test names the gate it holds.

use std::rc::Rc;

use camino::{Utf8Path, Utf8PathBuf};
use kfc::{container::{KFCFile, KFCWriter}, guid::ContentHash, reflection::TypeRegistry};

use super::*;

const ARCHIVES: [&str; 2] = ["enshrouded.kfc", "enshrouded.kfc_resources"];

/// A game folder with a valid KFC pair (version "fixture") and kiln-eml's type cache, and an EML mod outside it whose
/// Lua creates content (`lua`): a run publishes for real.
pub(crate) struct Game { pub(crate) root: Utf8PathBuf, pub(crate) cfg: RunConfig, pub(crate) vanilla: Vec<Vec<u8>> }

impl Game {
    pub(crate) fn new(tag: &str, lua: &str) -> Self {
        let root = Utf8PathBuf::from_path_buf(std::env::temp_dir()).unwrap()
            .join(format!("kiln-eml-owner-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let game = root.join("game");
        std::fs::create_dir_all(game.join("kiln/eml/cache")).unwrap();
        for name in ARCHIVES { std::fs::File::create(game.join(name)).unwrap(); }
        let mut writer = KFCWriter::<Rc<KFCFile>, _>::new(game.as_std_path(), "enshrouded", Rc::new(TypeRegistry::default()), "fixture").unwrap();
        writer.write_content(&ContentHash::from_data(b"vanilla blob"), b"vanilla blob").unwrap();
        writer.finalize().unwrap();
        let mut types = TypeRegistry::default();
        types.version = "fixture".into();
        std::fs::write(game.join("kiln/eml/cache/enshrouded-types.json"), serde_json::to_vec(&types).unwrap()).unwrap();
        let module = root.join("mods/a");
        std::fs::create_dir_all(module.join("src")).unwrap();
        std::fs::write(module.join("mod.json"), r#"{"id":"a","name":"a","version":"1.0.0","capabilities":["patch"]}"#).unwrap();
        std::fs::write(module.join("src/mod.lua"), lua).unwrap();
        let vanilla = ARCHIVES.iter().map(|n| std::fs::read(game.join(n)).unwrap()).collect();
        let cfg = RunConfig { game_dir: game.clone(), file_name: Some("enshrouded".into()), cache_dir: game.join("kiln/eml/cache"), patch: true, ..Default::default() };
        Self { root, cfg, vanilla }
    }
    pub(crate) fn game(&self) -> &Utf8Path { &self.cfg.game_dir }
    fn with_mod(&self) -> Outcome {
        let candidates = vec![crate::discover::Candidate { path: self.root.join("mods/a"), source: "test".into(), enabled: true }];
        let (mods, entries) = crate::discover::resolve(&candidates);
        run(&self.cfg, mods, entries)
    }
    fn without_mods(&self) -> Outcome { run(&self.cfg, Vec::new(), Vec::new()) }
    pub(crate) fn archives(&self) -> Vec<Vec<u8>> { ARCHIVES.iter().map(|n| std::fs::read(self.game().join(n)).unwrap()).collect() }
    fn receipt(&self) -> Utf8PathBuf { self.game().join("kiln/eml/ownership/enshrouded.json") }
    /// The state an earlier kiln-eml (no receipts) left after a patch run: its output, sealed backups and change cache.
    fn as_released_before_receipts(&self) {
        std::fs::remove_file(self.receipt()).unwrap();
        let path = self.cfg.cache_dir.join("files.json");
        let mut cache: serde_json::Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
        cache.as_object_mut().unwrap().remove("owner");
        cache["build_id"] = format!("pre-receipt-{}", cache["build_id"].as_str().unwrap()).into();
        std::fs::write(path, serde_json::to_vec(&cache).unwrap()).unwrap();
    }
    /// The same archives and backups, but nothing that proves who wrote them: another loader built on the shared backup.
    pub(crate) fn as_written_by_another_loader(&self) {
        std::fs::remove_file(self.receipt()).unwrap();
        std::fs::remove_file(self.cfg.cache_dir.join("files.json")).unwrap();
    }
}

impl Drop for Game {
    fn drop(&mut self) {
        // A run keeps the install lock; the test gate creates no process while it is kept (release_game_lock).
        release_game_lock(&self.cfg.game_dir);
        let _ = std::fs::remove_dir_all(&self.root);
    }
}

#[test]
fn idle_reports_unrecorded_recovery_paths_and_their_sizes() {
    let g = Game::new("unrecorded-recovery", "");
    let stage = format!(".kiln-eml-stage-{}", "0f1e2d3c-4b5a-6978-8796-a5b4c3d2e1f0");
    std::fs::create_dir(g.game().join(&stage)).unwrap();
    std::fs::write(g.game().join(&stage).join("notes.txt"), b"1234567").unwrap();
    let temp = format!("enshrouded.kfc_resources.kiln-{}", "0f1e2d3c-4b5a-6978-8796-a5b4c3d2e1f0");
    std::fs::write(g.game().join(&temp), b"12345").unwrap();
    let out = g.without_mods();
    let reason = out.reason.as_deref().unwrap_or("");
    assert!(reason.contains(&stage) && reason.contains("notes.txt") && reason.contains("7 bytes") && reason.contains(&temp) && reason.contains("5 bytes"), "unrecorded recovery space was not reported: {out:?}");
    assert_eq!(std::fs::read(g.game().join(&temp)).unwrap(), b"12345");
}

// The identity token mod-loader-lua's FileIdentity writes into a bound cleanup record (unix: device and inode).
#[cfg(unix)]
fn identity_token(path: &Utf8Path) -> String {
    use std::os::unix::fs::MetadataExt;
    let m = std::fs::metadata(path).unwrap();
    format!("unix:{:x}:{:x}", m.dev(), m.ino())
}

#[cfg(unix)]
#[test]
fn a_foreign_child_of_a_recorded_stage_is_retained_and_reported() {
    let g = Game::new("recorded-foreign", "");
    let id = "0f1e2d3c-4b5a-6978-8796-a5b4c3d2e1f0";
    let name = format!(".kiln-eml-stage-{id}");
    let stage = g.game().join(&name);
    std::fs::create_dir(&stage).unwrap();
    std::fs::write(stage.join("enshrouded.kfc_resources"), b"staged").unwrap();
    std::fs::write(stage.join("notes.txt"), b"keep these").unwrap();
    let ownership = g.game().join("kiln/eml/ownership");
    std::fs::create_dir_all(&ownership).unwrap();
    let record = ownership.join(format!("cleanup-{id}.json"));
    // a bound (format 2) record, as create_writer leaves it when a run dies after staging
    let proof = serde_json::json!({"format":2,"stem":"enshrouded","name":name,
        "root":identity_token(g.game()),"stage":identity_token(&stage)});
    std::fs::write(&record, serde_json::to_vec(&proof).unwrap()).unwrap();
    let out = g.without_mods();
    assert!(!stage.join("enshrouded.kfc_resources").exists() && !record.exists());
    assert_eq!(std::fs::read(stage.join("notes.txt")).unwrap(), b"keep these");
    let reason = out.reason.as_deref().unwrap_or("");
    assert!(reason.contains("notes.txt") && reason.contains("10 bytes"), "foreign child not reported: {out:?}");
}

// dev.29 wrote unbound (format 1) records. Such a record is no proof that the folder at its path is the one it was
// written for, so recovery keeps the folder and the record and reports them with a reason code.
#[test]
fn an_unbound_stage_record_keeps_its_folder_and_reports_a_reason_code() {
    let g = Game::new("unbound-stage", "");
    let id = "1f1e2d3c-4b5a-6978-8796-a5b4c3d2e1f0";
    let name = format!(".kiln-eml-stage-{id}");
    let stage = g.game().join(&name);
    std::fs::create_dir(&stage).unwrap();
    std::fs::write(stage.join("enshrouded.kfc_resources"), b"staged").unwrap();
    let ownership = g.game().join("kiln/eml/ownership");
    std::fs::create_dir_all(&ownership).unwrap();
    let record = ownership.join(format!("cleanup-{id}.json"));
    std::fs::write(&record, serde_json::to_vec(&serde_json::json!({"format":1,"stem":"enshrouded","name":name})).unwrap()).unwrap();
    for _ in 0..2 {
        let out = g.without_mods();
        assert_eq!(std::fs::read(stage.join("enshrouded.kfc_resources")).unwrap(), b"staged");
        assert!(record.exists(), "the unbound record is kept");
        let reason = out.reason.as_deref().unwrap_or("");
        assert!(reason.contains(&format!("[eml-cleanup-unbound] {name}")), "no reason code for the kept folder: {out:?}");
    }
}

pub(crate) const CONTENT: &str = r#"game.assets.create_content(buffer.wrap("kiln fixture content"))"#;

/// A real EML publication: archives patched, backups sealed, receipt and change cache written.
pub(crate) fn published(tag: &str, lua: &str) -> Game {
    let g = Game::new(tag, lua);
    let out = g.with_mod();
    assert_eq!((out.phase, out.error.as_deref()), (Phase::Done, None), "{out:?}");
    assert_ne!(g.archives(), g.vanilla, "the run published");
    assert!(g.receipt().exists() && g.cfg.cache_dir.join("files.json").exists());
    for backup in ["enshrouded.kfc.bak", "enshrouded.kfc_resources.bak", "enshrouded.kfc.bak.integrity"] {
        assert!(g.game().join(backup).exists(), "{backup}");
    }
    g
}

fn saved_container(g: &Game, name: &str) -> Utf8PathBuf {
    let folders = std::fs::read_dir(g.game().join("kiln/eml/displaced")).unwrap();
    let files: Vec<_> = folders.flatten().map(|e| Utf8PathBuf::from_path_buf(e.path()).unwrap().join(name)).filter(|p| p.is_file()).collect();
    assert_eq!(files.len(), 1, "exactly one saved original of {name}");
    files[0].clone()
}

#[test]
fn publication_displaces_unproven_content_and_padding_without_blocking_the_patch() {
    for (tag, existing) in [("foreign-content", b"player content".as_slice()), ("foreign-padding", b"".as_slice())] {
        let g = Game::new(tag, CONTENT);
        let name = "enshrouded_001.dat";
        std::fs::write(g.game().join(name), existing).unwrap();
        let out = g.with_mod();
        assert_eq!(out.phase, Phase::Done, "unproven collision blocked upgrade: {out:?}");
        let saved = saved_container(&g, name);
        assert_eq!(std::fs::read(&saved).unwrap(), existing);
        let reason = out.reason.as_deref().unwrap_or("");
        assert!(reason.contains(name) && reason.contains(&format!("{} bytes", existing.len())) && reason.contains("kiln/eml/displaced/"), "displacement not reported: {out:?}");
        assert!(g.receipt().exists());
        assert!(g.without_mods().restored);
        assert_eq!(std::fs::read(&saved).unwrap(), existing, "restore never deletes the saved original");
        let later = g.without_mods();
        let reason = later.reason.as_deref().unwrap_or("");
        assert!(reason.contains("kiln/eml/displaced/") && !reason.contains("Archive containers moved aside:"), "later start must name the folder, not repeat this-start moves: {later:?}");
        std::fs::remove_dir_all(saved.parent().unwrap()).unwrap();
        let later = g.without_mods();
        assert!(!later.reason.as_deref().unwrap_or("").contains("kiln/eml/displaced/"), "removed folder must stop being reported");
    }
    let g = published("edited-owned-container", CONTENT);
    let name = "enshrouded_001.dat";
    std::fs::write(g.game().join(name), b"changed by player").unwrap();
    std::fs::write(g.root.join("mods/a/src/mod.lua"), r#"game.assets.create_content(buffer.wrap("different patch"))"#).unwrap();
    let out = g.with_mod();
    assert_eq!(out.phase, Phase::Done, "{out:?}");
    assert_eq!(std::fs::read(saved_container(&g, name)).unwrap(), b"changed by player");
}

// F1: dev.21 to dev.23 published without receipts. Their change cache names the output exactly: switching EML mods
// off after the update must restore it, as those releases did.
#[test]
fn output_of_a_release_without_receipts_is_restored_when_eml_mods_are_switched_off() {
    let g = published("legacy", CONTENT);
    let added = g.game().join("enshrouded_001.dat");
    assert!(added.metadata().unwrap().len() > 0, "the run added a content container");
    g.as_released_before_receipts();
    let out = g.without_mods();
    assert_eq!((out.phase, out.restored, out.reason.as_deref()), (Phase::Idle, true, None), "{out:?}");
    assert_eq!(g.archives(), g.vanilla);
    assert!(!added.exists(), "the container that release added, proven by its cache, goes too");
    assert!(g.game().join("enshrouded_000.dat").exists());
}

// F1: the adoption needs exact proof. A cache naming other bytes (here: the live header changed after it was saved)
// is none; the data is kept and the reason says what the player can do.
#[test]
fn a_change_cache_that_names_other_bytes_proves_nothing_and_says_so() {
    let g = published("legacy-changed", CONTENT);
    g.as_released_before_receipts();
    let header = g.game().join("enshrouded.kfc");
    let mut bytes = std::fs::read(&header).unwrap();
    let last = bytes.len() - 1;
    bytes[last] ^= 1; // same length: only the content can tell
    std::fs::write(&header, &bytes).unwrap();
    let out = g.without_mods();
    assert_eq!((out.phase, out.restored), (Phase::Idle, false));
    assert_eq!(std::fs::read(&header).unwrap(), bytes);
    let reason = out.reason.expect("a reason");
    assert!(reason.contains("cannot prove") && reason.contains("enable any EML mod for one start") && reason.contains("Verify integrity"), "{reason}");
    assert!(!g.receipt().exists(), "no receipt for unproven data");
}

// F1: after the update with EML mods still on, the first start adopts the old output before it publishes (so its
// publication has a previous generation to fall back on), publishes, and a later start without EML mods restores.
#[test]
fn output_of_a_release_without_receipts_is_adopted_before_the_first_patch() {
    let g = published("legacy-on", CONTENT);
    g.as_released_before_receipts();
    let out = g.with_mod();
    assert_eq!((out.phase, out.error.as_deref()), (Phase::Done, None), "{out:?}");
    let receipt: serde_json::Value = serde_json::from_slice(&std::fs::read(g.receipt()).unwrap()).unwrap();
    assert!(receipt.get("previous").is_none(), "a completed publication keeps one generation: {receipt}");
    let out = g.without_mods();
    assert_eq!((out.phase, out.restored), (Phase::Idle, true), "{out:?}");
    assert_eq!(g.archives(), g.vanilla);
}

// F8, gate in the idle branch: a complete, restorable set another loader built on the shared backup (valid KFC pair,
// valid sealed backups, no receipt, no cache) is left exactly as it is.
#[test]
fn no_mods_leaves_a_restorable_set_written_by_another_loader() {
    let g = published("foreign-idle", CONTENT);
    g.as_written_by_another_loader();
    let live = g.archives();
    let out = g.without_mods();
    assert_eq!((out.phase, out.restored), (Phase::Idle, false));
    assert!(out.reason.as_deref().is_some_and(|r| r.contains("no ownership receipt")), "{out:?}");
    assert_eq!(g.archives(), live);
}

// F8, gate when every mod was dropped (here: its entry module is gone by the time the run reads it).
#[test]
fn all_mods_dropped_leaves_a_restorable_set_written_by_another_loader() {
    let g = published("foreign-dropped", CONTENT);
    g.as_written_by_another_loader();
    let live = g.archives();
    let candidates = vec![crate::discover::Candidate { path: g.root.join("mods/a"), source: "test".into(), enabled: true }];
    let (mods, entries) = crate::discover::resolve(&candidates);
    std::fs::remove_dir_all(g.root.join("mods/a/src")).unwrap();
    let out = run(&g.cfg, mods, entries);
    assert_eq!((out.phase, out.restored), (Phase::Idle, false), "{out:?}");
    assert_eq!(g.archives(), live);
    // R3: this idle branch says why it left the data too
    assert!(out.reason.as_deref().is_some_and(|r| r.contains("no ownership receipt")), "{out:?}");
}

// F8, gate on the failed path: a run that fails without naming a mod (a game input changed while it ran) restores
// only provable output.
fn fail_without_naming_a_mod(g: &mut Game) -> Outcome {
    std::fs::write(g.root.join("mods/a/mod.json"), r#"{"id":"a","name":"a","version":"1.0.0","capabilities":["patch","export"]}"#).unwrap();
    std::fs::write(g.root.join("mods/a/src/mod.lua"), r#"io.export("eml.json", "{}")"#).unwrap();
    g.cfg.export = true;
    g.cfg.export_dir = Some(g.game().as_std_path().to_owned());
    let out = g.with_mod();
    let _ = std::fs::remove_file(g.game().join("eml.json"));
    out
}

#[test]
fn a_failed_run_leaves_a_restorable_set_written_by_another_loader() {
    let mut g = published("foreign-failed", CONTENT);
    g.as_written_by_another_loader();
    let live = g.archives();
    let out = fail_without_naming_a_mod(&mut g);
    assert_eq!((out.phase, out.restored), (Phase::Failed, false), "{out:?}");
    assert!(out.error.as_deref().is_some_and(|e| e.contains("Game inputs changed")), "{out:?}");
    assert_eq!(g.archives(), live);
    // the same failure over EML's own output does restore it (the gate is ownership, not the failure)
    let mut g = published("owned-failed", CONTENT);
    let out = fail_without_naming_a_mod(&mut g);
    assert_eq!((out.phase, out.restored), (Phase::Failed, true), "{out:?}");
    assert_eq!(g.archives(), g.vanilla);
}

// F1: only a cache that is the record of a patch run of this stem, naming the output by content, is proof.
#[test]
fn an_earlier_cache_proves_only_a_patch_run_of_this_stem_that_read_the_output() {
    type Edit = fn(&mut serde_json::Value, &str);
    let cases: [(&str, Edit, &str); 4] = [
        ("header recorded by stamp only", |v, game| {
            let header = format!("{game}/enshrouded.kfc");
            v["unread"] = serde_json::json!([header]);
        }, "change stamp only"),
        ("not a patch run", |v, _| { let id = v["build_id"].as_str().unwrap().replace("patch: true", "patch: false"); v["build_id"] = id.into(); }, "completed EML patch run"),
        ("another stem", |v, _| { let id = v["build_id"].as_str().unwrap().replace("enshrouded|", "enshrouded_server|"); v["build_id"] = id.into(); }, "completed EML patch run"),
        ("an empty build id (a run whose snapshot failed)", |v, _| v["build_id"] = "".into(), "completed EML patch run"),
    ];
    for (what, edit, why) in cases {
        let g = published(&format!("legacy-{}", what.split(' ').next().unwrap()), CONTENT);
        g.as_released_before_receipts();
        let cache = g.cfg.cache_dir.join("files.json");
        let mut value: serde_json::Value = serde_json::from_slice(&std::fs::read(&cache).unwrap()).unwrap();
        edit(&mut value, g.game().as_str());
        std::fs::write(&cache, serde_json::to_vec(&value).unwrap()).unwrap();
        let live = g.archives();
        let out = g.without_mods();
        assert_eq!((out.phase, out.restored), (Phase::Idle, false), "{what}");
        assert!(out.reason.as_deref().is_some_and(|r| r.contains(why)), "{what}: {:?}", out.reason);
        assert_eq!(g.archives(), live, "{what}");
        assert!(!g.receipt().exists(), "{what}");
    }
}

/// ShroudForge's state after it prepared its asset mods for this target (asset-preparation.schema.json).
fn sf_applied(g: &Game, mods: serde_json::Value) -> Utf8PathBuf {
    let state = g.game().join("shroudforge/state.json");
    std::fs::create_dir_all(g.game().join("shroudforge/config")).unwrap();
    std::fs::write(&state, serde_json::to_vec(&serde_json::json!({"schemaVersion":1,"assets":{"schemaVersion":1,
        "status":"applied","phase":"startup","target":"enshrouded","fingerprint":"a".repeat(64),"completedAt":42,"mods":mods}})).unwrap()).unwrap();
    state
}

// kiln-eml publishes only in a start where ShroudForge does not run (hosted SF reserves the writer and kiln-eml stands
// aside). If SF's state still says it prepared asset mods in an earlier start, this start's data drops them: the state
// names them and says why.
#[test]
fn publishing_over_shroudforge_asset_mods_names_the_ones_this_start_lacks() {
    let g = published("sf-displaced", CONTENT);
    let state = sf_applied(&g, serde_json::json!([{"id":"better-chests","version":"1.2.0"},{"id":"unlock-blueprints","version":"0.4.1"}]));
    // a changed EML mod: this start publishes over what SF prepared
    std::fs::write(g.root.join("mods/a/src/mod.lua"), r#"game.assets.create_content(buffer.wrap("another content"))"#).unwrap();
    let out = g.with_mod();
    assert_eq!((out.phase, out.error.as_deref()), (Phase::Done, None), "{out:?}");
    let reason = out.reason.as_deref().unwrap_or_default();
    assert!(reason.contains("better-chests 1.2.0") && reason.contains("unlock-blueprints 0.4.1"), "{reason:?}");
    assert!(reason.contains("ShroudForge did not run this start") && reason.contains("prepares them again the next time it runs"), "{reason:?}");
    assert!(!reason.contains("every start") && !reason.contains("rewrites"), "{reason:?}");
    let json = serde_json::to_value(&out).unwrap();
    assert_eq!(json["sfDisplaced"], serde_json::json!(["better-chests 1.2.0", "unlock-blueprints 0.4.1"]));
    let sf: serde_json::Value = serde_json::from_slice(&std::fs::read(&state).unwrap()).unwrap();
    assert_eq!(sf["assets"]["status"], "failed", "SF prepares again next start");
    // nothing to name: an SF state with no asset mods, and a start that publishes nothing new
    let g = published("sf-none", CONTENT);
    sf_applied(&g, serde_json::json!([]));
    std::fs::write(g.root.join("mods/a/src/mod.lua"), r#"game.assets.create_content(buffer.wrap("another content"))"#).unwrap();
    let out = g.with_mod();
    assert_eq!((out.phase, out.reason.as_deref()), (Phase::Done, None), "{out:?}");
    assert!(serde_json::to_value(&out).unwrap().get("sfDisplaced").is_none());
    let unchanged = g.with_mod();
    assert_eq!((unchanged.phase, unchanged.cached, unchanged.reason.as_deref()), (Phase::Done, true, None), "{unchanged:?}");
}

/// CRC-64/ECMA-182 (the change cache's content fingerprint, mod-loader-lua cache/prints.rs), bit by bit.
fn crc64(bytes: &[u8]) -> u64 {
    let mut crc = 0u64;
    for &byte in bytes {
        crc ^= u64::from(byte) << 56;
        for _ in 0..8 { crc = if crc & (1 << 63) != 0 { (crc << 1) ^ 0x42F0_E1EB_A9EA_3693 } else { crc << 1 }; }
    }
    crc
}

#[test]
fn the_test_crc64_is_the_change_cache_s() {
    assert_eq!(crc64(b"123456789"), 0x6C40_DF5F_0B49_7347, "the catalogued check value of CRC-64/ECMA-182");
}

// R1: adoption lists only the containers the adopted header references. A container file above them (a leftover of a
// bigger earlier output, or a player's own) that the old cache happens to name by content is not that run's output.
#[test]
fn adoption_lists_only_the_containers_the_adopted_header_references() {
    let g = Game::new("legacy-extra", CONTENT);
    let extra = g.game().join("enshrouded_009.dat");
    std::fs::write(&extra, "not written by that run").unwrap();
    let out = g.with_mod();
    assert_eq!(out.phase, Phase::Done, "{out:?}");
    g.as_released_before_receipts();
    // The old cache names it by content. Whether the run read it or recorded it by its change stamp depends only on
    // whether it was written in the last 3 s (the cache's racy window), which a loaded machine decides: so the entry
    // is made a content entry here (length and last-write time as recorded, the CRC-64 of its bytes, not unread).
    let path = g.cfg.cache_dir.join("files.json");
    let mut cache: serde_json::Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
    let entry = cache["files"].get_mut(extra.as_str()).expect("the old cache names it");
    entry[2] = crc64(&std::fs::read(&extra).unwrap()).into();
    // (`get_mut`, not indexing: indexing a missing key would write "unread": null, which the cache cannot read)
    if let Some(unread) = cache.get_mut("unread").and_then(|u| u.as_array_mut()) { unread.retain(|p| p != extra.as_str()); }
    std::fs::write(&path, serde_json::to_vec(&cache).unwrap()).unwrap();
    let out = g.without_mods();
    assert_eq!((out.phase, out.restored), (Phase::Idle, true), "{out:?}");
    assert_eq!(std::fs::read(&extra).unwrap(), b"not written by that run", "a file that run did not write stays");
    assert!(!g.game().join("enshrouded_001.dat").exists(), "the container it wrote goes");
}

/// The reported client layout: 55 vanilla containers; EML appends content at 055 and pads through 063.
fn legacy_client(tag: &str, cache: bool, updated: bool) -> Game {
    use kfc::container::KFCWriteOptions;
    let mut g = Game::new(tag, CONTENT);
    let mut writer = KFCWriter::<Rc<KFCFile>, _>::new_with_options(g.game().as_std_path(), "enshrouded", Rc::new(TypeRegistry::default()), "fixture",
        KFCWriteOptions { max_container_size: 1, overwrite_containers: true, truncate_containers: true, ..Default::default() }).unwrap();
    for i in 0..55 {
        let blob = format!("vanilla {i}");
        writer.write_content(&ContentHash::from_data(blob.as_bytes()), blob.as_bytes()).unwrap();
    }
    writer.finalize().unwrap();
    // KFCHeader: 16 fixed bytes, then version and container KFCLocation pairs (u32 offset, u32 count).
    // The game has 55, not the writer's power-of-two padding. All content entries reference only indices 000..054.
    let mut vanilla_header = std::fs::read(g.game().join("enshrouded.kfc")).unwrap();
    vanilla_header[28..32].copy_from_slice(&55u32.to_le_bytes());
    std::fs::write(g.game().join("enshrouded.kfc"), &vanilla_header).unwrap();
    let vanilla_resources = std::fs::read(g.game().join("enshrouded.kfc_resources")).unwrap();
    for i in 55..64 { std::fs::remove_file(g.game().join(format!("enshrouded_{i:03}.dat"))).unwrap(); }
    assert_eq!(KFCFile::from_path(g.game().join("enshrouded.kfc"), false).unwrap().containers().len(), 55);
    assert_eq!(g.with_mod().phase, Phase::Done);
    g.as_released_before_receipts();
    if !cache { std::fs::remove_file(g.cfg.cache_dir.join("files.json")).unwrap(); }
    if updated {
        let version = vanilla_header.windows(7).position(|w| w == b"fixture").unwrap();
        vanilla_header[version..version + 7].copy_from_slice(b"updated");
        std::fs::write(g.game().join("enshrouded.kfc"), vanilla_header).unwrap();
        std::fs::write(g.game().join("enshrouded.kfc_resources"), vanilla_resources).unwrap();
    }
    g.vanilla = g.archives();
    g
}

#[test]
fn idle_names_all_nine_retained_legacy_containers_with_or_without_a_game_update() {
    for updated in [false, true] {
        for cache in [false, true] {
            let g = legacy_client(&format!("client-idle-{updated}-{cache}"), cache, updated);
            let extra: Vec<_> = (55..64).map(|i| {
                let name = format!("enshrouded_{i:03}.dat");
                let bytes = std::fs::read(g.game().join(&name)).unwrap();
                (name, bytes)
            }).collect();
            let out = g.without_mods();
            if cache && !updated {
                assert!(out.restored, "proven legacy output restores: {out:?}");
                assert!(extra.iter().all(|(n, _)| !g.game().join(n).exists()));
            } else {
                assert!(!out.restored);
                for (name, bytes) in extra {
                    assert_eq!(std::fs::read(g.game().join(&name)).unwrap(), bytes);
                    assert!(out.reason.as_deref().is_some_and(|r| r.contains(&name)), "retained file {name} was not reported: {out:?}");
                }
                assert_eq!(g.archives(), g.vanilla);
            }
        }
    }
}

#[test]
fn idle_reports_extra_containers_even_when_archives_are_vanilla_or_no_backup_exists() {
    for backup in [false, true] {
        let g = published(&format!("idle-vanilla-extra-{backup}"), CONTENT);
        assert!(g.without_mods().restored);
        let extra = g.game().join("enshrouded_009.dat");
        std::fs::write(&extra, b"player recovery data").unwrap();
        if !backup { std::fs::remove_file(g.game().join("enshrouded.kfc.bak")).unwrap(); }
        let out = g.without_mods();
        assert_eq!(out.phase, Phase::Idle);
        assert!(!out.restored);
        assert!(out.reason.as_deref().is_some_and(|r| r.contains("enshrouded_009.dat")), "{out:?}");
        assert_eq!(std::fs::read(&extra).unwrap(), b"player recovery data");
    }
}

#[test]
fn enabled_mod_preserves_all_nine_legacy_containers_and_patches_after_update() {
    for updated in [false, true] {
        for cache in [false, true] {
            let g = legacy_client(&format!("client-on-{updated}-{cache}"), cache, updated);
            if updated {
                let mut types = TypeRegistry::default();
                types.version = "updated".into();
                std::fs::write(g.cfg.cache_dir.join("enshrouded-types.json"), serde_json::to_vec(&types).unwrap()).unwrap();
            }
            let extra: Vec<_> = (55..64).map(|i| {
                let name = format!("enshrouded_{i:03}.dat");
                let bytes = std::fs::read(g.game().join(&name)).unwrap();
                (name, bytes)
            }).collect();
            let out = g.with_mod();
            assert_eq!(out.phase, Phase::Done, "legacy upgrade blocked: {out:?}");
            assert!(!out.cached, "the changed release runs a real publication: {out:?}");
            assert!(g.receipt().exists());
            if cache && !updated {
                assert!(!g.game().join("kiln/eml/displaced").exists(), "content-proven legacy output is replaced in place");
            } else {
                for (name, bytes) in &extra {
                    assert_eq!(std::fs::read(saved_container(&g, name)).unwrap(), *bytes);
                    assert!(out.reason.as_deref().is_some_and(|r| r.contains(name) && r.contains(&format!("{} bytes", bytes.len()))), "{out:?}");
                }
            }
            assert!(g.without_mods().restored);
            for (name, bytes) in extra {
                assert!(!g.game().join(&name).exists());
                if !cache || updated { assert_eq!(std::fs::read(saved_container(&g, &name)).unwrap(), bytes); }
            }
        }
    }
}

// R2: after a game update the backup is of the earlier build. The game data is not compared with it and nothing is
// claimed about it: no reason (Steam's verify could not clear it anyway), one info line, `staleBackup` for the banner.
#[test]
fn a_backup_of_an_earlier_game_build_is_not_reported_as_unproven_data() {
    let g = published("stale-backup", CONTENT);
    assert!(g.without_mods().restored, "EML switched off once: vanilla data, backups and receipt stay");
    // Steam updates the game: new vanilla files of another build
    for entry in std::fs::read_dir(g.game()).unwrap().flatten() {
        if entry.file_name().to_string_lossy().ends_with(".dat") { std::fs::remove_file(entry.path()).unwrap(); }
    }
    for name in ARCHIVES { std::fs::File::create(g.game().join(name)).unwrap(); }
    let mut update = KFCWriter::<Rc<KFCFile>, _>::new(g.game().as_std_path(), "enshrouded", Rc::new(TypeRegistry::default()), "fixture 2").unwrap();
    update.write_content(&ContentHash::from_data(b"updated blob"), b"updated blob").unwrap();
    update.finalize().unwrap();
    let live = g.archives();
    for _ in 0..2 {
        let out = g.without_mods();
        assert_eq!((out.phase, out.restored, out.reason.as_deref()), (Phase::Idle, false, None), "{out:?}");
        assert_eq!(serde_json::to_value(&out).unwrap()["staleBackup"], true);
        assert_eq!(g.archives(), live);
    }
    // the next start with an EML mod makes a backup of the new build and patches from it (the fixture has no exe to read
    // the new build's types from: give it their cache, as the exe of a real update would)
    let mut types = TypeRegistry::default();
    types.version = "fixture 2".into();
    std::fs::write(g.cfg.cache_dir.join("enshrouded-types.json"), serde_json::to_vec(&types).unwrap()).unwrap();
    let out = g.with_mod();
    assert_eq!((out.phase, out.error.as_deref()), (Phase::Done, None), "{out:?}");
    assert_eq!(std::fs::read(g.game().join("enshrouded.kfc.bak")).unwrap(), live[0]);
}

#[test]
fn runtime_package_never_applies_data_without_shroudforge() {
    for cap in ["runtime", "runtime-register-dll"] {
        let g = Game::new(&format!("runtime-whole-{cap}"), CONTENT);
        std::fs::write(g.root.join("mods/a/mod.json"), format!(r#"{{"id":"a","name":"a","version":"1.0.0","capabilities":["patch","{cap}"]}}"#)).unwrap();
        let out = g.with_mod();
        assert_eq!(out.mods[0].state, "skipped", "{out:?}");
        assert!(out.mods[0].reason.as_deref().unwrap().contains("needs ShroudForge's runtime"));
        assert_eq!(g.archives(), g.vanilla, "runtime package applied data");
    }
}

#[test]
fn unavailable_runtime_does_not_stop_patch_only_packages() {
    let g = Game::new("runtime-and-patch", "error('runtime package must not run')");
    std::fs::write(g.root.join("mods/a/mod.json"), r#"{"id":"a","name":"a","version":"1.0.0","capabilities":["patch","runtime-register-dll"]}"#).unwrap();
    let b = g.root.join("mods/b");
    std::fs::create_dir_all(b.join("src")).unwrap();
    std::fs::write(b.join("mod.json"), r#"{"id":"b","name":"b","version":"1.0.0","capabilities":["patch"]}"#).unwrap();
    std::fs::write(b.join("src/mod.lua"), CONTENT).unwrap();
    std::fs::create_dir_all(g.game().join("kiln/state")).unwrap();
    std::fs::write(g.game().join("kiln/state/shroudforge.json"), serde_json::json!({"pid":std::process::id(),"reason":"runtime DLL cannot be loaded"}).to_string()).unwrap();
    let candidates = ["a", "b"].map(|id| crate::discover::Candidate { path: g.root.join(format!("mods/{id}")), source: "test".into(), enabled: true });
    let (mods, entries) = crate::discover::resolve(&candidates);
    let out = run(&g.cfg, mods, entries);
    assert_eq!(out.mods[0].state, "skipped");
    assert!(out.mods[0].reason.as_deref().unwrap().contains("runtime DLL cannot be loaded"));
    assert_eq!(out.mods[1].state, "loaded");
    assert_ne!(g.archives(), g.vanilla);
}
