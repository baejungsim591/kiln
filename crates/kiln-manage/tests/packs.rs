//! Crucible packs (format 2): build from a profile, verify, install as an instance, update with a three-way merge,
//! undo, uninstall, the server part, diff. On temp folders; nothing reaches a game or a server process.
#![cfg(feature = "zip")]

use kiln_manage::library::{self, LibraryRef};
use kiln_manage::modpack::merge::Pick;
use kiln_manage::modpack::pack::{self, BuildRequest, InstallRequest, OverrideSpec, PartSide, UpdateRequest};
use kiln_manage::modpack::{self, ModpackSource};
use kiln_manage::paths::DataDirs;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use kiln_manage::{ErrorCode, jsonc};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-packs-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

fn kiln_mod(root: &Path, id: &str, version: &str) -> PathBuf {
    let d = root.join(format!("src/{id}-{version}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both" }}"#).as_bytes());
    put(&d, "M.dll", format!("{id} {version}").as_bytes());
    d
}

fn import(dirs: &DataDirs, paths: &[PathBuf]) -> Vec<LibraryRef> {
    let r = library::import(dirs, paths, &mut NoProgress).unwrap();
    assert!(r.skipped.is_empty(), "{:?}", r.skipped);
    r.imported.iter().chain(&r.existing).cloned().collect()
}

fn find(refs: &[LibraryRef], id: &str) -> LibraryRef {
    refs.iter().find(|r| r.id == id).cloned().unwrap_or_else(|| panic!("{id}: {refs:?}"))
}

fn pm(r: &LibraryRef, enabled: bool) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled }
}

fn json_of(path: &Path) -> serde_json::Value {
    jsonc::parse_tree(&std::fs::read_to_string(path).unwrap()).unwrap().to_value()
}

