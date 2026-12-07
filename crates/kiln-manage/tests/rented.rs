//! A rented server's whole flow (AlphaNovaLight's request, 0.2.0-dev.31.33) on a host that is a folder here
//! (kiln_manage::rented::localfs): the Mods page's own logic runs on the mirror, the plan says what changes before
//! anything is written, a backup keeps what a change replaces or removes, and Kiln goes up from a runtime bundle
//! without its .exe files, the loader second to last and the receipt last.
use kiln_manage::bundle::{self, CreateOptions};
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::pe::build_test_dll;
use kiln_manage::rented::localfs::LocalFs;
use kiln_manage::rented::mirror::Layout;
use kiln_manage::rented::ops::{self, Request};
use kiln_manage::rented::plan::Change;
use kiln_manage::rented::transport::Session;
use kiln_manage::rented::{kiln, Auth, Protocol, RentedSpec};
use kiln_manage::task::NoProgress;
use kiln_manage::ErrorCode;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-rented-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}
fn spec() -> RentedSpec {
    RentedSpec { host: "203.0.113.9".into(), port: 21, protocol: Protocol::FtpsExplicit, user: "u".into(), auth: Auth::Password, dir: "/".into(),
        pin: None, plain_ok: false, limit_kib: 0, panel_url: None }
}
fn session(host: &Path) -> Session {
    Session::new(Box::new(LocalFs::new(host.to_path_buf())), 0)
}
fn import_kiln_mod(dirs: &DataDirs, root: &Path, id: &str, version: &str) -> LibraryRef {
    let d = root.join(format!("src/{id}-{version}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "server" }}"#).as_bytes());
    put(&d, "M.dll", format!("{id} {version}").as_bytes());
    let r = library::import(dirs, &[d], &mut NoProgress).unwrap();
    r.imported.into_iter().chain(r.existing).find(|x| x.kind == ModKind::Kiln && x.id == id).unwrap()
}
/// The host: Night Owl's folder put there by hand (FTP), a ShroudForge mod in mods/, the game's own files.
fn host(root: &Path) -> PathBuf {
    let h = root.join("host");
    put(&h, "enshrouded_server.json", b"{\"name\":\"rented\"}");
    put(&h, "enshrouded_server.exe", b"");
    put(&h, "savegame/3ad85aea", b"world");
    put(&h, "kiln/mods/by-hand/kiln.mod.json", br#"{ "id": "by-hand", "version": "0.9.0", "apiVersion": "0.2", "entryAssembly": "H.dll" }"#);
    put(&h, "kiln/mods/by-hand/H.dll", b"hand placed");
    h
}

#[test]
fn mods_go_up_switch_and_come_off_with_a_plan_first_and_a_backup_kept() {
    let t = tmp("mods");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    let st = ops::status_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &mut NoProgress).unwrap();
    assert_eq!(st.loader, "none");
    assert!(st.kiln.is_none());
    assert_eq!(st.mods.iter().map(|m| m.folder.as_str()).collect::<Vec<_>>(), vec!["by-hand"]);

    // add from the Library: the plan first, the host unchanged
    let owl = import_kiln_mod(&dirs, &t.0, "night-owl", "1.0.0");
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Add { entries: vec![owl.clone()] }, &mut NoProgress).unwrap();
    assert_eq!(p.changes, vec![Change::Add { path: "kiln/mods/night-owl".into(), files: 3, bytes: p.upload_bytes }], "{p:#?}");
    assert!(p.notes.iter().any(|n| n.contains("host's panel")));
    assert!(!h.join("kiln/mods/night-owl").exists(), "a plan writes nothing");
    let a = ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert!(a.backup.is_some());
    assert_eq!(std::fs::read(h.join("kiln/mods/night-owl/M.dll")).unwrap(), b"night-owl 1.0.0");
    assert!(h.join("kiln/mods/night-owl/.kiln-source.json").is_file(), "synced with the Mods page's marker");
    assert!(a.status.mods.iter().any(|m| m.id == "night-owl" && m.source.as_ref() == Some(&owl)), "{:#?}", a.status.mods);
    // the same plan can't be written twice
    assert_eq!(ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap_err().code, ErrorCode::Conflict);

    // an update replaces the folder whole
    let owl2 = import_kiln_mod(&dirs, &t.0, "night-owl", "1.1.0");
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Add { entries: vec![owl2] }, &mut NoProgress).unwrap();
    assert!(matches!(&p.changes[..], [Change::Replace { path, .. }] if path == "kiln/mods/night-owl"), "{:?}", p.changes);
    ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(h.join("kiln/mods/night-owl/M.dll")).unwrap(), b"night-owl 1.1.0");

    // switch the hand-placed one off, then remove it: a backup keeps it, and puts it back
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Enable { folder: "by-hand".into(), enabled: false, options: Default::default() }, &mut NoProgress).unwrap();
    assert_eq!(p.changes, vec![Change::SwitchOff { path: "kiln/mods/by-hand".into() }]);
    ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert!(h.join("kiln/mods/by-hand/.disabled").is_file());
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Remove { folder: "by-hand".into() }, &mut NoProgress).unwrap();
    assert_eq!(p.changes, vec![Change::Remove { path: "kiln/mods/by-hand".into(), files: 3 }]);
    let a = ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert!(!h.join("kiln/mods/by-hand").exists());
    let name = a.backup.unwrap();
    let kept = dirs.backups().join("rented/gtx").join(&name).join("files/kiln/mods/by-hand/H.dll");
    assert_eq!(std::fs::read(kept).unwrap(), b"hand placed");
    let list = ops::backups(&dirs, "gtx").unwrap();
    assert_eq!(list[0].name, name);
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Restore { backup: name }, &mut NoProgress).unwrap();
    assert_eq!(p.changes, vec![Change::Add { path: "kiln/mods/by-hand".into(), files: 3, bytes: p.upload_bytes }]);
    ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(h.join("kiln/mods/by-hand/H.dll")).unwrap(), b"hand placed");
    assert!(h.join("kiln/mods/by-hand/.disabled").is_file(), "as it was before the removal");

    // nothing of the game's own files was touched, and nothing staged or parked is left
    assert_eq!(std::fs::read(h.join("enshrouded_server.json")).unwrap(), b"{\"name\":\"rented\"}");
    assert_eq!(std::fs::read(h.join("savegame/3ad85aea")).unwrap(), b"world");
    let mut stray = Vec::new();
    for e in walk(&h) {
        if e.contains(".kiln-up-") || e.contains(".kiln-old-") || e.contains(".kiln-rm-") {
            stray.push(e);
        }
    }
    assert!(stray.is_empty(), "{stray:?}");
}

#[test]
fn a_discarded_plan_leaves_the_mirror_as_the_host_has_it() {
    let t = tmp("discard");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    let owl = import_kiln_mod(&dirs, &t.0, "night-owl", "1.0.0");
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &Request::Add { entries: vec![owl] }, &mut NoProgress).unwrap();
    assert!(layout.mirror().join("kiln/mods/night-owl").exists(), "the plan's working copy is the mirror");
    // a new status drops the waiting plan
    ops::status_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &mut NoProgress).unwrap();
    assert!(!layout.mirror().join("kiln/mods/night-owl").exists());
    assert_eq!(ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap_err().code, ErrorCode::Conflict);
    assert!(!h.join("kiln/mods/night-owl").exists());
}

fn walk(root: &Path) -> Vec<String> {
    let mut out = Vec::new();
    for e in std::fs::read_dir(root).unwrap().flatten() {
        let p = e.path();
        out.push(p.strip_prefix(root).unwrap().display().to_string());
        if p.is_dir() {
            out.extend(walk(&p).into_iter().map(|x| format!("{}/{x}", p.file_name().unwrap().to_string_lossy())));
        }
    }
    out
}

/// A runtime bundle as tools/package/stage.sh makes one: a Kiln proxy, the core, the .NET host and runtime (with
/// dotnet.exe, which a server never runs), a config file.
fn bundle_zip(root: &Path, tag: &str, core: &[u8]) -> PathBuf {
    let s = root.join(format!("stage-{tag}"));
    put(&s, "kiln-runtime.json", br#"{
  "format": 1, "kiln": "0.2.0-dev", "abi": 2, "api": "0.2.28", "dotnet": "10.0.14",
  "components": {
    "core": { "sides": ["server", "client"], "default": true },
    "sigdb-server": { "sides": ["server"], "default": true, "requires": ["core"] }
  },
  "config": ["kiln/kiln.json"]
}"#);
    let proxy = build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], format!("KilnProxy/2 0.2.0-dev+{tag}\0").as_bytes());
    put(&s, "core/dinput8.dll", &proxy);
    put(&s, "core/kiln/kiln-core.dll", core);
    put(&s, "core/kiln/kiln.json", b"{\n  \"policy\": \"verified-only\"\n}\n");
    put(&s, "core/kiln/host/Kiln.Host.dll", b"host");
    put(&s, "core/kiln/dotnet/dotnet.exe", b"MZ not for servers");
    put(&s, "core/kiln/dotnet/shared/Microsoft.NETCore.App/10.0.14/System.Runtime.dll", b"runtime");
    put(&s, "sigdb-server/kiln/sigdb/server.json", b"{\"symbols\":{}}");
    bundle::create(&s, &root.join(format!("out-{tag}")), &CreateOptions { source_date_epoch: 1_793_793_600, git: "f01d3a5".into() }).unwrap()
}