/// The creator's profile: alpha (on), beta (switched off: optional, off), its config and a layer folder.
fn creator(dirs: &DataDirs, src: &Path) -> String {
    let refs = import(dirs, &[kiln_mod(src, "alpha", "1.0.0"), kiln_mod(src, "beta", "1.0.0")]);
    let mut p = profile::create(dirs, "Ember run", None).unwrap();
    p.mods.kiln = vec![pm(&find(&refs, "alpha"), true), pm(&find(&refs, "beta"), false)];
    profile::save(dirs, &p).unwrap();
    let cfg = dirs.profile(&p.id).join("config");
    put(&cfg, "alpha.json", br#"{ "range": 20, "smash": false, "hotkey": "F9" }"#);
    put(&cfg, "beta/settings.ini", b"[Loot]
chance = 5
");
    put(src, "layer/content/recipes.json", br#"{ "format": 1, "recipes": [] }"#);
    p.id
}

fn request(pid: &str, src: &Path, version: &str) -> BuildRequest {
    BuildRequest {
        profile: pid.into(),
        version: version.into(),
        layer: Some(src.join("layer")),
        overrides: vec![
            OverrideSpec { path: "alpha.json".into(), side: PartSide::Both, keys: vec!["range".into(), "smash".into()] },
            OverrideSpec { path: "beta/settings.ini".into(), side: PartSide::Client, keys: vec![] },
        ],
        server_settings: Some(serde_json::json!({ "gameSettings": { "playerHealthFactor": 1.5 } })),
        changes: Some("first".into()),
        ..Default::default()
    }
}

#[test]
fn a_pack_is_built_deterministically_from_a_profile_and_verifies() {
    let t = tmp("build");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    let out = t.0.join("out");
    let a = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &out, &mut NoProgress).unwrap();
    let first = std::fs::read(&a.file).unwrap();
    let b = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &out, &mut NoProgress).unwrap();
    assert_eq!(a.sha256, b.sha256, "same input, same bytes");
    assert_eq!(first, std::fs::read(&b.file).unwrap());
    assert_eq!(a.file.file_name().unwrap(), "ember-run-1.0.0.kilnpack");
    let ix = pack::verify(&a.file, Some(&a.sha256)).unwrap();
    assert_eq!(ix, a.index);
    assert_eq!((ix.format, ix.kind.as_str(), ix.id.as_str()), (2, "pack", "ember-run"));
    // beta was switched off in the profile: optional, off by default
    let beta = ix.mods.iter().find(|m| m.id == "beta").unwrap();
    assert_eq!((beta.dep, beta.default), (pack::Dep::Optional, Some(false)));
    assert_eq!(ix.mods.iter().find(|m| m.id == "alpha").unwrap().dep, pack::Dep::Required);
    // the layer: data only, after every Kiln mod, last in the order
    let layer = ix.layer.as_ref().unwrap();
    assert_eq!((layer.id.as_str(), layer.version.as_str()), ("pack.ember-run", "1.0.0"));
    assert_eq!(ix.order.kiln, ["alpha", "beta", "pack.ember-run"]);
    // the override has only the chosen keys
    let rp = pack::read(&a.file, None, None).unwrap();
    let alpha = String::from_utf8(rp.overrides[&(PartSide::Both, "alpha.json".to_string())].clone()).unwrap();
    assert!(alpha.contains("range") && alpha.contains("smash") && !alpha.contains("hotkey"), "{alpha}");
    assert_eq!(rp.code.iter().cloned().collect::<Vec<_>>(), ["alpha", "beta"], "M.dll counts as code");
    // the layer manifest written by the build
    let st = t.0.join("unpacked");
    pack::read(&a.file, None, Some(&st)).unwrap();
    let lm = kiln_manage::manifest::read_kiln(&st.join("layer")).unwrap();
    assert!(lm.entry_assembly.is_empty());
    assert_eq!(lm.load_after, ["alpha", "beta"]);
    // a format-1 reader refuses a pack and says what it is
    let e = modpack::verify(&a.file, None).unwrap_err();
    assert_eq!(e.code, ErrorCode::Unsupported);
    assert!(e.message.contains("Crucible pack"), "{}", e.message);
    assert_eq!(pack::peek_format(&a.file).unwrap(), 2);
}

/// A copy of `file` with one more entry, or one entry's bytes changed.
fn rezip(file: &Path, to: &Path, change: Option<(&str, &[u8])>, add: Option<(&str, &[u8])>) {
    use std::io::{Read, Write};
    let mut src = zip::ZipArchive::new(std::fs::File::open(file).unwrap()).unwrap();
    let mut w = zip::ZipWriter::new(std::fs::File::create(to).unwrap());
    for i in 0..src.len() {
        let mut e = src.by_index(i).unwrap();
        let name = e.name().unwrap().to_string();
        let mut data = Vec::new();
        e.read_to_end(&mut data).unwrap();
        if let Some((n, b)) = change && n == name {
            data = b.to_vec();
        }
        w.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
        w.write_all(&data).unwrap();
    }
    if let Some((n, b)) = add {
        w.start_file(n, zip::write::SimpleFileOptions::default()).unwrap();
        w.write_all(b).unwrap();
    }
    w.finish().unwrap();
}

#[test]
fn verify_refuses_tampered_and_unlisted_entries_and_secrets_stay_out() {
    let t = tmp("tamper");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    let built = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &t.0.join("out"), &mut NoProgress).unwrap();
    assert_eq!(pack::verify(&built.file, Some(&"0".repeat(64))).unwrap_err().code, ErrorCode::HashMismatch);
    let bad = t.0.join("bad.kilnpack");
    rezip(&built.file, &bad, None, Some(("extra/run.dll", b"MZ")));
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::Refused);
    rezip(&built.file, &bad, Some(("mods/kiln/alpha/M.dll", b"changed")), None);
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::HashMismatch);
    rezip(&built.file, &bad, Some(("layer/content/recipes.json", b"{}")), None);
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::HashMismatch);
    rezip(&built.file, &bad, Some(("overrides/alpha.json", b"{}")), None);
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::HashMismatch);
    // a key that looks like a secret is refused, and so are files outside the allowlist
    put(&dirs.profile(&pid).join("config"), "alpha.json", br#"{ "range": 20, "apiToken": "abc123def" }"#);
    let mut req = request(&pid, &t.0, "1.0.0");
    req.overrides = vec![OverrideSpec { path: "alpha.json".into(), side: PartSide::Both, keys: vec![] }];
    let e = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert!(e.message.contains("leave those keys out"), "{}", e.message);
    req.overrides[0].keys = vec!["range".into()];
    pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    for path in ["native.json", ".schema/alpha.json", "../x.json", "run.dll", "kiln.log"] {
        req.overrides = vec![OverrideSpec { path: path.into(), side: PartSide::Both, keys: vec![] }];
        assert_eq!(pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument, "{path}");
    }
    let found = pack::secret_findings("x.ini", "steam = 76561198000000001
maxTokens = 5
password = hunter2
");
    assert_eq!(found.len(), 2, "{found:?}");
}

#[test]
fn install_update_undo_uninstall_an_instance() {
    let t = tmp("instance");
    let creator_dirs = DataDirs::at(t.0.join("creator"));
    let pid = creator(&creator_dirs, &t.0);
    let out = t.0.join("out");
    let v1 = pack::build(&creator_dirs, &request(&pid, &t.0, "1.0.0"), &out, &mut NoProgress).unwrap();

    // a friend's launcher
    let dirs = DataDirs::at(t.0.join("friend"));
    let source = |b: &pack::BuiltPack| ModpackSource::Path { path: b.file.clone(), sha256: Some(b.sha256.clone()) };
    let mut req = InstallRequest { source: source(&v1), consent: false, allow_http: false, name: None, optional: BTreeMap::new(), activate: None };
    assert_eq!(pack::install(&dirs, None, &req, &mut NoProgress).unwrap_err().code, ErrorCode::ConsentRequired);
    req.consent = true;
    let preview = pack::inspect(&dirs, &v1.file, Some(&v1.sha256)).unwrap();
    assert_eq!(preview.missing.len(), 3, "alpha, beta and the layer");
    assert_eq!(preview.optional.get("beta"), Some(&false));
    let done = pack::install(&dirs, None, &req, &mut NoProgress).unwrap();
    let ip = done.profile.id.clone();
    let ids: Vec<(String, bool)> = done.profile.mods.kiln.iter().map(|m| (m.id.clone(), m.enabled)).collect();
    assert_eq!(ids, [("alpha".to_string(), true), ("beta".to_string(), false), ("pack.ember-run".to_string(), true)]);
    assert!(done.profile.dropins.is_empty() && done.profile.dropins_engines, "an instance loads no drop-in folders");
    let cfg = dirs.profile(&ip).join("config");
    assert_eq!(json_of(&cfg.join("alpha.json")), serde_json::json!({ "range": 20, "smash": false }));
    assert!(std::fs::read_to_string(cfg.join("beta/settings.ini")).unwrap().contains("chance = 5"));
    assert_eq!(pack::instance(&dirs, &ip).unwrap().unwrap().version, "1.0.0");
    assert_eq!(pack::instances(&dirs).unwrap().len(), 1);
    assert_eq!(pack::inspect(&dirs, &v1.file, None).unwrap().instance.as_deref(), Some(ip.as_str()));

    // the player: range 30 (their own change), a mod of their own, beta switched on
    put(&cfg, "alpha.json", br#"{
  // mine
  "range": 30, "smash": false }"#);
    let own = import(&dirs, &[kiln_mod(&t.0, "my-own", "1.0.0")]);
    let mut p = profile::get(&dirs, &ip).unwrap();
    p.mods.kiln.push(pm(&find(&own, "my-own"), true));
    p.mods.kiln.iter_mut().find(|m| m.id == "beta").unwrap().enabled = true;
    profile::save(&dirs, &p).unwrap();

    // the creator: range 25, smash true, a new mod gamma, a new layer file
    let g = import(&creator_dirs, &[kiln_mod(&t.0, "gamma", "2.0.0")]);
    let mut cp = profile::get(&creator_dirs, &pid).unwrap();
    cp.mods.kiln.push(pm(&find(&g, "gamma"), true));
    profile::save(&creator_dirs, &cp).unwrap();
    put(&creator_dirs.profile(&pid).join("config"), "alpha.json", br#"{ "range": 25, "smash": true }"#);
    put(&t.0, "layer/content/loot.json", br#"{ "format": 1 }"#);
    let v2 = pack::build(&creator_dirs, &request(&pid, &t.0, "1.1.0"), &out, &mut NoProgress).unwrap();
    let d = pack::diff(&v1.index, &v2.index);
    assert_eq!(d.added.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["gamma"]);
    assert!(d.layer_changed && d.overrides_changed == ["overrides/alpha.json"] && !d.server_settings_changed, "{d:?}");

    // the plan: gamma added, my-own kept, beta's switch kept, smash taken, range in conflict
    let plan = pack::plan_update(&dirs, &ip, &v2.file, None, &BTreeMap::new()).unwrap();
    assert_eq!(plan.mods.added.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["gamma"]);
    assert_eq!(plan.mods.yours.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["my-own"]);
    assert_eq!(plan.mods.kept_switches.len(), 1, "{:?}", plan.mods.kept_switches);
    assert!(plan.layer.changed);
    assert_eq!(plan.conflicts, 1);
    let f = plan.files.iter().find(|f| f.path == "alpha.json").unwrap();
    assert_eq!((f.taken.clone(), f.conflicts[0].key.as_str()), (vec!["smash".to_string()], "range"));
    assert_eq!(f.conflicts[0].mine, Some(serde_json::json!(30)));

    let mut up = UpdateRequest { profile: ip.clone(), source: source(&v2), consent: true, allow_http: false, optional: BTreeMap::new(),
        resolve: BTreeMap::new(), all: None, drop: vec![] };
    let e = pack::update(&dirs, &up, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Conflict);
    assert!(e.message.contains("alpha.json#range"), "{}", e.message);
    assert_eq!(pack::instance(&dirs, &ip).unwrap().unwrap().version, "1.0.0", "nothing changed");
    up.resolve.insert("alpha.json#range".into(), Pick::Mine);
    let r = pack::update(&dirs, &up, &mut NoProgress).unwrap();
    let ids: Vec<(String, bool)> = r.profile.mods.kiln.iter().map(|m| (m.id.clone(), m.enabled)).collect();
    assert_eq!(ids, [("alpha".to_string(), true), ("beta".to_string(), true), ("gamma".to_string(), true), ("pack.ember-run".to_string(), true),
        ("my-own".to_string(), true)]);
    assert_eq!(r.profile.mods.kiln.iter().find(|m| m.id == "pack.ember-run").unwrap().version, "1.1.0");
    let text = std::fs::read_to_string(cfg.join("alpha.json")).unwrap();
    assert!(text.contains("// mine"), "comments stay: {text}");
    assert_eq!(json_of(&cfg.join("alpha.json")), serde_json::json!({ "range": 30, "smash": true }));
    let inst = pack::instance(&dirs, &ip).unwrap().unwrap();
    assert_eq!((inst.version.as_str(), inst.previous.as_deref()), ("1.1.0", Some("1.0.0")));

    // undo: the instance as it was before the update
    let back = pack::undo(&dirs, &ip).unwrap();
    assert!(!back.mods.kiln.iter().any(|m| m.id == "gamma"));
    assert_eq!(json_of(&cfg.join("alpha.json")), serde_json::json!({ "range": 30, "smash": false }));
    assert_eq!(pack::instance(&dirs, &ip).unwrap().unwrap().version, "1.0.0");
    assert_eq!(pack::undo(&dirs, &ip).unwrap_err().code, ErrorCode::NotFound);

    // another pack's file is refused as an update
    let mut other = request(&pid, &t.0, "1.0.0");
    other.id = Some("other-pack".into());
    std::fs::remove_file(t.0.join("layer/content/loot.json")).unwrap();
    let o = pack::build(&creator_dirs, &other, &t.0.join("out2"), &mut NoProgress).unwrap();
    assert_eq!(pack::plan_update(&dirs, &ip, &o.file, None, &BTreeMap::new()).unwrap_err().code, ErrorCode::Refused);

    // uninstall: the profile goes, the Library keeps the mods and names the ones nothing uses
    let u = pack::uninstall(&dirs, &ip).unwrap();
    assert!(profile::get(&dirs, &ip).is_err());
    let unused: Vec<&str> = u.unused.iter().map(|r| r.id.as_str()).collect();
    assert!(unused.contains(&"alpha") && unused.contains(&"pack.ember-run"), "{unused:?}");
    assert!(!unused.contains(&"my-own"), "not the pack's");
}

#[test]
fn the_server_part_goes_into_a_server_folder_and_builds_the_player_modpack() {
    let t = tmp("server");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    let mut req = request(&pid, &t.0, "1.0.0");
    req.optional.insert("beta".into(), true);
    req.overrides[1].side = PartSide::Server;
    let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    let server = t.0.join("server");
    // the user groups (with a capitalised right an older Kiln wrote) are not the pack's business: left byte for byte
    let groups = r#""userGroups": [ { "name": "Admin", "password": "adm", "CanKickBan": true, "canEditBase": true, "reservedSlots": 2 } ]"#;
    put(&server, "enshrouded_server.json", format!(r#"{{ "name": "Isles", "queryPort": 15637, "gameSettings": {{ "playerHealthFactor": 1 }}, {groups} }}"#).as_bytes());
    std::fs::create_dir_all(server.join("kiln/mods")).unwrap();
    let inst = kiln_manage::server::instance::steam_instance("pack-test", &server, None);
    let sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: built.file.clone(), sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: true, modpack_out: Some(t.0.join("players")), answers: Default::default(),
    };
    let r = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    for id in ["alpha", "beta", "pack.ember-run"] {
        assert!(server.join("kiln/mods").join(id).join("kiln.mod.json").exists(), "{id}");
    }
    assert_eq!(r.overrides, ["alpha.json", "beta/settings.ini"]);
    assert_eq!(json_of(&server.join("kiln/config/alpha.json")), serde_json::json!({ "range": 20, "smash": false }));
    assert!(r.settings);
    let s = json_of(&server.join("enshrouded_server.json"));
    assert_eq!(s["gameSettings"]["playerHealthFactor"], serde_json::json!(1.5));
    assert!(std::fs::read_to_string(server.join("enshrouded_server.json")).unwrap().contains(groups));
    // the player modpack (format 1) carries what the server runs, the layer included
    let mp = r.modpack.unwrap();
    let ids: Vec<&str> = mp.manifest.mods.iter().map(|m| m.id.as_str()).collect();
    assert_eq!(ids, ["alpha", "beta", "pack.ember-run"]);
    modpack::verify(&mp.file, Some(&mp.sha256)).unwrap();
}

#[test]
fn overrides_carry_their_size() {
    let t = tmp("ovsize");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    let built = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &t.0.join("out"), &mut NoProgress).unwrap();
    let rp = pack::read(&built.file, None, None).unwrap();
    for o in &built.index.overrides {
        assert_eq!(o.size, Some(rp.overrides[&(o.side, o.path.clone())].len() as u64), "{}", o.path);
    }
    // an index whose size does not match the file is refused
    let mut ix = built.index.clone();
    ix.overrides[0].size = Some(1);
    let bad = t.0.join("bad.kilnpack");
    rezip(&built.file, &bad, Some(("kiln-modpack.json", &serde_json::to_vec_pretty(&ix).unwrap())), None);
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::HashMismatch);
}

#[test]
fn server_settings_carry_game_settings_only() {
    let t = tmp("srvset");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    // a server's admin password, its name and bans never travel in a pack: an install would set them on someone's server
    let mut req = request(&pid, &t.0, "1.0.0");
    req.server_settings = Some(serde_json::json!({ "gameSettings": { "playerHealthFactor": 1.5 },
        "userGroups": [{ "name": "Admin", "password": "hunter2", "canKickBan": true }] }));
    let e = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Schema, "{}", e.message);
    assert!(e.message.contains("gameSettings"), "{}", e.message);
    let mut ix = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &t.0.join("out"), &mut NoProgress).unwrap().index;
    ix.server = Some(pack::PackServer { settings: Some(serde_json::json!({ "gameSettings": {}, "name": "Mine now" })), notes: None });
    assert_eq!(pack::check_index(&ix).unwrap_err().code, ErrorCode::Schema);
    ix.server = Some(pack::PackServer { settings: Some(serde_json::json!({ "gameSettings": 3 })), notes: None });
    assert_eq!(pack::check_index(&ix).unwrap_err().code, ErrorCode::Schema);
}