#[test]
fn kiln_goes_up_without_exe_files_loader_second_to_last_receipt_last_and_updates_keep_the_old_files() {
    let t = tmp("kiln");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    put(&h, "kiln/kiln.json", b"{ \"policy\": \"any\" }");
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    let v1 = bundle::import(&dirs, &bundle_zip(&t.0, "a", b"core one")).unwrap();
    let p = kiln::plan_at(&dirs, "gtx", layout.clone(), &mut s, &v1.version, &mut NoProgress).unwrap();
    assert_eq!(p.what, "kiln");
    let paths: Vec<&str> = p.changes.iter().flat_map(|c| c.places()).collect();
    assert!(paths.contains(&"dinput8.dll") && paths.contains(&"kiln/kiln-core.dll") && paths.contains(&"kiln/.install.json"), "{paths:?}");
    assert!(!paths.iter().any(|p| p.ends_with(".exe")), "{paths:?}");
    assert!(!paths.contains(&"kiln/kiln.json"), "a config file the server has stays as it is");
    assert!(p.notes.iter().any(|n| n.contains(".exe")));
    assert!(!h.join("dinput8.dll").exists(), "a plan writes nothing");
    let st = kiln::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert_eq!(st.kiln.as_ref().map(|k| k.version.as_str()), Some(v1.version.as_str()));
    assert_eq!(st.loader, "kiln");
    assert_eq!(std::fs::read(h.join("kiln/kiln-core.dll")).unwrap(), b"core one");
    assert!(!h.join("kiln/dotnet/dotnet.exe").exists());
    assert_eq!(std::fs::read(h.join("kiln/kiln.json")).unwrap(), b"{ \"policy\": \"any\" }");
    let receipt = kiln_manage::install::read_receipt(&h).unwrap().unwrap();
    assert!(receipt.files.iter().all(|f| !f.path.ends_with(".exe")));
    assert!(h.join("kiln/sigdb/builds/server").is_dir(), "the standard folders");

    // an update: only what changed goes up; the old file goes to kiln/backups on the host
    let v2 = bundle::import(&dirs, &bundle_zip(&t.0, "b", b"core two")).unwrap();
    let p = kiln::plan_at(&dirs, "gtx", layout.clone(), &mut s, &v2.version, &mut NoProgress).unwrap();
    let paths: Vec<&str> = p.changes.iter().flat_map(|c| c.places()).collect();
    assert!(paths.contains(&"kiln/kiln-core.dll") && !paths.contains(&"kiln/host/Kiln.Host.dll"), "{paths:?}");
    kiln::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(h.join("kiln/kiln-core.dll")).unwrap(), b"core two");
    let backups: Vec<PathBuf> = std::fs::read_dir(h.join("kiln/backups")).unwrap().flatten().map(|e| e.path()).collect();
    assert_eq!(backups.len(), 1, "the first install replaced nothing: {backups:?}");
    assert!(backups.iter().any(|b| std::fs::read(b.join("kiln/kiln-core.dll")).ok().as_deref() == Some(b"core one")), "{backups:?}");
    assert!(walk(&h).iter().all(|p| ![".kiln-up-", ".kiln-old-", ".kiln-rm-"].iter().any(|t| p.contains(t))), "{:?}", walk(&h));
}

#[test]
fn another_loaders_dinput8_is_never_replaced() {
    let t = tmp("loader");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    put(&h, "dinput8.dll", &build_test_dll(&["DirectInput8Create"], b"someone else's loader"));
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    let v1 = bundle::import(&dirs, &bundle_zip(&t.0, "a", b"core one")).unwrap();
    let e = kiln::plan_at(&dirs, "gtx", layout, &mut s, &v1.version, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused, "{e:?}");
    assert!(e.message.contains("by hand"), "{}", e.message);
}

#[test]
fn kilnwarden_on_the_server_is_named_with_its_own_https_address_only() {
    let t = tmp("kilnwarden");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    put(&h, "kiln/mods/kilnwarden/kiln.mod.json", br#"{ "id": "kilnwarden", "version": "0.1.5", "apiVersion": "0.2", "entryAssembly": "K.dll" }"#);
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    for (public, want) in [("https://panel.example.org/", Some("https://panel.example.org/")), ("javascript:alert(1)", None), ("https://a b/", None)] {
        put(&h, "kiln/data/kilnwarden/launcher-endpoint.json", serde_json::json!({ "public": public }).to_string().as_bytes());
        let st = ops::status_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &mut NoProgress).unwrap();
        assert_eq!(st.kilnwarden.as_deref(), Some("0.1.5"));
        assert_eq!(st.kilnwarden_url.as_deref(), want, "{public}");
    }
}

/// (0.2.0-dev.32.26) The Mods page's change of several mods at once on a rented server (a multi-select removal, "Match a
/// profile"): one plan, removals and adds together, a backup of everything it removes or replaces; copies put there by
/// hand and mods that change skill costs go on the player's yes only.
#[test]
fn a_change_of_several_mods_is_one_plan_and_asks_for_copies_put_there_by_hand_first() {
    use kiln_manage::server::manage::{ModTarget, RemoveOptions};
    let t = tmp("change");
    let dirs = DataDirs::at(t.0.join("data"));
    let h = host(&t.0);
    put(&h, "kiln/mods/free-arch/kiln.mod.json", br#"{ "id": "free-arch", "version": "1.0.0", "apiVersion": "0.2", "side": "both" }"#);
    put(&h, "kiln/mods/free-arch/content/arch.json", br#"{ "skills": { "0x4475e8dd": { "costs": 0 } } }"#);
    let layout = Layout::new(t.0.join("srv"));
    let mut s = session(&h);
    ops::status_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &mut NoProgress).unwrap();
    // switching it off is the same for the game at the next join: asked first too (dev.32.26 review)
    let off = |yes: bool| Request::Enable { folder: "free-arch".into(), enabled: false,
        options: kiln_manage::server::manage::SwitchOptions { skill_costs: yes, ..Default::default() } };
    let e = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &off(false), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["skillCosts"][0]["id"], "free-arch");
    assert!(!layout.mirror().join("kiln/mods/free-arch/.disabled").exists());
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &off(true), &mut NoProgress).unwrap();
    assert_eq!(p.what, "disable");
    // (the next plan drops this one: the mirror goes back to the host's state)
    let owl = import_kiln_mod(&dirs, &t.0, "night-owl", "1.0.0");
    let remove = vec![ModTarget { kind: Some(ModKind::Kiln), folder: "by-hand".into() }, ModTarget { kind: None, folder: "free-arch".into() }];
    let change = |opts: RemoveOptions| Request::Change { add: vec![owl.clone()], remove: remove.clone(), replace_by_hand: false,
        remove_options: opts, changes_characters: false };
    let e = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &change(RemoveOptions::default()), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["skillCosts"][0]["id"], "free-arch");
    assert!(layout.mirror().join("kiln/mods/by-hand").exists(), "a refused change leaves the mirror as the host has it");
    let p = ops::plan_at(&dirs, "gtx", layout.clone(), &mut s, &change(RemoveOptions { by_hand: true, skill_costs: true }), &mut NoProgress).unwrap();
    assert_eq!(p.what, "change");
    let places: Vec<String> = p.places().iter().map(|r| r.as_str().to_string()).collect();
    assert_eq!(places, ["kiln/mods/by-hand", "kiln/mods/free-arch", "kiln/mods/night-owl"], "{p:#?}");
    let a = ops::apply_at(&dirs, "gtx", &spec(), layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
    assert!(!h.join("kiln/mods/by-hand").exists() && !h.join("kiln/mods/free-arch").exists());
    assert!(h.join("kiln/mods/night-owl/M.dll").is_file());
    let kept = dirs.backups().join("rented/gtx").join(a.backup.unwrap()).join("files/kiln/mods/free-arch/content/arch.json");
    assert!(kept.is_file(), "the backup keeps what the change removed");
}