#[test]
fn entries_no_hash_covers_or_windows_would_merge_are_refused() {
    let t = tmp("names");
    let dirs = DataDirs::at(t.0.join("data"));
    let pid = creator(&dirs, &t.0);
    let built = pack::build(&dirs, &request(&pid, &t.0, "1.0.0"), &t.0.join("out"), &mut NoProgress).unwrap();
    let bad = t.0.join("bad.kilnpack");
    // kdh1 skips dot entries: a pack must not smuggle files past the hash
    for extra in ["mods/kiln/alpha/.payload.dll", "mods/kiln/alpha/.cache/x.bin", "layer/.hidden.json"] {
        rezip(&built.file, &bad, None, Some((extra, b"MZ")));
        assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::Refused, "{extra}");
    }
    // a Windows device name cannot be a file there
    rezip(&built.file, &bad, None, Some(("mods/kiln/alpha/aux.json", b"{}")));
    assert_eq!(pack::verify(&bad, None).unwrap_err().code, ErrorCode::Refused);
    // names that differ in Unicode case only are one file on Windows: refused (the build checks its own pack too)
    let d = kiln_mod(&t.0, "twins", "1.0.0");
    put(&d, "data/\u{c4}.json", b"1");
    put(&d, "data/\u{e4}.json", b"2");
    if std::fs::read_dir(d.join("data")).unwrap().count() != 2 {
        return; // this disk folds case itself (macOS, Windows): no such mod can be made here
    }
    let refs = import(&dirs, &[d]);
    let mut p = profile::get(&dirs, &pid).unwrap();
    p.mods.kiln.push(pm(&find(&refs, "twins"), true));
    profile::save(&dirs, &p).unwrap();
    let e = pack::build(&dirs, &request(&pid, &t.0, "1.0.1"), &t.0.join("out"), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused, "{}", e.message);
}

/// v1 installed by a friend, v2 built: (friend's dirs, instance profile id, v2).
fn installed_and_v2(t: &Tmp) -> (DataDirs, String, pack::BuiltPack) {
    let creator_dirs = DataDirs::at(t.0.join("creator"));
    let pid = creator(&creator_dirs, &t.0);
    let out = t.0.join("out");
    let v1 = pack::build(&creator_dirs, &request(&pid, &t.0, "1.0.0"), &out, &mut NoProgress).unwrap();
    let dirs = DataDirs::at(t.0.join("friend"));
    let req = InstallRequest { source: ModpackSource::Path { path: v1.file.clone(), sha256: None }, consent: true, allow_http: false,
        name: None, optional: BTreeMap::new(), activate: None };
    let ip = pack::install(&dirs, None, &req, &mut NoProgress).unwrap().profile.id;
    let g = import(&creator_dirs, &[kiln_mod(&t.0, "gamma", "2.0.0")]);
    let mut cp = profile::get(&creator_dirs, &pid).unwrap();
    cp.mods.kiln.push(pm(&find(&g, "gamma"), true));
    profile::save(&creator_dirs, &cp).unwrap();
    let cfg = creator_dirs.profile(&pid).join("config");
    put(&cfg, "alpha.json", br#"{ "range": 25, "smash": true }"#);
    put(&cfg, "beta/settings.ini", b"[Loot]\nchance = 6\n");
    let v2 = pack::build(&creator_dirs, &request(&pid, &t.0, "1.1.0"), &out, &mut NoProgress).unwrap();
    (dirs, ip, v2)
}

fn assert_still_v1(dirs: &DataDirs, ip: &str, alpha: &[u8]) {
    let p = profile::get(dirs, ip).unwrap();
    assert!(!p.mods.kiln.iter().any(|m| m.id == "gamma"), "the mods are v1's: {:?}", p.mods.kiln);
    assert_eq!(p.mods.kiln.iter().find(|m| m.id == "pack.ember-run").unwrap().version, "1.0.0");
    assert_eq!(pack::instance(dirs, ip).unwrap().unwrap().version, "1.0.0");
    assert_eq!(std::fs::read(dirs.profile(ip).join("config/alpha.json")).unwrap(), alpha);
    assert!(!dirs.profile(ip).join("pack/undo").exists(), "no undo of an update that did not happen");
}

#[test]
fn an_update_that_cannot_merge_a_file_changes_nothing() {
    let t = tmp("upfail1");
    let (dirs, ip, v2) = installed_and_v2(&t);
    // the player's alpha.json does not parse: its merge fails
    let cfg = dirs.profile(&ip).join("config");
    put(&cfg, "alpha.json", b"{ \"range\": 30, oops");
    let up = UpdateRequest { profile: ip.clone(), source: ModpackSource::Path { path: v2.file.clone(), sha256: None }, consent: true,
        allow_http: false, optional: BTreeMap::new(), resolve: BTreeMap::new(), all: Some(Pick::Pack), drop: vec![] };
    assert!(pack::update(&dirs, &up, &mut NoProgress).is_err());
    assert_still_v1(&dirs, &ip, b"{ \"range\": 30, oops");
    assert_eq!(pack::plan_update(&dirs, &ip, &v2.file, None, &BTreeMap::new()).unwrap().from, "1.0.0");
}

#[test]
fn an_update_that_fails_while_writing_is_rolled_back() {
    let t = tmp("upfail2");
    let (dirs, ip, v2) = installed_and_v2(&t);
    let cfg = dirs.profile(&ip).join("config");
    let alpha = std::fs::read(cfg.join("alpha.json")).unwrap();
    // beta/settings.ini is a folder now: alpha.json merges and is written first, then writing beta's file fails
    std::fs::remove_file(cfg.join("beta/settings.ini")).unwrap();
    std::fs::create_dir_all(cfg.join("beta/settings.ini/x")).unwrap();
    let up = UpdateRequest { profile: ip.clone(), source: ModpackSource::Path { path: v2.file.clone(), sha256: None }, consent: true,
        allow_http: false, optional: BTreeMap::new(), resolve: BTreeMap::new(), all: Some(Pick::Pack), drop: vec![] };
    assert!(pack::update(&dirs, &up, &mut NoProgress).is_err());
    assert_still_v1(&dirs, &ip, &alpha);
    assert!(cfg.join("beta/settings.ini/x").is_dir());
    // and it works once the folder is gone
    std::fs::remove_dir_all(cfg.join("beta/settings.ini")).unwrap();
    pack::update(&dirs, &up, &mut NoProgress).unwrap();
    assert_eq!(pack::instance(&dirs, &ip).unwrap().unwrap().version, "1.1.0");
    assert!(pack::undo(&dirs, &ip).is_ok());
}

#[test]
fn per_mod_archives_are_the_same_bytes_on_every_pc() {
    use std::io::Read;
    let t = tmp("modzip");
    let dirs = DataDirs::at(t.0.join("data"));
    let refs = import(&dirs, &[kiln_mod(&t.0, "alpha", "1.0.0")]);
    let r = find(&refs, "alpha");
    let a = pack::mod_archive(&dirs, &r, &t.0.join("a.zip")).unwrap();
    // another PC: the same entry with other file times
    let at = library::path_of(&dirs, &r).unwrap();
    let old = std::time::SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1_500_000_000);
    for f in ["kiln.mod.json", "M.dll"] {
        std::fs::File::options().write(true).open(at.join(f)).unwrap().set_modified(old).unwrap();
    }
    let b = pack::mod_archive(&dirs, &r, &t.0.join("b.zip")).unwrap();
    assert_eq!((a.sha256.clone(), a.size), (b.sha256.clone(), b.size));
    assert_eq!(std::fs::read(t.0.join("a.zip")).unwrap(), std::fs::read(t.0.join("b.zip")).unwrap());
    // the folder's files at the zip's root, sorted; kdh1 recomputed from the entries is the entry's hash
    let mut z = zip::ZipArchive::new(std::fs::File::open(t.0.join("a.zip")).unwrap()).unwrap();
    let names: Vec<String> = (0..z.len()).map(|i| z.by_index(i).unwrap().name().unwrap().to_string()).collect();
    assert_eq!(names, ["M.dll", "kiln.mod.json"]);
    let mut recs = Vec::new();
    for i in 0..z.len() {
        let mut e = z.by_index(i).unwrap();
        let mut b = Vec::new();
        e.read_to_end(&mut b).unwrap();
        recs.push(kiln_manage::hash::Record { path: e.name().unwrap().to_string(), size: b.len() as u64, sha256: kiln_manage::hash::sha256_hex(&b) });
    }
    assert_eq!(kiln_manage::hash::of_mod_records(kiln_manage::manifest::ModKind::Kiln, recs).unwrap(), r.hash);
}


/// Cross-Base Storage's native Library layout: the imported DLL and root manifests stay old while the DLL writes
/// settings and a text log under native/. No root mtime changes for the Mods list to notice.
fn native_share_fixture(root: &Path, dirs: &DataDirs) -> (LibraryRef, PathBuf, BuildRequest) {
    let src = root.join("src/cross-base-storage");
    put(&src, "native.json", br#"{"id":"cross-base-storage","name":"Cross-Base Storage","version":"1.1.0","dlls":["native/cross-base-storage.dll"],"side":"both"}"#);
    put(&src, "mod.json", br#"{"id":"cross-base-storage","version":"1.1.0","type":"native"}"#);
    put(&src, "README.md", b"Original release\n");
    put(&src, "native/cross-base-storage.dll", &kiln_manage::pe::build_test_dll(&[], b"original"));
    let r = find(&import(dirs, &[src]), "cross-base-storage");
    assert_eq!(r.kind, kiln_manage::manifest::ModKind::Native);
    let at = library::path_of(dirs, &r).unwrap();
    for file in ["native/cross-base-storage.dll", "mod.json", "native.json", "README.md"] {
        std::fs::File::options().write(true).open(at.join(file)).unwrap().set_modified(std::time::UNIX_EPOCH).unwrap();
    }
    let mut p = profile::create(dirs, "Native share", None).unwrap();
    p.mods.native.push(pm(&r, true));
    profile::save(dirs, &p).unwrap();
    (r, at, BuildRequest { profile: p.id, version: "1.0.0".into(), ..Default::default() })
}

fn native_output(at: &Path) {
    put(at, "native/cross-base-storage.ini", b"[Storage]\nrange=100\n");
    put(at, "native/cross-base-storage.log", b"runtime log, not for sharing\n");
}

fn archive_records(path: &Path) -> Vec<kiln_manage::hash::Record> {
    use std::io::Read;
    let mut z = zip::ZipArchive::new(std::fs::File::open(path).unwrap()).unwrap();
    (0..z.len()).map(|i| {
        let mut e = z.by_index(i).unwrap();
        let mut b = Vec::new();
        e.read_to_end(&mut b).unwrap();
        kiln_manage::hash::Record { path: e.name().unwrap().to_string(), size: b.len() as u64, sha256: kiln_manage::hash::sha256_hex(&b) }
    }).collect()
}

#[test]
fn native_generated_output_only_shares_exactly_the_imported_files() {
    let t = tmp("native-output-share");
    let dirs = DataDirs::at(t.0.join("data"));
    let (r, at, req) = native_share_fixture(&t.0, &dirs);
    let clean = t.0.join("clean.zip");
    pack::mod_archive(&dirs, &r, &clean).unwrap();
    let root_time = std::fs::metadata(&at).unwrap().modified().unwrap();
    native_output(&at);
    assert_eq!(std::fs::metadata(&at).unwrap().modified().unwrap(), root_time);
    assert!(!library::changed_on_disk(&at, &library::record(&dirs, &r).unwrap()), "nested output is not a Changed on disk row");
    assert_ne!(kiln_manage::hash::dirhash(&at).unwrap(), r.hash);
    let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).expect("only recognized runtime output was added");
    assert_eq!(pack::verify(&built.file, None).unwrap().mods[0].hash, r.hash);
    let packed = archive_records(&built.file);
    let prefix = "mods/native/cross-base-storage/";
    let imported: Vec<_> = packed.into_iter().filter_map(|mut f| { f.path = f.path.strip_prefix(prefix)?.to_string(); Some(f) }).collect();
    assert_eq!(imported.len(), 4);
    assert_eq!(kiln_manage::hash::dirhash_records(imported).unwrap(), r.hash, "omitting only output restores the exact import proof");
    let shared = t.0.join("shared.zip");
    pack::mod_archive(&dirs, &r, &shared).expect("Crucible's per-mod archive uses the same proof");
    assert_eq!(std::fs::read(&shared).unwrap(), std::fs::read(&clean).unwrap());
    let files = archive_records(&shared);
    assert_eq!(files.iter().map(|f| f.path.as_str()).collect::<Vec<_>>(), ["README.md", "mod.json", "native.json", "native/cross-base-storage.dll"]);
    assert_eq!(kiln_manage::hash::dirhash_records(files).unwrap(), r.hash);
    assert!(at.join("native/cross-base-storage.ini").exists(), "sharing never deletes the mod's output");
}

#[test]
fn native_real_changes_refuse_sharing_with_recovery_even_next_to_output() {
    for output in [false, true] {
        for change in ["dll", "readme", "manifest", "added-code"] {
            let t = tmp(&format!("native-share-change-{output}-{change}"));
            let dirs = DataDirs::at(t.0.join("data"));
            let (r, at, req) = native_share_fixture(&t.0, &dirs);
            if output { native_output(&at); }
            match change {
                "dll" => {
                    let file = at.join("native/cross-base-storage.dll");
                    let mut bytes = std::fs::read(&file).unwrap();
                    *bytes.last_mut().unwrap() ^= 1;
                    std::fs::write(file, bytes).unwrap();
                }
                "readme" => put(&at, "README.md", b"Changed release!\n"),
                "manifest" => put(&at, "mod.json", br#"{"id":"cross-base-storage","version":"1.1.1","type":"native"}"#),
                _ => put(&at, "native/helper.dll", b"added code"),
            }
            if change == "dll" {
                assert!(!library::changed_on_disk(&at, &library::record(&dirs, &r).unwrap()), "the cheap row scan misses a nested edit too");
            }
            let errs = [
                pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err(),
                pack::mod_archive(&dirs, &r, &t.0.join("shared.zip")).unwrap_err(),
            ];
            for e in errs {
                assert_eq!(e.code, ErrorCode::HashMismatch, "{change}, output={output}: {e:?}");
                assert_eq!(e.detail.as_ref().unwrap()["libraryChanged"], serde_json::to_value(&r).unwrap());
                assert!(e.message.contains("Use the changed files"));
            }
            assert!(!t.0.join("shared.zip").exists());
            if change == "dll" {
                let taken = library::take_over_with(&dirs, &r, &mut |_, _| Ok(None)).unwrap();
                assert_ne!(taken.to.hash, r.hash);
                pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).expect("take-over updates the profile so retry succeeds");
            }
        }
    }
}

#[test]
fn an_imported_settings_file_is_not_discarded_as_new_runtime_output() {
    let t = tmp("imported-settings-share");
    let dirs = DataDirs::at(t.0.join("data"));
    let (r, at, req) = native_share_fixture(&t.0, &dirs);
    native_output(&at);
    // Explicit take-over makes these settings part of the attested import. A later edit must not be ignored.
    put(&at, "native/cross-base-storage.dll", b"a different build");
    let r = library::take_over_with(&dirs, &r, &mut |_, _| Ok(None)).unwrap().to;
    put(&library::path_of(&dirs, &r).unwrap(), "native/cross-base-storage.ini", b"[Storage]\nrange=200\n");
    assert_eq!(pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err().code, ErrorCode::HashMismatch);
    assert_eq!(pack::mod_archive(&dirs, &r, &t.0.join("shared.zip")).unwrap_err().code, ErrorCode::HashMismatch);
}

#[test]
fn plugin_sharing_still_hashes_and_packs_only_the_dll() {
    let t = tmp("plugin-share");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = t.0.join("src/share-plugin.dll");
    let bytes = kiln_manage::pe::build_test_dll(&["kiln_plugin_main"], b"original plugin");
    put(src.parent().unwrap(), "share-plugin.dll", &bytes);
    let r = import(&dirs, &[src]).into_iter().find(|r| r.kind == kiln_manage::manifest::ModKind::Plugin).unwrap();
    let at = library::path_of(&dirs, &r).unwrap();
    put(at.parent().unwrap(), "runtime.log", b"not the plugin");
    let mut p = profile::create(&dirs, "Plugin share", None).unwrap();
    p.mods.plugin.push(pm(&r, true));
    profile::save(&dirs, &p).unwrap();
    let req = BuildRequest { profile: p.id, version: "1.0.0".into(), ..Default::default() };
    let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    assert_eq!(pack::verify(&built.file, None).unwrap().mods[0].hash, r.hash);
    let out = t.0.join("plugin.zip");
    pack::mod_archive(&dirs, &r, &out).unwrap();
    let files = archive_records(&out);
    assert_eq!(files.len(), 1);
    assert_eq!(files[0].path, at.file_name().unwrap().to_str().unwrap());
    assert_eq!(files[0].sha256, r.hash);
    let mut edited = bytes;
    *edited.last_mut().unwrap() ^= 1;
    std::fs::write(&at, edited).unwrap();
    for e in [pack::build(&dirs, &req, &t.0.join("bad"), &mut NoProgress).unwrap_err(), pack::mod_archive(&dirs, &r, &t.0.join("bad.zip")).unwrap_err()] {
        assert_eq!(e.code, ErrorCode::HashMismatch);
        assert_eq!(e.detail.as_ref().unwrap()["libraryChanged"], serde_json::to_value(&r).unwrap());
    }
}

/// A player's Crucible pack (0.2.0-dev.31.8): installed from its .kilnpack file, its native dinput8.dll proxy mod then
/// wrote its log and settings into its Library folder (the game runs it from there in the Z and native path modes), and
/// the same pack installed again failed with "the library did not take native lootrarityleveler". The install puts
/// the mod's original files back (its changed copy kept in `<library>/kiln-changed/`), and both instances list them.
#[test]
fn a_pack_installs_again_over_its_native_mod_changed_in_the_library() {
    let t = tmp("changed-native");
    let creator_dirs = DataDirs::at(t.0.join("creator"));
    let src = t.0.join("src/LootRarityLeveler");
    put(&src, "dinput8.dll", &kiln_manage::pe::build_test_dll(&["DirectInput8Create"], b"loot rarity leveler"));
    put(&src, "native.json", br#"{ "format": 1, "id": "lootrarityleveler", "name": "Loot Rarity Leveler", "version": "0.0.0", "dlls": ["dinput8.dll"], "phase": "early", "side": "both" }"#);
    put(&src, "LootRarityLeveler.ini", b"[General]\nLevel=1\n");
    put(&src, "LootRarityLeveler.log", b"[LootRarityLeveler] started\n");
    let r = find(&import(&creator_dirs, &[src]), "lootrarityleveler");
    let mut p = profile::create(&creator_dirs, "Loot run", None).unwrap();
    p.mods.native.push(pm(&r, true));
    let p = profile::save(&creator_dirs, &p).unwrap();
    let built = pack::build(&creator_dirs, &BuildRequest { profile: p.id, version: "1.0.0".into(), ..Default::default() }, &t.0.join("out"), &mut NoProgress).unwrap();

    let dirs = DataDirs::at(t.0.join("player"));
    let req = InstallRequest { source: ModpackSource::Path { path: built.file.clone(), sha256: Some(built.sha256.clone()) }, consent: true,
        allow_http: false, name: None, optional: BTreeMap::new(), activate: None };
    let first = pack::install(&dirs, None, &req, &mut NoProgress).unwrap();
    assert_eq!(first.profile.mods.native, [pm(&r, true)]);
    let entry = library::path_of(&dirs, &r).unwrap();
    let original = std::fs::read(entry.join("LootRarityLeveler.log")).unwrap();
    {
        use std::io::Write;
        let mut log = std::fs::File::options().append(true).open(entry.join("LootRarityLeveler.log")).unwrap();
        writeln!(log, "[LootRarityLeveler] leveled 12 items").unwrap();
    }
    put(&entry, "LootRarityLeveler.ini", b"[General]\nLevel=3\n");

    let second = pack::install(&dirs, None, &req, &mut NoProgress).unwrap_or_else(|e| panic!("{e:?}"));
    assert_eq!(second.profile.mods.native, [pm(&r, true)]);
    assert_eq!(kiln_manage::hash::dirhash(&entry).unwrap(), r.hash, "the original files are back");
    assert_eq!(std::fs::read(entry.join("LootRarityLeveler.log")).unwrap(), original);
    for pid in [&first.profile.id, &second.profile.id] {
        assert_eq!(profile::get(&dirs, pid).unwrap().mods.native, [pm(&r, true)], "{pid}");
    }
    let kept: Vec<_> = std::fs::read_dir(dirs.library().join("kiln-changed/native/lootrarityleveler")).unwrap().flatten().map(|e| e.path()).collect();
    assert_eq!(kept.len(), 1, "{kept:?}");
    assert_eq!(std::fs::read(kept[0].join("LootRarityLeveler.ini")).unwrap(), b"[General]\nLevel=3\n", "the player's settings are kept");
    let log = std::fs::read_to_string(dirs.library().join("kiln-changed/changes.log")).unwrap();
    assert!(log.contains(&kept[0].display().to_string()), "where the changed copy went is logged: {log}");
}

/// HTR, 2026-12-06 (Item Skill Descriptions, Nexus 350): a Shroudtopia mod writes `item-skill-text.log` beside its DLL at
/// every game start. Imported from a folder where it had already run, the log was part of the entry's kdh1, so the next
/// rewrite made Share refuse the mod as "changed in its folder". An engine mod's import leaves its logs out.
fn skill_text_src(root: &Path) -> PathBuf {
    let src = root.join("src/item-skill-text");
    put(&src, "item-skill-text.dll", &kiln_manage::pe::build_test_dll(&["CreateModInstance"], b"skill text"));
    put(&src, "mod.json", br#"{"id":"item-skill-text","name":"Item Skill Descriptions","version":"0.3.0"}"#);
    put(&src, "wording.json", br#"{ "audit": true }"#);
    put(&src, "item-skill-text.ini", b"[Text]\nshow=1\n");
    src
}

/// The entry's files and record dated before the game ran (a rewrite after it is newer than both).
fn age_entry(at: &Path) {
    for e in std::fs::read_dir(at).unwrap().flatten().filter(|e| e.path().is_file()) {
        std::fs::File::options().write(true).open(e.path()).unwrap().set_modified(std::time::UNIX_EPOCH + std::time::Duration::from_secs(1)).unwrap();
    }
    std::fs::File::options().write(true).open(format!("{}.json", at.display())).unwrap()
        .set_modified(std::time::SystemTime::now() - std::time::Duration::from_secs(120)).unwrap();
}

/// `src` imported, aged, and in a profile of its own.
fn skill_text_entry(dirs: &DataDirs, src: &Path) -> (LibraryRef, PathBuf, BuildRequest) {
    let r = find(&import(dirs, &[src.to_path_buf()]), "item-skill-text");
    assert_eq!(r.kind, kiln_manage::manifest::ModKind::Shroudtopia);
    let at = library::path_of(dirs, &r).unwrap();
    age_entry(&at);
    let mut p = profile::create(dirs, "Skill text", None).unwrap();
    p.mods.shroudtopia.push(pm(&r, true));
    let p = profile::save(dirs, &p).unwrap();
    (r, at, BuildRequest { profile: p.id, version: "1.0.0".into(), ..Default::default() })
}

#[test]
fn share_logs_an_engine_mod_import_leaves_its_log_out() {
    let t = tmp("share-logs-import");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = skill_text_src(&t.0);
    put(&src, "item-skill-text.log", b"Loaded item-skill-text 0.3.0\n");
    put(&src, "logs/hooks.LOG", b"Hook counts: calls=3\n");
    let (r, at, req) = skill_text_entry(&dirs, &src);
    assert!(!at.join("item-skill-text.log").exists() && !at.join("logs/hooks.LOG").exists(), "no log in the Library entry");
    assert!(at.join("logs").is_dir(), "keep the shipped folder so the mod can write its log again");
    assert!(at.join("item-skill-text.ini").exists() && at.join("wording.json").exists(), "settings still count");
    let files = archive_records(&{ let z = t.0.join("clean.zip"); pack::mod_archive(&dirs, &r, &z).unwrap(); z });
    assert_eq!(files.iter().map(|f| f.path.as_str()).collect::<Vec<_>>(), ["item-skill-text.dll", "item-skill-text.ini", "mod.json", "wording.json"]);
    assert_eq!(library::record(&dirs, &r).unwrap().size, files.iter().map(|f| f.size).sum::<u64>(), "the record's size is the files kept");

    // the game ran: the mod writes its log again, then once more with other text
    for text in [&b"Loaded item-skill-text 0.3.0\nInactive: executable SHA-256 differs\n"[..], b"Loaded item-skill-text 0.3.0\n"] {
        put(&at, "item-skill-text.log", text);
        let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_or_else(|e| panic!("a rewritten log blocks the pack: {e:?}"));
        assert_eq!(pack::verify(&built.file, None).unwrap().mods[0].hash, r.hash);
        let shared = t.0.join("shared.zip");
        pack::mod_archive(&dirs, &r, &shared).unwrap_or_else(|e| panic!("a rewritten log blocks the share: {e:?}"));
        assert_eq!(archive_records(&shared).len(), 4, "the log is not shared");
    }
}

#[test]
fn share_logs_a_changed_setting_or_dll_still_refuses() {
    for change in ["ini", "json", "dll"] {
        let t = tmp(&format!("share-logs-refuse-{change}"));
        let dirs = DataDirs::at(t.0.join("data"));
        let src = skill_text_src(&t.0);
        put(&src, "item-skill-text.log", b"Loaded\n");
        let (r, at, req) = skill_text_entry(&dirs, &src);
        put(&at, "item-skill-text.log", b"Loaded again\n");
        match change {
            "ini" => put(&at, "item-skill-text.ini", b"[Text]\nshow=0\n"),
            "json" => put(&at, "wording.json", br#"{ "audit": false }"#),
            _ => put(&at, "item-skill-text.dll", &kiln_manage::pe::build_test_dll(&["CreateModInstance"], b"other build")),
        }
        for e in [pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err(), pack::mod_archive(&dirs, &r, &t.0.join("s.zip")).unwrap_err()] {
            assert_eq!(e.code, ErrorCode::HashMismatch, "{change}: {e:?}");
            let d = e.detail.as_ref().unwrap();
            assert_eq!(d["libraryChanged"], serde_json::to_value(&r).unwrap());
            assert_eq!(d["onlyLogs"], false, "{change}: more than a log changed");
        }
    }
}

/// An entry whose log is part of its import (imported by an older Kiln, or taken over with "Use the changed files"):
/// a pack of it names that kdh1, and installing the pack keeps the log so the Library takes exactly that entry.
fn entry_with_its_log(t: &Path, dirs: &DataDirs) -> (LibraryRef, PathBuf, BuildRequest) {
    let (r, at, req) = skill_text_entry(dirs, &skill_text_src(t));
    put(&at, "item-skill-text.log", b"Loaded item-skill-text 0.3.0\n");
    put(&at, "item-skill-text.ini", b"[Text]\nshow=2\n");
    let r = library::take_over_with(dirs, &r, &mut |_, _| Ok(None)).unwrap().to;
    let at = library::path_of(dirs, &r).unwrap();
    assert!(at.join("item-skill-text.log").exists());
    age_entry(&at);
    (r, at, req)
}

#[test]
fn share_logs_a_pack_with_an_imported_log_installs_as_shared() {
    let t = tmp("share-logs-legacy-pack");
    let creator = DataDirs::at(t.0.join("creator"));
    let (r, _, req) = entry_with_its_log(&t.0, &creator);
    let built = pack::build(&creator, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    assert_eq!(pack::verify(&built.file, None).unwrap().mods[0].hash, r.hash);
    let dirs = DataDirs::at(t.0.join("player"));
    let install = InstallRequest { source: ModpackSource::Path { path: built.file.clone(), sha256: Some(built.sha256.clone()) }, consent: true,
        allow_http: false, name: None, optional: BTreeMap::new(), activate: None };
    let loose = skill_text_src(&t.0.join("unrelated"));
    put(&loose, "item-skill-text.log", b"unrelated runtime log\n");
    let unrelated = DataDirs::at(t.0.join("unrelated-data"));
    let mut nested = None;
    let done = pack::install(&dirs, None, &install, &mut |_, message: &str| {
        if nested.is_none() && message.starts_with("importing ") && message != "importing into the library" {
            let entry = find(&import(&unrelated, std::slice::from_ref(&loose)), "item-skill-text");
            assert!(!library::path_of(&unrelated, &entry).unwrap().join("item-skill-text.log").exists(),
                "a plain import in a progress callback must not inherit the pack's exact mode");
            let interrupted = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                let _ = library::import(&unrelated, &[], &mut |_, _: &str| panic!("interrupt nested import"));
            }));
            assert!(interrupted.is_err());
            assert!(library::import(&unrelated, &[loose.join("missing.dll")], &mut NoProgress).is_err());
            let other_thread = DataDirs::at(t.0.join("thread-data"));
            let refs = std::thread::scope(|s| s.spawn(|| import(&other_thread, std::slice::from_ref(&loose))).join().unwrap());
            assert!(!library::path_of(&other_thread, &find(&refs, "item-skill-text")).unwrap().join("item-skill-text.log").exists());
            let inner = DataDirs::at(t.0.join("nested-pack"));
            pack::install(&inner, None, &install, &mut NoProgress).unwrap();
            assert!(library::path_of(&inner, &r).unwrap().join("item-skill-text.log").exists());
            nested = Some(entry);
        }
    }).unwrap_or_else(|e| panic!("{e:?}"));
    assert!(nested.is_some(), "the exact import called its progress callback");
    assert_eq!(done.profile.mods.shroudtopia, [pm(&r, true)]);
    assert!(library::path_of(&dirs, &r).unwrap().join("item-skill-text.log").exists(), "the pack's copy keeps its log");
    let after = DataDirs::at(t.0.join("after-pack"));
    let entry = find(&import(&after, &[loose]), "item-skill-text");
    assert!(!library::path_of(&after, &entry).unwrap().join("item-skill-text.log").exists(), "the exact scope ended");
}

#[test]
fn share_logs_only_a_rewritten_log_says_so() {
    let t = tmp("share-logs-only");
    let dirs = DataDirs::at(t.0.join("data"));
    let (r, at, req) = entry_with_its_log(&t.0, &dirs);
    put(&at, "item-skill-text.log", b"Loaded item-skill-text 0.3.0\nHook counts: calls=12\n");
    for e in [pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap_err(), pack::mod_archive(&dirs, &r, &t.0.join("s.zip")).unwrap_err()] {
        assert_eq!(e.code, ErrorCode::HashMismatch, "{e:?}");
        assert_eq!(e.detail.as_ref().unwrap()["onlyLogs"], true, "only the imported log was rewritten");
    }
    put(&at, "item-skill-text.ini", b"[Text]\nshow=3\n");
    let e = pack::mod_archive(&dirs, &r, &t.0.join("s.zip")).unwrap_err();
    assert_eq!(e.detail.as_ref().unwrap()["onlyLogs"], false, "a setting changed too");
}

/// A server with free-airborne-architect (a data pack that makes a skill free) and night-owl, both put there from the
/// Library on the server's Mods page (launcher-placed), and the creator's pack built for it.
fn server_with_architect(t: &Path, dirs: &DataDirs) -> (kiln_manage::server::instance::ServerInstance, PathBuf, PathBuf) {
    let pid = creator(dirs, t);
    let built = pack::build(dirs, &request(&pid, t, "1.0.0"), &t.join("out"), &mut NoProgress).unwrap();
    let server = t.join("server");
    put(&server, "enshrouded_server.json", br#"{ "name": "Isles", "queryPort": 15637 }"#);
    std::fs::create_dir_all(server.join("kiln/mods")).unwrap();
    let inst = kiln_manage::server::instance::steam_instance("pack-safe", &server, None);
    let faa = t.join("src/free-airborne-architect");
    put(&faa, "kiln.mod.json", br#"{ "id": "free-airborne-architect", "name": "Free Airborne Architect", "version": "1.0.0", "apiVersion": "0.2", "side": "both", "clients": "kiln" }"#);
    put(&faa, "content/skills.json", br#"{"format":1,"skills":{"0x4475e8dd":{"costs":0}}}"#);
    let owl = kiln_mod(t, "night-owl", "1.0.0");
    let refs = import(dirs, &[faa, owl]);
    kiln_manage::server::add::add(dirs, &inst, &refs, &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/free-airborne-architect/content/skills.json").is_file());
    (inst, server, built.file)
}

#[test]
fn a_pack_install_on_a_server_never_takes_off_a_mod_that_changes_skill_costs_without_an_ask() {
    let t = tmp("server-safe");
    let dirs = DataDirs::at(t.0.join("data"));
    let (inst, server, file) = server_with_architect(&t.0, &dirs);
    let sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: file, sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: true, modpack_out: None, answers: Default::default(),
    };
    // the pack does not list free-airborne-architect: taking it off resets every talent tree bought at its prices
    let e = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["skillCosts"][0]["id"], "free-airborne-architect", "{e:?}");
    // nothing changed before the yes
    assert!(server.join("kiln/mods/free-airborne-architect/content/skills.json").is_file());
    assert!(server.join("kiln/mods/night-owl").is_dir());
    assert!(!server.join("kiln/mods/alpha").exists());
}

#[test]
fn a_pack_install_on_a_server_backs_up_what_it_takes_off_keeps_what_the_player_keeps_and_undo_puts_it_back() {
    use kiln_manage::server::manage::{self, ExactOptions, ModTarget};
    use kiln_manage::manifest::ModKind;
    let t = tmp("server-undo");
    let dirs = DataDirs::at(t.0.join("data"));
    let (inst, server, file) = server_with_architect(&t.0, &dirs);
    let mut sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: file, sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: true, modpack_out: None, answers: Default::default(),
    };
    // Kiln.Admin, even with a launcher marker: it comes and goes with Kiln, never with a pack
    put(&server, "kiln/mods/kiln-admin/kiln.mod.json", br#"{ "id": "kiln-admin", "version": "0.2.0", "apiVersion": "0.2", "entryAssembly": "Kiln.Admin.dll", "side": "server" }"#);
    put(&server, "kiln/mods/kiln-admin/.kiln-source.json",
        br#"{ "format": 1, "library": { "kind": "kiln", "id": "kiln-admin", "version": "0.2.0", "hash": "x" }, "synced": "2026-12-06T00:00:00Z", "by": "test" }"#);
    // the preview: the pack's mods go on, the launcher's others come off, the one that changes skill costs marked
    let plan = pack::plan_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    let on: Vec<&str> = plan.plan.add.iter().map(|i| i.entry.id.as_str()).collect();
    assert_eq!(on, ["alpha", "pack.ember-run"]);
    let off: Vec<(&str, bool)> = plan.plan.remove.iter().map(|m| (m.id.as_str(), !m.effects.skill_costs.is_empty())).collect();
    assert_eq!(off, [("free-airborne-architect", true), ("night-owl", false)]);
    assert!(!server.join("kiln/mods/alpha").exists(), "the preview changes nothing");

    // "Keep Free Airborne Architect": it stays, the others go into the backups (never deleted), the pack goes in
    sreq.answers = ExactOptions { keep: vec![ModTarget { kind: Some(ModKind::Kiln), folder: "free-airborne-architect".into() }], ..Default::default() };
    let r = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/free-airborne-architect/content/skills.json").is_file(), "kept");
    assert_eq!(r.kept, ["Free Airborne Architect"]);
    assert!(!server.join("kiln/mods/night-owl").exists());
    assert!(server.join("kiln/mods/alpha").is_dir() && server.join("kiln/mods/pack.ember-run").is_dir());
    let removed: Vec<&str> = r.removed.iter().map(|m| m.id.as_str()).collect();
    assert_eq!(removed, ["night-owl"]);
    let backup = r.backup.clone().expect("a backup of what came off");
    assert!(dirs.root.join("backups/server-mods").join(&backup).join("files/kiln/mods/night-owl/kiln.mod.json").is_file());
    // Undo puts night-owl back
    manage::undo(&dirs, &inst, &backup, &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/night-owl/kiln.mod.json").is_file());

    // the yes: free-airborne-architect comes off into the backups too, and Undo brings it back
    sreq.answers = ExactOptions { skill_costs: true, ..Default::default() };
    let r = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    let mut removed: Vec<&str> = r.removed.iter().map(|m| m.id.as_str()).collect();
    removed.sort();
    assert_eq!(removed, ["free-airborne-architect", "night-owl"]);
    assert!(!server.join("kiln/mods/free-airborne-architect").exists());
    manage::undo(&dirs, &inst, r.backup.as_deref().unwrap(), &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/free-airborne-architect/content/skills.json").is_file());
    assert!(server.join("kiln/mods/kiln-admin/kiln.mod.json").is_file(), "Kiln.Admin stays");

    // the same pack again with nothing risky to take off: no ask, nothing removed
    std::fs::remove_dir_all(server.join("kiln/mods/free-airborne-architect")).unwrap();
    std::fs::remove_dir_all(server.join("kiln/mods/night-owl")).unwrap();
    sreq.answers = Default::default();
    let r = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    assert!(r.removed.is_empty() && r.backup.is_none(), "{r:?}");
}

#[test]
fn a_pack_that_adds_a_mod_that_changes_characters_asks_before_anything_changes() {
    let t = tmp("server-chars");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = t.0.clone();
    let refs = import(&dirs, &[kiln_mod(&src, "alpha", "1.0.0"), kiln_mod(&src, "kiln-kindred-flame", "0.2.0")]);
    let mut p = profile::create(&dirs, "Flame run", None).unwrap();
    p.mods.kiln = vec![pm(&find(&refs, "alpha"), true), pm(&find(&refs, "kiln-kindred-flame"), true)];
    profile::save(&dirs, &p).unwrap();
    let req = BuildRequest { profile: p.id.clone(), version: "1.0.0".into(), ..Default::default() };
    let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    let server = t.0.join("server");
    put(&server, "enshrouded_server.json", br#"{ "name": "Isles" }"#);
    std::fs::create_dir_all(server.join("kiln/mods")).unwrap();
    let inst = kiln_manage::server::instance::steam_instance("pack-chars", &server, None);
    let mut sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: built.file, sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: false, modpack_out: None, answers: Default::default(),
    };
    let e = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["changesCharacters"][0]["id"], "kiln-kindred-flame");
    assert!(!server.join("kiln/mods/alpha").exists(), "nothing changed before the yes");
    sreq.answers.changes_characters = true;
    pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/kiln-kindred-flame").is_dir() && server.join("kiln/mods/alpha").is_dir());
}

/// (0.2.0-dev.32.25 review) What can fail on the pack's content (its game settings, its overrides) is checked before a
/// mod comes off; a failure after the removals puts them back.
#[test]
fn a_pack_install_that_fails_after_the_asks_leaves_the_servers_mods_where_they_were() {
    use kiln_manage::server::manage::ExactOptions;
    let t = tmp("server-fail");
    let dirs = DataDirs::at(t.0.join("data"));
    let (inst, server, file) = server_with_architect(&t.0, &dirs);
    let sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: file, sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: true, modpack_out: None, answers: ExactOptions { skill_costs: true, ..Default::default() },
    };
    let as_it_was = |e: &kiln_manage::Error, why: &str| {
        assert!(server.join("kiln/mods/free-airborne-architect/content/skills.json").is_file(), "{why}: {e:?}");
        assert!(server.join("kiln/mods/night-owl/kiln.mod.json").is_file(), "{why}: {e:?}");
    };
    // the server's settings file is broken: the pack's game settings can't go in, so nothing comes off
    put(&server, "enshrouded_server.json", br#"{ "name": "Isles", "#);
    let e = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap_err();
    as_it_was(&e, "a settings file the pack can't edit");
    assert!(!server.join("kiln/mods/alpha").exists(), "nothing changed: {e:?}");
    put(&server, "enshrouded_server.json", br#"{ "name": "Isles", "queryPort": 15637 }"#);
    // a config file the pack's override can't be merged into: the same
    put(&server, "kiln/config/alpha.json", b"{ \"range\": ");
    let e = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap_err();
    as_it_was(&e, "a config file the override can't merge into");
    assert!(!server.join("kiln/mods/alpha").exists(), "nothing changed: {e:?}");
    std::fs::remove_dir_all(server.join("kiln/config")).unwrap();
    // a failure once the mods moved (the config folder can't be made): what came off goes back
    put(&server, "kiln/config", b"not a folder");
    let e = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap_err();
    assert!(server.join("kiln/mods/alpha").is_dir(), "the pack's mods went on, so the failure came after the removals: {e:?}");
    as_it_was(&e, "a write that fails after the removals");
    assert!(std::fs::read_dir(dirs.root.join("backups/server-mods")).map_or(true, |d| d.count() == 0), "everything came back from the backup");
}

/// (0.2.0-dev.32.25 review) A mod made for the game client only that the pack lists for the server too is not placed
/// there, and the result says so (left out); a "both" mod beside it goes on.
#[test]
fn a_client_only_mod_a_pack_lists_for_the_server_is_named_as_left_out() {
    use kiln_manage::modpack::pack::{Env, Need};
    let t = tmp("server-client-only");
    let dirs = DataDirs::at(t.0.join("data"));
    let hud = t.0.join("src/hud-tweaks");
    put(&hud, "kiln.mod.json", br#"{ "id": "hud-tweaks", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "client" }"#);
    put(&hud, "M.dll", b"hud");
    let refs = import(&dirs, &[kiln_mod(&t.0, "alpha", "1.0.0"), hud]);
    let mut p = profile::create(&dirs, "Hud run", None).unwrap();
    p.mods.kiln = vec![pm(&find(&refs, "alpha"), true), pm(&find(&refs, "hud-tweaks"), true)];
    profile::save(&dirs, &p).unwrap();
    let mut req = BuildRequest { profile: p.id.clone(), version: "1.0.0".into(), ..Default::default() };
    req.env.insert("hud-tweaks".into(), Env { client: Need::Required, server: Need::Required });
    let built = pack::build(&dirs, &req, &t.0.join("out"), &mut NoProgress).unwrap();
    let server = t.0.join("server");
    put(&server, "enshrouded_server.json", br#"{ "name": "Isles" }"#);
    std::fs::create_dir_all(server.join("kiln/mods")).unwrap();
    let inst = kiln_manage::server::instance::steam_instance("pack-client-only", &server, None);
    let sreq = pack::ServerInstallRequest {
        source: ModpackSource::Path { path: built.file, sha256: None }, consent: true, allow_http: false,
        optional: BTreeMap::new(), settings: false, modpack_out: None, answers: Default::default(),
    };
    let r = pack::install_server(&dirs, &inst, &sreq, &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/alpha").is_dir(), "the both-sides mod goes on");
    assert!(!server.join("kiln/mods/hud-tweaks").exists());
    assert_eq!(r.left_out, ["hud-tweaks"], "{r:?}");
}
