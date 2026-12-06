//! Runtime bundles and the installer on fake game folders (temp dirs): determinism, verify, zip-slip, proxy
//! classification table, chain entry + backup + receipt, upgrade, uninstall byte-identical, rollback.
#![cfg(feature = "zip")]

use kiln_manage::bundle::{self, CreateOptions};
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::install::{self, InstallOptions};
use kiln_manage::pe::build_test_dll;
use kiln_manage::task::NoProgress;
use kiln_manage::{ErrorCode, chain, hash, paths::DataDirs};
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
/// What writing the receipt gives when a folder stands where its temporary file goes (`kiln/.install.json.tmp`): an
/// I/O error on Linux (EISDIR); Windows answers opening a folder as a file with "access denied", a permission error.
const BLOCKED_TEMP_FILE: ErrorCode = if cfg!(windows) { ErrorCode::Permission } else { ErrorCode::Io };

fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-install-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p)
}

fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

fn kiln_proxy(version: &str) -> Vec<u8> {
    build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], format!("KilnProxy/2 {version}\0").as_bytes())
}

/// A staging folder like tools/package/stage.sh writes.
fn stage(root: &Path, version_tag: &str, with_old_file: bool) -> PathBuf {
    let s = root.join(format!("stage-{version_tag}"));
    put(&s, "kiln-runtime.json", br#"{
  "format": 1, "kiln": "0.2.0-dev", "abi": 2, "api": "0.2.0", "dotnet": "10.0.14",
  "components": {
    "core": { "sides": ["server", "client"], "default": true, "description": "proxy, core, host" },
    "sigdb-server": { "sides": ["server"], "default": true, "requires": ["core"] },
    "sigdb-client": { "sides": ["client"], "default": true, "requires": ["core"] },
    "emf": { "sides": ["server", "client"], "default": true, "requires": ["core"] },
    "samples": { "sides": ["server"], "default": false, "requires": ["core"] }
  },
  "builds": { "client": [ { "sha256": "ce6fdba63e27744943b695921383a29133285d359e07671f6ca33a47e2147618", "steamBuild": "26404966" } ] },
  "config": ["kiln/kiln.json"]
}"#);
    put(&s, "core/dinput8.dll", &kiln_proxy(&format!("0.2.0-dev+{version_tag}")));
    put(&s, "core/kiln/kiln-core.dll", format!("core {version_tag}").as_bytes());
    put(&s, "core/kiln/kiln.json", b"{\n  \"policy\": \"verified-only\"\n}\n");
    put(&s, "core/kiln/host/Kiln.Host.dll", b"host");
    if with_old_file {
        put(&s, "core/kiln/services/kiln-old.dll", b"old service");
        put(&s, "core/kiln/services/kiln-edited.dll", b"edited service");
    }
    put(&s, "sigdb-client/kiln/sigdb/client.json", b"{\"symbols\":{}}");
    put(&s, "sigdb-server/kiln/sigdb/server.json", b"{\"symbols\":{}}");
    put(&s, "emf/kiln/plugins/kiln-emf.dll", b"emf plugin");
    put(&s, "samples/kiln/mods/hello/Hello.dll", b"hello sample");
    s
}

fn client(dir: &Path) -> GameInstall {
    GameInstall {
        id: "g-test".into(),
        kind: GameKind::Client,
        path: dir.to_path_buf(),
        exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID,
        library: None,
        platform: Platform::Proton,
        prefix: None,
        build_id: Some("26404966".into()),
        exe_sha256: None,
        steam_flavor: None,
        path_mode: PathMode::Copy,
        source: "manual".into(),
    }
}

fn opts(epoch: i64, git: &str) -> CreateOptions {
    CreateOptions { source_date_epoch: epoch, git: git.into() }
}

/// Every file below `dir` except kiln/ -> sha256 (what "the original game folder" means for uninstall).
fn outside_kiln(dir: &Path) -> Vec<(String, String)> {
    let mut v = Vec::new();
    for e in std::fs::read_dir(dir).unwrap().flatten() {
        let n = e.file_name().to_string_lossy().into_owned();
        if n != "kiln" && e.file_type().unwrap().is_file() {
            v.push((n, hash::sha256_file(&e.path()).unwrap().0));
        }
    }
    v.sort();
    v
}

/// A later bundle can bring the same bytes as a pre-Kiln original. Uninstall must not delete that original after
/// accepting it in place as its only surviving recovery source.
#[test]
fn uninstall_keeps_an_original_already_in_place_when_backups_are_gone() {
    let t = tmp("original-in-place");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    put(&game, "kiln/kiln-core.dll", b"core b");
    let inst = client(&game);
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    let b = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core b");
    assert!(r.replaced.iter().any(|r| r.path == "kiln/kiln-core.dll" && r.sha256 == hash::sha256_hex(b"core b")));
    std::fs::remove_dir_all(game.join("kiln/backups")).unwrap();
    std::fs::remove_dir_all(dirs.backups().join("install").join(&r.install_id)).unwrap();
    let report = install::uninstall_report(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).ok().as_deref(), Some(b"core b".as_slice()),
        "an original accepted in place must remain: {report:?}");
    assert!(report.warnings.is_empty(), "no missing ShroudForge helper: {report:?}");
    assert!(!game.join("dinput8.dll").exists());
    assert!(!game.join("kiln/.install.json").exists());
}

/// Build packs (docs/kiln/build-packs.md) are Kiln's downloaded data, not the player's: an update keeps them (the next
/// sync drops the ones for another Kiln), an uninstall removes them with the engine profiles they landed, and leaves a
/// file Kiln's own catalog holds alone.
#[test]
fn uninstall_removes_build_packs_and_what_they_landed() {
    let t = tmp("build-packs");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let inst = client(&game);
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&game, "kiln/packs/p/installed.json", b"{\"format\": 1}");
    put(&game, "kiln/packs/p/kiln-pack.json", b"{}");
    put(&game, "kiln/packs/.sync.json", b"{}");
    // an update keeps the packs
    let b = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(game.join("kiln/packs/p/installed.json").is_file(), "an update keeps installed packs");
    let landed = br#"{"id": "p", "target": "enshrouded.exe", "image": {"sha256": "x"}}"#;
    put(&game, "kiln/sigdb/engine/client/12345679.json", landed);
    put(&game, "kiln/sigdb/engine/client/26404966.json", b"{\"id\": \"kiln's own\"}");
    let ledger = serde_json::json!({"format": 1, "files": [{"path": "kiln/sigdb/engine/client/12345679.json",
        "sha256": hash::sha256_hex(landed), "pack": "p", "exe": "x"}]});
    put(&game, "kiln/packs/.landed.json", ledger.to_string().as_bytes());
    let report = install::uninstall_report(&dirs, &inst, &mut NoProgress).unwrap();
    assert!(!game.join("kiln/packs").exists(), "uninstall removes kiln/packs: {report:?}");
    assert!(!game.join("kiln/sigdb/engine/client/12345679.json").exists(), "and the profile a pack landed");
    assert!(game.join("kiln/sigdb/engine/client/26404966.json").is_file(), "a file no pack wrote stays");
    assert!(report.warnings.is_empty(), "{report:?}");
}

#[test]
fn installed_core_receipt_and_profile_reader_follow_install_update_repair_and_rollback() {
    use kiln_manage::{library, manifest::ModKind, profile};
    let t = tmp("core-reader-lifecycle");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let inst = client(&game);
    let make = |tag: &str, reader: u32, epoch, git| {
        let s = stage(&t.0, tag, false);
        let file = s.join("kiln-runtime.json");
        let mut doc: serde_json::Value = serde_json::from_slice(&std::fs::read(&file).unwrap()).unwrap();
        doc["profileReader"] = reader.into();
        std::fs::write(file, serde_json::to_vec(&doc).unwrap()).unwrap();
        let zip = bundle::create(&s, &t.0.join("out"), &opts(epoch, git)).unwrap();
        bundle::import(&dirs, &zip).unwrap()
    };
    let a = make("a", 1, 1_793_793_600, "aaaaaaa");
    let b = make("b", 2, 1_793_880_000, "bbbbbbb");
    let src = t.0.join("map");
    put(&src, "mod.json", br#"{"id":"map","name":"Map","version":"1.0.0","dll":"m.dll"}"#);
    put(&src, "m.dll", &build_test_dll(&["GreeneyeModStart"], b"test mod"));
    let imported = library::import(&dirs, &[src], &mut NoProgress).unwrap();
    let r = imported.imported.iter().find(|r| r.kind == ModKind::Greeneye).unwrap();
    let mut p = profile::create(&dirs, "Reader lifecycle", None).unwrap();
    p.mods.greeneye.push(profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true });
    let p = profile::save(&dirs, &p).unwrap();
    let check = |expected: &bundle::RuntimeBundle, reader: u32| {
        let rec = install::read_receipt(&game).unwrap().unwrap();
        assert_eq!(rec.runtime.version, expected.version);
        let manifest = bundle::read(&expected.file).unwrap();
        let installed = rec.files.iter().find(|f| f.path == "kiln/kiln-core.dll").unwrap();
        let shipped = manifest.files.iter().find(|f| f.path == installed.path).unwrap();
        assert_eq!(installed.sha256, shipped.sha256);
        assert_eq!(hash::sha256_file(&game.join(&installed.path)).unwrap().0, installed.sha256);
        profile::refresh_active(&dirs, &inst).unwrap();
        let file = profile::read_game_profile(&game).unwrap().unwrap();
        assert_eq!(file.mods.greeneye[0].path.starts_with("../greeneye/"), reader >= 2, "{file:?}");
    };
    install::install(&dirs, &inst, &a.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    check(&a, 1);
    install::install(&dirs, &inst, &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    check(&b, 2);
    // A core that no longer matches its receipt must lose reader-2 trust until repair restores it.
    put(&game, "kiln/kiln-core.dll", b"hand changed core");
    profile::refresh_active(&dirs, &inst).unwrap();
    assert!(!profile::read_game_profile(&game).unwrap().unwrap().mods.greeneye[0].path.starts_with("../greeneye/"));
    install::install(&dirs, &inst, &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    check(&b, 2);
    install::rollback(&dirs, &inst, &a.version, &mut NoProgress).unwrap();
    check(&a, 1);
}

#[test]
fn every_compatibility_component_is_default_on_both_sides() {
    use kiln_manage::manifest::RunSide;
    let t = tmp("compat-defaults");
    let s = stage(&t.0, "compat", false);
    let manifest = s.join("kiln-runtime.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&manifest).unwrap()).unwrap();
    for (component, file) in [
        ("eml", "kiln/plugins/kiln-eml.dll"),
        ("shroudforge", "kiln/plugins/shroudforge/shroudforge-runtime.dll"),
        ("enshwick", "kiln/plugins/enshwick/enshwick.dll"),
    ] {
        m["components"][component] = serde_json::json!({"sides": ["server", "client"], "default": true, "requires": ["core"]});
        put(&s, &format!("{component}/{file}"), b"compatibility runtime");
    }
    std::fs::write(manifest, serde_json::to_vec(&m).unwrap()).unwrap();
    let zip = bundle::create(&s, &t.0.join("out"), &opts(1_793_793_600, "0f1ffa6")).unwrap();
    let m = bundle::verify(&zip, &mut NoProgress).unwrap();
    for (side, sigdb) in [(RunSide::Client, "sigdb-client"), (RunSide::Server, "sigdb-server")] {
        assert_eq!(install::select_components(&m, side, None).unwrap(), ["core", "emf", "eml", "enshwick", "shroudforge", sigdb]);
        let plan = install::plan(&m, side, None).unwrap();
        for comp in ["emf", "eml", "enshwick", "shroudforge"] {
            assert!(plan.iter().any(|f| f.component == comp), "{comp} missing for {side:?}");
        }
        // Explicit selections remain respected; the installer adds core once and deduplicates the request.
        assert_eq!(install::select_components(&m, side, Some(&["enshwick".into(), "enshwick".into()])).unwrap(), ["core", "enshwick"]);
    }
}

#[test]
fn bundles_are_deterministic_and_verified() {
    let t = tmp("det");
    let s = stage(&t.0, "a", false);
    let a = bundle::create(&s, &t.0.join("out1"), &opts(1_793_793_600, "0f1ffa6")).unwrap();
    let b = bundle::create(&s, &t.0.join("out2"), &opts(1_793_793_600, "0f1ffa6")).unwrap();
    assert_eq!(a.file_name().unwrap(), "kiln-runtime-0.2.0-dev+20261104.0f1ffa6.zip");
    assert_eq!(std::fs::read(&a).unwrap(), std::fs::read(&b).unwrap(), "two runs give byte-identical zips");
    let m = bundle::verify(&a, &mut NoProgress).unwrap();
    assert_eq!(m.version, "0.2.0-dev+20261104.0f1ffa6");
    assert_eq!(m.created.as_deref(), Some("2026-11-04T12:00:00Z"));
    assert!(m.files.windows(2).all(|w| w[0].path < w[1].path));
    assert!(m.files.iter().find(|f| f.path == "kiln/kiln.json").unwrap().config);
    assert_eq!(bundle::sides(&m).len(), 2);
    // client plan: core + sigdb-client + emf (default on both sides since 0.2.0-dev.18), no server sigdb
    let plan: Vec<String> = install::plan(&m, kiln_manage::manifest::RunSide::Client, None).unwrap().into_iter().map(|f| f.path).collect();
    assert!(plan.contains(&"kiln/sigdb/client.json".into()) && !plan.contains(&"kiln/sigdb/server.json".into()));
    assert!(plan.contains(&"kiln/plugins/kiln-emf.dll".into()));
    assert!(!plan.contains(&"kiln/mods/hello/Hello.dll".into()));
    // server plan: its defaults, no samples (not default)
    let plan: Vec<String> = install::plan(&m, kiln_manage::manifest::RunSide::Server, None).unwrap().into_iter().map(|f| f.path).collect();
    assert!(plan.contains(&"kiln/sigdb/server.json".into()) && plan.contains(&"kiln/plugins/kiln-emf.dll".into()));
    assert!(!plan.contains(&"kiln/mods/hello/Hello.dll".into()) && !plan.contains(&"kiln/sigdb/client.json".into()));
    assert_eq!(install::select_components(&m, kiln_manage::manifest::RunSide::Client, None).unwrap(), ["core", "emf", "sigdb-client"]);
    assert!(install::plan(&m, kiln_manage::manifest::RunSide::Client, Some(&["sigdb-server".into()])).is_err());
    // a tampered entry fails verification: same manifest, other bytes for one file
    let tampered = t.0.join("tampered.zip");
    {
        use std::io::{Read, Write};
        let mut src = zip::ZipArchive::new(std::fs::File::open(&a).unwrap()).unwrap();
        let mut w = zip::ZipWriter::new(std::fs::File::create(&tampered).unwrap());
        for i in 0..src.len() {
            let mut e = src.by_index(i).unwrap();
            let name = e.name().unwrap().to_string();
            let mut data = Vec::new();
            e.read_to_end(&mut data).unwrap();
            if name == "kiln/kiln-core.dll" {
                data[0] ^= 1;
            }
            w.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
            w.write_all(&data).unwrap();
        }
        w.finish().unwrap();
    }
    assert_eq!(bundle::verify(&tampered, &mut NoProgress).unwrap_err().code, ErrorCode::HashMismatch);
    // import and list
    let dirs = DataDirs::at(t.0.join("data"));
    let imported = bundle::import(&dirs, &a).unwrap();
    assert_eq!(imported.version, m.version);
    assert_eq!(bundle::list(&dirs).unwrap().len(), 1);
}

#[test]
fn a_shipped_bundle_is_copied_once_and_a_damaged_copy_is_replaced() {
    let t = tmp("shipped");
    let zip = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let dirs = DataDirs::at(t.0.join("data"));

    let first = bundle::import_shipped(&dirs, &zip).unwrap().expect("first start: copied");
    assert_eq!(bundle::list(&dirs).unwrap().len(), 1);
    assert!(bundle::import_shipped(&dirs, &zip).unwrap().is_none(), "second start: nothing to do");

    let copy = dirs.runtime().join(bundle::file_name(&first.version));
    std::fs::write(&copy, b"not a zip").unwrap();
    assert!(bundle::list(&dirs).unwrap().is_empty());
    assert!(bundle::import_shipped(&dirs, &zip).unwrap().is_some(), "a damaged copy comes back");
    assert_eq!(bundle::list(&dirs).unwrap()[0].version, first.version);

    std::fs::write(t.0.join("bad.zip"), b"not a zip").unwrap();
    assert!(bundle::import_shipped(&dirs, &t.0.join("bad.zip")).is_err());
}

#[test]
fn unsafe_zip_entries_are_refused() {
    use std::io::Write;
    let t = tmp("slip");
    let z = t.0.join("evil.zip");
    let mut w = zip::ZipWriter::new(std::fs::File::create(&z).unwrap());
    let o = zip::write::SimpleFileOptions::default();
    let manifest = r#"{"format":1,"version":"0.2.0-dev+20261104.0f1ffa6","kiln":"0.2.0-dev","abi":2,"components":{"core":{"sides":["client"]}},"files":[{"path":"../evil.dll","size":1,"sha256":"ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb","component":"core"}]}"#;
    w.start_file("kiln-runtime.json", o).unwrap();
    w.write_all(manifest.as_bytes()).unwrap();
    w.start_file("../evil.dll", o).unwrap();
    w.write_all(b"a").unwrap();
    w.finish().unwrap();
    let e = bundle::verify(&z, &mut NoProgress).unwrap_err();
    assert!(matches!(e.code, ErrorCode::Refused | ErrorCode::Schema), "{e}");
    for bad in ["", "/abs", "a/../b", "a\\b", "C:/x", "a//b", "./a"] {
        assert!(bundle::safe_rel_path(bad).is_err(), "{bad:?}");
    }
    assert!(bundle::safe_rel_path("kiln/dotnet/host/fxr/10.0.14/hostfxr.dll").is_ok());
}

/// Windows drops trailing dots and spaces: `".. "` is `..` there, `"a."` is `a`. Refuse them on every platform, so a
/// bundle or modpack that works on Linux cannot escape or collide on Windows.
#[test]
fn names_windows_would_normalise_are_refused() {
    for bad in ["a/.. /b", ".. ", "a/...", "...", "a/b.", "a/b ", "a/ b /c", "a/. /b", ". ", "a./b", "kiln/x.dll.", "kiln/x.dll "] {
        let e = bundle::safe_rel_path(bad).unwrap_err();
        assert_eq!(e.code, ErrorCode::Refused, "{bad:?}");
    }
    // dots and spaces inside or at the start of a name are fine on every platform
    for ok in ["a b/c d.txt", " lead/x", "a.b/c..d", ".hidden/x", "x/.config", "name with spaces.dll", "a/..b", "a/b..c"] {
        assert!(bundle::safe_rel_path(ok).is_ok(), "{ok:?}");
    }
    // the same guard on a manifest listing and on a zip entry name
    let m = |path: &str| -> kiln_manage::bundle::RuntimeManifest {
        serde_json::from_value(serde_json::json!({
            "format": 1, "version": "0.2.0-dev+20261104.0f1ffa6", "kiln": "0.2.0-dev", "abi": 2,
            "components": { "core": { "sides": ["client"] } },
            "files": [{ "path": path, "size": 1, "sha256": "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb", "component": "core" }]
        })).unwrap()
    };
    assert!(bundle::validate(&m("kiln/ok.dll")).is_ok());
    assert!(bundle::validate(&m("kiln/.. /evil.dll")).is_err());
    assert!(bundle::validate(&m("kiln/evil.dll.")).is_err());
}

/// Paths a Windows folder cannot hold apart (case does not count there), or a file that is another path's folder: the
/// manifest is refused before a zip or a folder is installed from it, instead of the second file overwriting the first.
#[test]
fn paths_one_name_on_windows_are_refused() {
    let m = |paths: &[&str]| -> kiln_manage::bundle::RuntimeManifest {
        let files: Vec<_> = paths.iter().map(|p| serde_json::json!({ "path": p, "size": 1, "component": "core",
            "sha256": "ca978112ca1bbdcafac231b39a23dc4da786eff8147c4e72b9807785afee48bb" })).collect();
        serde_json::from_value(serde_json::json!({
            "format": 1, "version": "0.2.0-dev+20261104.0f1ffa6", "kiln": "0.2.0-dev", "abi": 2,
            "components": { "core": { "sides": ["client"] } }, "files": files
        })).unwrap()
    };
    for (bad, said) in [(&["kiln/A.dll", "kiln/a.dll"][..], "kiln/a.dll: the same name as kiln/A.dll"),
                        (&["Kiln/x.dll", "kiln/y.dll"][..], ""),
                        (&["kiln/X", "kiln/x/y.dll"][..], "kiln/x/y.dll: one of its folders is the file kiln/X"),
                        (&["kiln/x", "kiln/x/y.dll"][..], "kiln/x/y.dll: one of its folders is the file kiln/x")] {
        let r = bundle::validate(&m(bad));
        if said.is_empty() {
            // "Kiln/" and "kiln/" are one folder on Windows, and two files in it are fine
            assert!(r.is_ok(), "{bad:?}: {r:?}");
            continue;
        }
        let e = r.unwrap_err();
        assert_eq!(e.code, ErrorCode::Schema, "{bad:?}");
        assert!(e.message.contains(said), "{bad:?}: {}", e.message);
    }
    // names that only look alike stay apart
    assert!(bundle::validate(&m(&["kiln/a.dll", "kiln/a.dll.bak", "kiln/a/b.dll", "kiln/ab.dll"])).is_ok());
}

#[test]
fn repair_comments_emf_chain_entries_and_keeps_the_players_files() {
    let t = tmp("emf-repair");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let emf = build_test_dll(&["emf_loader_identity"], b"");
    put(&game, "kiln/chain/renamed.dll", &emf);
    put(&game, "emf/emf_core.dll", &build_test_dll(&[], b""));
    put(&game, "kiln/chain.ini", b"[chain]\nchain\\renamed.dll\nother.dll\n");
    put(&game, "dinput8-chain.ini", b"[EMF]\ncore = \"emf/emf_core.dll\" ; keep\nother.dll\n");
    let path = game.join("kiln/chain/renamed.dll");
    let absolute = if cfg!(windows) { path.display().to_string() } else { format!("Z:{}", path.display()) };
    put(&game, "kiln/chain/once.ini", format!("[chain]\n{absolute}\nother.dll\n").as_bytes());
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(chain::read(&game).unwrap().chain[0].path, "other.dll");
    assert_eq!(std::fs::read(game.join("kiln/chain/renamed.dll")).unwrap(), emf);
    for ini in ["kiln/chain.ini", "kiln/chain/once.ini", "dinput8-chain.ini"] {
        let text = std::fs::read_to_string(game.join(ini)).unwrap();
        assert!(text.contains("; kiln: EMF loader not needed:"), "{text}");
        assert!(text.contains("other.dll"));
    }
}

#[test]
fn repair_keeps_chain_encoding_and_only_edits_live_loader_lines() {
    let t = tmp("emf-chain-bytes");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let install = || install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let mut receipt = install();
    // The displaced original from a 32.22 receipt. Uninstall must still put it back.
    let emf = build_test_dll(&["emf_loader_identity"], b"");
    put(&game, "kiln/chain/displaced.dll", &emf);
    receipt.replaced.push(install::ReplacedFile { path: "dinput8.dll".into(), sha256: hash::sha256_hex(&emf), size: Some(emf.len() as u64),
        class: Some(install::ReplacedClass::Emf), action: install::ReplacedAction::Chained, chain_path: Some("kiln/chain/displaced.dll".into()),
        engine: None, backup: None });
    put(&game, "kiln/.install.json", &serde_json::to_vec(&receipt).unwrap());
    let utf16 = |s: &str| [0xfeff].into_iter().chain(s.encode_utf16()).flat_map(u16::to_le_bytes).collect::<Vec<_>>();
    let original = "[ Chain ]\r\nchain/displaced.dll\r\nother.dll\r\n[EMF]\r\nchain/displaced.dll";
    let disabled = original.replacen("chain/displaced.dll", "; kiln: EMF loader not needed: chain/displaced.dll", 1);
    put(&game, "kiln/chain.ini", &utf16(original));
    let shared = b"; player note: \x96\r\n[profile]\r\nemf_core.dll\r\n[chain]\r\nemf_core.dll";
    put(&game, "dinput8-chain.ini", shared);
    for _ in 0..2 {
        install();
        assert_eq!(std::fs::read(game.join("kiln/chain.ini")).unwrap(), utf16(&disabled));
        assert_eq!(std::fs::read(game.join("dinput8-chain.ini")).unwrap(), b"; player note: \x96\r\n[profile]\r\nemf_core.dll\r\n[chain]\r\n; kiln: EMF loader not needed: emf_core.dll");
        assert_eq!(std::fs::read(game.join("kiln/chain/displaced.dll")).unwrap(), emf);
    }
    install::uninstall(&dirs, &client(&game), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), emf);
}

#[test]
fn install_backs_up_emf_without_chaining_and_uninstall_restores_it() {
    let t = tmp("emf");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let emf = build_test_dll(&["DirectInput8Create", "emf_loader_identity", "emf_loader_play_once"], b"EMF loader");
    put(&game, "dinput8.dll", &emf);
    put(&game, "emf/mods/beastmaster/mod.json", b"{}");
    let before = outside_kiln(&game);
    let b1 = bundle::create(&stage(&t.0, "a", true), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let r = install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    // chain entry, backup, receipt
    let c = chain::read(&game).unwrap();
    assert!(c.chain.is_empty());
    assert!(!game.join("kiln/chain/emf-dinput8.dll").exists());
    let rep = &r.replaced[0];
    assert_eq!((rep.path.as_str(), rep.action, rep.class), ("dinput8.dll", install::ReplacedAction::BackedUp, Some(install::ReplacedClass::Emf)));
    assert_eq!(std::fs::read(game.join(rep.backup.as_ref().unwrap())).unwrap(), emf);
    assert_eq!(rep.sha256, hash::sha256_hex(&emf));
    let mirrored = dirs.backups().join("install").join(&r.install_id);
    assert!(std::fs::read_dir(&mirrored).unwrap().count() == 1);
    assert_eq!(kiln_manage::pe::classify_proxy(&game.join("dinput8.dll")).unwrap().kind, kiln_manage::pe::ProxyKind::Kiln);
    let on_disk = install::read_receipt(&game).unwrap().unwrap();
    assert_eq!(on_disk, r);
    assert_eq!(r.side, kiln_manage::manifest::RunSide::Client);
    assert!(r.files.iter().any(|f| f.path == "kiln/sigdb/client.json") && !r.files.iter().any(|f| f.path == "kiln/sigdb/server.json"));
    assert!(game.join("kiln/sigdb/builds/client").is_dir() && game.join("kiln/logs").is_dir());
    assert!(!std::fs::read_dir(game.join("kiln")).unwrap().flatten().any(|e| e.file_name().to_string_lossy().starts_with(".staging")));
    assert!(dirs.installs().join(format!("{}.json", r.install_id)).exists());
    let st = install::status(&dirs, &inst).unwrap();
    assert!(st.installed && st.modified.is_empty());
    // the user edits two things: kiln.json (config) and a service DLL
    std::fs::write(game.join("kiln/kiln.json"), b"{\"policy\": \"any\"}").unwrap();
    std::fs::write(game.join("kiln/services/kiln-edited.dll"), b"patched by hand").unwrap();
    assert_eq!(install::status(&dirs, &inst).unwrap().modified, ["kiln/services/kiln-edited.dll"]);

    // upgrade: a newer bundle without the two service DLLs
    let b2 = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r2 = install::install(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(r2.install_id, r.install_id);
    assert_eq!(r2.installed, r.installed);
    assert!(r2.updated.is_some());
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core b");
    assert!(!game.join("kiln/services/kiln-old.dll").exists(), "an unchanged obsolete file goes");
    assert_eq!(std::fs::read(game.join("kiln/services/kiln-edited.dll")).unwrap(), b"patched by hand", "a changed one stays");
    assert_eq!(std::fs::read(game.join("kiln/kiln.json")).unwrap(), b"{\"policy\": \"any\"}", "config files are never replaced");
    assert_eq!(r2.replaced.len(), 1, "the upgrade replaced only its own files");
    assert!(chain::read(&game).unwrap().chain.is_empty());

    // uninstall: the original dinput8.dll is back byte-identically, kiln/ stays
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&game), before);
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), emf);
    assert!(game.join("kiln/kiln.json").exists() && game.join("kiln/backups").is_dir());
    assert!(!game.join("kiln/kiln-core.dll").exists() && !game.join("kiln/.install.json").exists());
    assert!(chain::read(&game).unwrap().chain.is_empty());
    assert!(game.join("emf/mods/beastmaster/mod.json").exists());

    // rollback = an older bundle from <data>/runtime
    bundle::import(&dirs, &b1).unwrap();
    bundle::import(&dirs, &b2).unwrap();
    install::install(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    let rb = install::rollback(&dirs, &inst, "0.2.0-dev+20261104.aaaaaaa", &mut NoProgress).unwrap();
    assert_eq!(rb.runtime.version, "0.2.0-dev+20261104.aaaaaaa");
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core a");
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&game), before);
}

#[test]
fn an_upgrade_reports_the_hand_changed_files_it_backed_up() {
    let t = tmp("handchanged");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    let b1 = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let (r1, rep1) = install::install_report(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(rep1.changed_backed_up.is_empty() && rep1.backup.is_none(), "a first install into a clean folder backs nothing up: {rep1:?}");
    // a Kiln file and the config are edited by hand; the next install replaces the file and never the config
    std::fs::write(game.join("kiln/kiln-core.dll"), b"patched by hand").unwrap();
    std::fs::write(game.join("kiln/kiln.json"), b"{\"policy\": \"any\"}").unwrap();
    let b2 = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let (r2, rep2) = install::install_report(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(rep2.changed_backed_up, ["kiln/kiln-core.dll"]);
    let mirror = PathBuf::from(rep2.backup.as_deref().expect("the backup folder"));
    assert!(mirror.starts_with(dirs.backups().join("install").join(&r1.install_id)), "{}", mirror.display());
    assert_eq!(std::fs::read(mirror.join("kiln/kiln-core.dll")).unwrap(), b"patched by hand");
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core b");
    assert_eq!(r2.install_id, r1.install_id);
    // the report is not part of the receipt file
    let on_disk = std::fs::read_to_string(game.join("kiln/.install.json")).unwrap();
    assert!(!on_disk.contains("changedBackedUp") && !on_disk.contains("patched"));
    // an install over unchanged files has nothing to report
    let (_, rep3) = install::install_report(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(rep3.changed_backed_up.is_empty(), "{rep3:?}");
}

/// Inbox 85: an antivirus deleted one of Kiln's plugin DLLs. The status names it as missing (and still as modified, as
/// before), apart from a file that is there with other bytes and from a deleted config file; installing the same
/// bundle again (Runtime's Repair) puts it back.
#[test]
fn a_deleted_runtime_file_is_missing_and_a_reinstall_of_the_same_bundle_puts_it_back() {
    let t = tmp("missing-file");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b = bundle::import(&dirs, &b).unwrap().file;
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let st = install::status(&dirs, &inst).unwrap();
    assert!(st.modified.is_empty() && st.missing_files.is_empty(), "{st:?}");

    std::fs::remove_file(game.join("kiln/plugins/kiln-emf.dll")).unwrap();
    std::fs::write(game.join("kiln/kiln-core.dll"), b"changed by hand").unwrap();
    std::fs::remove_file(game.join("kiln/kiln.json")).unwrap();
    let st = install::status(&dirs, &inst).unwrap();
    let mut modified = st.modified.clone();
    modified.sort();
    assert_eq!(modified, ["kiln/kiln-core.dll", "kiln/plugins/kiln-emf.dll"], "a deleted config file is neither");
    assert_eq!(st.missing_files, ["kiln/plugins/kiln-emf.dll"], "only the deleted file is missing");
    // the JSON the launcher reads
    let json = serde_json::to_value(&st).unwrap();
    assert_eq!(json["missingFiles"], serde_json::json!(["kiln/plugins/kiln-emf.dll"]));
    // an older backend's answer, without the field, still reads
    let mut old = json.clone();
    old.as_object_mut().unwrap().remove("missingFiles");
    assert!(serde_json::from_value::<install::InstallState>(old).unwrap().missing_files.is_empty());

    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("kiln/plugins/kiln-emf.dll")).unwrap(), b"emf plugin");
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core a");
    let st = install::status(&dirs, &inst).unwrap();
    assert!(st.modified.is_empty() && st.missing_files.is_empty(), "{st:?}");
}

#[test]
fn only_files_that_are_gone_are_missing() {
    let t = tmp("missing-only");
    put(&t.0, "kiln/there.dll", b"x");
    let modified = vec!["kiln/there.dll".to_string(), "kiln/plugins/gone.dll".to_string(), "dinput8.dll".to_string()];
    assert_eq!(install::missing_files(&t.0, &modified), ["kiln/plugins/gone.dll", "dinput8.dll"]);
    assert!(install::missing_files(&t.0, &[]).is_empty());
}

/// Kiln's proxy changed since the install (a hand-deployed build: tools' client.sh, deploy-server.sh): uninstall moves it
/// aside and puts the chained original loader back, as before dev.24. Keeping it would leave a Kiln proxy without its
/// runtime in the game folder while the original loader is unchained and the receipt is gone.
#[test]
fn uninstall_sets_a_changed_kiln_proxy_aside_and_restores_the_chained_loader() {
    let t = tmp("changed-kiln-proxy");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let emf = build_test_dll(&["DirectInput8Create", "emf_loader_identity", "emf_loader_play_once"], b"EMF loader");
    put(&game, "dinput8.dll", &emf);
    let before = outside_kiln(&game);
    let b1 = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    let hand = kiln_proxy("0.2.0-dev+hand-build");
    put(&game, "dinput8.dll", &hand);
    let report = install::uninstall_report(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), emf, "the chained loader is back: {report:?}");
    assert_eq!(outside_kiln(&game), before);
    let aside: Vec<PathBuf> = std::fs::read_dir(game.join("kiln/backups")).unwrap().flatten().map(|e| e.path().join("dinput8.dll"))
        .filter(|p| p.parent().unwrap().file_name().unwrap().to_string_lossy().starts_with("uninstall-") && p.is_file()).collect();
    assert_eq!(aside.len(), 1, "{report:?}");
    assert_eq!(std::fs::read(&aside[0]).unwrap(), hand, "the changed build is kept");
    assert!(install::read_receipt(&game).unwrap().is_none());
}

#[test]
fn shroudforge_is_refused_unless_switching_and_never_chained() {
    let t = tmp("sf");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let sf = build_test_dll(&["DirectInput8Create"], b"shroudforge/shroudforge-runtime.dll");
    put(&game, "dinput8.dll", &sf);
    let sf_winmm = build_test_dll(&["timeGetTime", "ShroudforgeStop"], b"shroudforge helper");
    let sf_dbghelp = build_test_dll(&["MiniDumpWriteDump"], b"shroudforge/shroudforge-runtime.dll");
    put(&game, "winmm.dll", &sf_winmm);
    put(&game, "dbghelp.dll", &sf_dbghelp);
    put(&game, "shroudforge/shroudforge-runtime.dll", b"runtime");
    let before = outside_kiln(&game);
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let e = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert_eq!(outside_kiln(&game), before, "a refused install changes nothing");
    let r = install::install(&dirs, &inst, &b, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    // only its dinput8.dll moves: Kiln's proxy takes the name; its loader, helper and folder stay for Kiln's plugin
    assert_eq!(std::fs::read(game.join("winmm.dll")).unwrap(), sf_winmm);
    assert_eq!(std::fs::read(game.join("dbghelp.dll")).unwrap(), sf_dbghelp);
    assert!(game.join("shroudforge/shroudforge-runtime.dll").exists());
    assert!(chain::read(&game).unwrap().chain.is_empty(), "ShroudForge is never chained");
    assert_eq!(r.replaced.len(), 1);
    assert_eq!((r.replaced[0].path.as_str(), r.replaced[0].action, r.replaced[0].class),
               ("dinput8.dll", install::ReplacedAction::BackedUp, Some(install::ReplacedClass::ShroudForge)));
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&game), before);
}

#[test]
fn other_proxies_and_kiln_proxies() {
    let t = tmp("other");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    // an unknown proxy is chained as unknown-dinput8.dll
    let g1 = t.0.join("g1");
    put(&g1, "enshrouded.exe", b"MZ");
    put(&g1, "dinput8.dll", &build_test_dll(&["DirectInput8Create"], b"some dinput8 mod"));
    install::install(&dirs, &client(&g1), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(chain::read(&g1).unwrap().chain[0].path, "chain\\unknown-dinput8.dll");
    // an older Kiln proxy (abi 1, deployed by hand) is replaced and backed up, not chained
    let g2 = t.0.join("g2");
    put(&g2, "enshrouded.exe", b"MZ");
    let old: Vec<u8> = build_test_dll(&["DirectInput8Create"], &"\\kiln\\kiln-core.dll".encode_utf16().flat_map(|c| c.to_le_bytes()).collect::<Vec<u8>>());
    put(&g2, "dinput8.dll", &old);
    let r = install::install(&dirs, &client(&g2), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!((r.replaced[0].class, r.replaced[0].action), (Some(install::ReplacedClass::Kiln), install::ReplacedAction::Replaced));
    assert!(chain::read(&g2).unwrap().chain.is_empty());
    install::uninstall(&dirs, &client(&g2), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g2.join("dinput8.dll")).unwrap(), old);
    // not a DLL: refused
    let g3 = t.0.join("g3");
    put(&g3, "enshrouded.exe", b"MZ");
    put(&g3, "dinput8.dll", b"text file");
    assert_eq!(install::install(&dirs, &client(&g3), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
    // wrong exe for the side
    let g4 = t.0.join("g4");
    put(&g4, "enshrouded_server.exe", b"MZ");
    assert!(install::install(&dirs, &client(&g4), &b, &InstallOptions::default(), &mut NoProgress).is_err());
    // a server install takes the server sigdb
    let mut srv = client(&g4);
    srv.kind = GameKind::Server;
    srv.exe = "enshrouded_server.exe".into();
    srv.platform = Platform::Wine;
    let r = install::install(&dirs, &srv, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(r.files.iter().any(|f| f.path == "kiln/sigdb/server.json"));
    assert!(g4.join("kiln/sigdb/server.d").is_dir());
}

#[test]
fn refuses_while_steam_updates_the_game() {
    let t = tmp("updating");
    let dirs = DataDirs::at(t.0.join("data"));
    let lib = t.0.join("lib");
    let game = lib.join("steamapps/common/Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let acf = |flags: u32| format!(
        "\"AppState\"\n{{\n\t\"appid\"\t\t\"1203620\"\n\t\"name\"\t\t\"Enshrouded\"\n\t\"StateFlags\"\t\t\"{flags}\"\n\t\"installdir\"\t\t\"Enshrouded\"\n\t\"buildid\"\t\t\"26404966\"\n}}\n");
    put(&lib, "steamapps/appmanifest_1203620.acf", acf(1026).as_bytes());
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let mut inst = client(&game);
    inst.library = Some(lib.clone());
    let e = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::SteamUpdating, "{e}");
    assert!(!game.join("kiln").exists());
    // downloading (0x100000) holds too
    put(&lib, "steamapps/appmanifest_1203620.acf", acf(0x100006).as_bytes());
    assert_eq!(install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::SteamUpdating);
    // an update due on files Steam does not count as fully installed (StateFlags 2) holds as well
    put(&lib, "steamapps/appmanifest_1203620.acf", acf(2).as_bytes());
    assert_eq!(install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::SteamUpdating);
    // an update only queued (StateFlags 6, nothing downloaded yet) holds nothing: Kiln's files are not Steam's
    put(&lib, "steamapps/appmanifest_1203620.acf", acf(6).as_bytes());
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
}

#[cfg(target_os = "linux")]
#[test]
fn refuses_while_the_game_runs() {
    let t = tmp("running");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    // a process named like the game with the game folder as its cwd (what Proton's game process looks like here)
    let fake = t.0.join("bin/enshrouded.exe");
    std::fs::create_dir_all(fake.parent().unwrap()).unwrap();
    std::fs::copy("/bin/sleep", &fake).unwrap();
    let mut child = std::process::Command::new(&fake).arg("30").current_dir(&game).spawn().unwrap();
    std::thread::sleep(std::time::Duration::from_millis(200));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let r = install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress);
    child.kill().unwrap();
    let _ = child.wait();
    let e = r.unwrap_err();
    assert_eq!(e.code, ErrorCode::GameRunning, "{e}");
    assert_eq!(e.detail.unwrap()["pid"], child.id());
}

/// A client and a dedicated server installed in one folder share its engine folders. Uninstall removes the profile's
/// copies there, so it refuses while either of them runs, as activation does.
#[test]
fn uninstall_refuses_while_a_server_in_the_same_folder_runs() {
    use kiln_manage::{library, profile};
    let t = tmp("colocated");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    put(&game, "enshrouded_server.exe", b"MZ");
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let src = t.0.join("src/flymode");
    put(&src, "init.lua", b"print('fly')");
    let r = library::import(&dirs, &[src], &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "co-located", None).unwrap();
    let m = &r.imported[0];
    p.mods.set.push(profile::ProfileMod { id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone(), enabled: true });
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &client(&game)).unwrap();
    let copy = game.join("shrouded_engine_tweaks/mods/flymode");
    assert!(copy.join("init.lua").is_file());
    // A process that looks like a server in this folder: on Linux one named like it with the folder as its working folder
    // (what Wine's looks like), on Windows one whose image is the folder's enshrouded_server.exe (a copy of ping.exe, which
    // waits ~30 s and touches nothing). The game's own exe is never started.
    let mut child = if cfg!(windows) {
        let system = std::env::var_os("SystemRoot").map(PathBuf::from).unwrap_or_else(|| PathBuf::from(r"C:\Windows"));
        std::fs::copy(system.join("System32/PING.EXE"), game.join("enshrouded_server.exe")).unwrap();
        std::process::Command::new(game.join("enshrouded_server.exe")).args(["-n", "30", "127.0.0.1"])
            .stdout(std::process::Stdio::null()).current_dir(&game).spawn().unwrap()
    } else {
        let fake = t.0.join("bin/enshrouded_server.exe");
        std::fs::create_dir_all(fake.parent().unwrap()).unwrap();
        std::fs::copy("/bin/sleep", &fake).unwrap();
        std::process::Command::new(&fake).arg("30").current_dir(&game).spawn().unwrap()
    };
    std::thread::sleep(std::time::Duration::from_millis(200));
    let r = install::uninstall_report(&dirs, &client(&game), &mut NoProgress);
    child.kill().unwrap();
    let _ = child.wait();
    let e = r.unwrap_err();
    assert_eq!(e.code, ErrorCode::GameRunning, "{e}");
    assert!(copy.join("init.lua").is_file(), "nothing is removed under a running server");
    assert!(install::read_receipt(&game).unwrap().is_some());
}

/// Every file below `dir` (relative path -> sha256), without kiln/backups/ (the installer's copies).
fn tree(dir: &Path) -> Vec<(String, String)> {
    fn walk(root: &Path, d: &Path, out: &mut Vec<(String, String)>) {
        for e in std::fs::read_dir(d).unwrap().flatten() {
            let p = e.path();
            let rel = p.strip_prefix(root).unwrap().to_string_lossy().replace('\\', "/");
            if rel == "kiln/backups" {
                continue;
            }
            if p.is_dir() {
                walk(root, &p, out);
            } else {
                out.push((rel, hash::sha256_file(&p).unwrap().0));
            }
        }
    }
    let mut v = Vec::new();
    walk(dir, dir, &mut v);
    v.sort();
    v
}

/// A client folder that already holds Kiln with the bundle's exact bytes (as client.sh / deploy-server.sh leave it).
fn predeployed(t: &Path, stage: &Path, game: &Path) {
    put(game, "enshrouded.exe", b"MZ");
    for comp in ["core", "sigdb-client", "emf"] { // the client defaults
        kiln_manage::util::copy_tree(&stage.join(comp), game).unwrap();
    }
    put(game, "kiln/mods/my-mod/kiln.mod.json", b"{\"id\": \"my-mod\"}"); // the user's, not the bundle's
    // Coordination leaves an empty lock file; include it before taking the byte-for-byte snapshot.
    drop(kiln_manage::state::lock_game(game, std::time::Duration::ZERO, &|| false).unwrap());
    let _ = t;
}

#[test]
fn preexisting_identical_files_are_adopted_and_survive_uninstall() {
    let t = tmp("adopt");
    let dirs = DataDirs::at(t.0.join("data"));
    let s = stage(&t.0, "a", true);
    let game = t.0.join("Enshrouded");
    predeployed(&t.0, &s, &game);
    let before = tree(&game);
    let b = bundle::create(&s, &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    // every pre-existing path is recorded: the Kiln proxy (backed up), every other identical file adopted
    let adopted: Vec<&str> = r.replaced.iter().filter(|x| x.action == install::ReplacedAction::Adopted).map(|x| x.path.as_str()).collect();
    assert!(adopted.contains(&"kiln/kiln-core.dll") && adopted.contains(&"kiln/kiln.json") && adopted.contains(&"kiln/sigdb/client.json"), "{adopted:?}");
    assert_eq!(adopted.len() + 1, r.files.len(), "every bundle file existed before");
    assert!(r.replaced.iter().any(|x| x.path == "dinput8.dll" && x.class == Some(install::ReplacedClass::Kiln)));
    assert!(r.replaced.iter().filter(|x| x.action == install::ReplacedAction::Adopted).all(|x| x.backup.is_none()));
    let rep = install::uninstall_report(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!((rep.removed, rep.restored.as_slice()), (1, &["dinput8.dll".to_string()][..]), "only the proxy goes, and its original comes back");
    assert_eq!(rep.adopted.len(), adopted.len() - 1, "kiln.json is a config file and stays anyway");
    assert_eq!(tree(&game), before, "the folder is byte-identical to before");
}

#[test]
fn adopted_files_survive_an_upgrade() {
    let t = tmp("adopt-upgrade");
    let dirs = DataDirs::at(t.0.join("data"));
    let s1 = stage(&t.0, "a", true);
    let game = t.0.join("Enshrouded");
    predeployed(&t.0, &s1, &game);
    let before = tree(&game);
    let inst = client(&game);
    let b1 = bundle::create(&s1, &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    // b2: kiln-core.dll and dinput8.dll change, the two service DLLs are gone, the rest is the same
    let b2 = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r2 = install::install(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    let rec = |p: &str| r2.replaced.iter().find(|x| x.path == p).cloned();
    assert_eq!(rec("kiln/host/Kiln.Host.dll").unwrap().action, install::ReplacedAction::Adopted, "unchanged: still adopted");
    let core = rec("kiln/kiln-core.dll").unwrap();
    assert_eq!(core.action, install::ReplacedAction::Replaced, "changed by the upgrade: its original is backed up");
    assert_eq!(std::fs::read(game.join(core.backup.unwrap())).unwrap(), b"core a");
    assert_eq!(std::fs::read(game.join("kiln/kiln-core.dll")).unwrap(), b"core b");
    // the bundle no longer has the service DLLs, but they were the user's before: they stay
    assert_eq!(std::fs::read(game.join("kiln/services/kiln-old.dll")).unwrap(), b"old service");
    assert_eq!(rec("kiln/services/kiln-old.dll").unwrap().action, install::ReplacedAction::Adopted);
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(tree(&game), before, "after upgrade + uninstall the folder is byte-identical to before the install");
    // a fresh folder still loses everything the installer brought
    let g2 = t.0.join("fresh");
    put(&g2, "enshrouded.exe", b"MZ");
    let fresh_before = tree(&g2);
    install::install(&dirs, &client(&g2), &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    install::install(&dirs, &client(&g2), &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(!g2.join("kiln/services/kiln-old.dll").exists(), "an obsolete file the installer brought goes on upgrade");
    install::uninstall(&dirs, &client(&g2), &mut NoProgress).unwrap();
    let left: Vec<(String, String)> = tree(&g2).into_iter().filter(|(p, _)| !p.starts_with("kiln/")).collect();
    assert_eq!(left, fresh_before);
    assert!(!g2.join("kiln/kiln-core.dll").exists() && g2.join("kiln/kiln.json").exists());
}

#[test]
fn builds_of_one_version_and_day_order_by_build_time_not_by_git_id() {
    let t = tmp("order");
    let dirs = DataDirs::at(t.0.join("data"));
    // the same day; the later build has the git id that sorts first as text
    let older = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "f1ad110")).unwrap();
    let newer = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_793_600 + 3600, "8d20598")).unwrap();
    let a = bundle::import(&dirs, &older).unwrap();
    let b = bundle::import(&dirs, &newer).unwrap();
    let list = bundle::list(&dirs).unwrap();
    assert_eq!(list.iter().map(|x| x.version.as_str()).collect::<Vec<_>>(), [b.version.as_str(), a.version.as_str()], "newest first");
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let inst = client(&game);
    install::install(&dirs, &inst, &older, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(install::status(&dirs, &inst).unwrap().upgrade_available.as_deref(), Some(b.version.as_str()));
    install::install(&dirs, &inst, &newer, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(install::status(&dirs, &inst).unwrap().upgrade_available, None, "the older build is no update");
}

#[test]
fn one_install_at_a_time_per_game_folder() {
    let t = tmp("lock");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let b1 = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let lock = game.join("kiln/.install.lock");
    // a live process holds it (this test's own): refused, nothing installed, the lock stays theirs
    put(&game, "kiln/.install.lock", format!("{} {}", std::process::id(), kiln_manage::util::now_unix()).as_bytes());
    let e = install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Conflict, "{e:?}");
    assert!(install::read_receipt(&game).unwrap().is_none() && lock.exists());
    // its process is gone: the lock is stale, taken over and removed at the end
    put(&game, "kiln/.install.lock", format!("{} {}", u32::MAX - 1, kiln_manage::util::now_unix()).as_bytes());
    install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(!lock.exists(), "released after the install");
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert!(!lock.exists(), "released after the uninstall");
}

/// "Switch from ShroudForge" with EML's dbghelp.dll and Shroudtopia's winmm.dll next to it: only ShroudForge's
/// dinput8.dll moves, the other loaders keep their names, uninstall restores everything byte-identically.
#[test]
fn switching_from_shroudforge_leaves_other_loaders_in_place() {
    let t = tmp("sf-others");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    put(&game, "dinput8.dll", &build_test_dll(&["DirectInput8Create", "ShroudforgeSetDinput8Provider"], b""));
    let eml = build_test_dll(&["MiniDumpWriteDump"], b"EML_LOG_FILE_PATH");
    let topia = build_test_dll(&["timeGetTime"], b"shroudtopia.dll");
    let set = build_test_dll(&["PowerGetActiveScheme"], b"shrouded_engine_tweaks\\plugins");
    put(&game, "dbghelp.dll", &eml);
    put(&game, "winmm.dll", &topia);
    put(&game, "powrprof.dll", &set);
    assert_eq!(kiln_manage::pe::classify_proxy(&game.join("dbghelp.dll")).unwrap().kind, kiln_manage::pe::ProxyKind::Eml);
    assert_eq!(kiln_manage::pe::classify_proxy(&game.join("winmm.dll")).unwrap().kind, kiln_manage::pe::ProxyKind::Shroudtopia);
    let slots = kiln_manage::engines::scan_proxies(&game);
    assert_eq!(slots.iter().map(|s| s.name.as_str()).collect::<Vec<_>>(), ["dinput8.dll", "dbghelp.dll", "winmm.dll", "powrprof.dll"]);
    assert_eq!(slots[3].class.kind, kiln_manage::pe::ProxyKind::Set);
    let before = outside_kiln(&game);
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let r = install::install(&dirs, &inst, &b, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("dbghelp.dll")).unwrap(), eml, "EML's dbghelp.dll stays");
    assert_eq!(std::fs::read(game.join("winmm.dll")).unwrap(), topia, "Shroudtopia's winmm.dll stays");
    assert_eq!(std::fs::read(game.join("powrprof.dll")).unwrap(), set, "SET's powrprof.dll stays");
    assert_eq!(r.replaced.len(), 1);
    assert!(chain::read(&game).unwrap().chain.is_empty());
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&game), before);
}

/// EMF 0.4+ exports ShroudForge's chain-host function too: it is chained as EMF, never refused as ShroudForge.
#[test]
fn emf_0_5_is_backed_up_not_refused_as_shroudforge() {
    let t = tmp("emf05");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let emf = build_test_dll(
        &["DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer", "GetdfDIJoystick",
          "ShroudforgeSetDinput8Provider", "emf_loader_identity", "emf_loader_play_once"],
        b"EMF-LOADER-7d3c9f\0shroudforge/shroudforge-runtime.dll\0",
    );
    put(&game, "dinput8.dll", &emf);
    put(&game, "dinput8-chain.ini", b"[EMF]\nshroudforge.dll\n");
    let before = outside_kiln(&game);
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(chain::read(&game).unwrap().chain.is_empty());
    assert_eq!((r.replaced[0].class, r.replaced[0].action), (Some(install::ReplacedClass::Emf), install::ReplacedAction::BackedUp));
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&game), before);
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), emf);
}

/// Other engines' dinput8.dll are chained under their own word; Ultimate ASI Loader under xinput9_1_0.dll.
#[test]
fn other_engines_are_chained_under_their_word() {
    let t = tmp("engines");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    for (tag, dll, line, engine) in [
        ("flame", build_test_dll(&["DirectInput8Create"], b"FlameStartRuntime\0flame.json"), "chain\\flame-dinput8.dll", kiln_manage::pe::ProxyKind::Flame),
        ("mlp", build_test_dll(&["DirectInput8Create"], b"modloader-proxy.dll"), "chain\\modloader-proxy-dinput8.dll", kiln_manage::pe::ProxyKind::ModLoaderProxy),
        ("asi", build_test_dll(&["DirectInput8Create", "IsUltimateASILoader"], b""), "..\\xinput9_1_0.dll", kiln_manage::pe::ProxyKind::UltimateAsiLoader),
    ] {
        let g = t.0.join(tag);
        put(&g, "enshrouded.exe", b"MZ");
        put(&g, "dinput8.dll", &dll);
        let before = outside_kiln(&g);
        let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert_eq!(chain::read(&g).unwrap().chain[0].path, line, "{tag}");
        assert_eq!((r.replaced[0].action, r.replaced[0].engine), (install::ReplacedAction::Chained, Some(engine)), "{tag}");
        install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
        assert_eq!(outside_kiln(&g), before, "{tag}: uninstall restores the folder");
        assert!(chain::read(&g).unwrap().chain.is_empty());
    }
    // the name Ultimate ASI Loader needs is taken: refused, nothing changed
    let g = t.0.join("asi-taken");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &build_test_dll(&["DirectInput8Create", "IsUltimateASILoader"], b""));
    put(&g, "xinput9_1_0.dll", b"something else");
    let before = outside_kiln(&g);
    assert_eq!(install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
    assert_eq!(outside_kiln(&g), before);
}

#[test]
fn chain_destinations_never_displace_even_identical_files() {
    let t = tmp("occupied");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let dll = build_test_dll(&["DirectInput8Create"], b"EML_LOG_FILE_PATH");
    let g = t.0.join("chain");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &dll);
    put(&g, "kiln/chain/eml-dinput8.dll", &dll);
    std::fs::create_dir_all(g.join("kiln/chain/eml-dinput8-2.dll")).unwrap();
    let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(r.replaced[0].chain_path.as_deref(), Some("kiln/chain/eml-dinput8-3.dll"));
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g.join("kiln/chain/eml-dinput8.dll")).unwrap(), dll);
    assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), dll);
    let asi = build_test_dll(&["DirectInput8Create", "IsUltimateASILoader"], b"");
    // a folder under UAL's name: refused, nothing moved
    let g = t.0.join("directory");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &asi);
    std::fs::create_dir_all(g.join("xinput9_1_0.dll")).unwrap();
    assert_eq!(install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
    assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), asi);
    // the same UAL already under that name (any spelling): never displaced; the dinput8.dll copy goes to the backup
    for (tag, name) in [("same", "xinput9_1_0.dll"), ("case", "XINPUT9_1_0.DLL")] {
        let g = t.0.join(tag);
        put(&g, "enshrouded.exe", b"MZ");
        put(&g, "dinput8.dll", &asi);
        put(&g, name, &asi);
        let before = outside_kiln(&g);
        let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(g.join(name)).unwrap(), asi, "{tag}");
        assert_eq!(r.replaced.last().unwrap().action, install::ReplacedAction::BackedUp, "{tag}");
        install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
        assert_eq!(outside_kiln(&g), before, "{tag}");
    }
}

#[test]
fn install_errors_restore_proxy_and_chain_ini_including_receipt_failure() {
    use kiln_manage::task::Progress;
    struct FailReceipt { path: PathBuf }
    impl Progress for FailReceipt {
        fn report(&mut self, _: Option<f32>, message: &str) {
            if message == "installed dinput8.dll" {
                std::fs::create_dir_all(&self.path).unwrap();
            }
        }
    }
    let t = tmp("rollback");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    for (tag, dll, sf) in [
        ("eml", build_test_dll(&["DirectInput8Create"], b"EML_LOG_FILE_PATH"), false),
        ("sf", build_test_dll(&["ShroudforgeSetDinput8Provider"], b""), true),
        ("kiln", kiln_proxy("old"), false),
        ("wine", build_test_dll(&[], b""), false),
    ] {
        let g = t.0.join(tag);
        let mut dll = dll;
        if tag == "wine" { dll[0x40..0x50].copy_from_slice(b"Wine builtin DLL"); }
        put(&g, "enshrouded.exe", b"MZ");
        put(&g, "dinput8.dll", &dll);
        let original_ini = b"; user formatting\n[chain]\n  user.dll\n[Other]\nx=1\n";
        put(&g, "kiln/chain.ini", original_ini);
        put(&g, "kiln/kiln-core.dll", b"old core");
        let mut fail = FailReceipt { path: g.join("kiln/.install.json") };
        assert!(install::install(&dirs, &client(&g), &b, &InstallOptions { switch_from_shroudforge: sf, ..Default::default() }, &mut fail).is_err());
        assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), dll, "{tag}");
        assert_eq!(std::fs::read(g.join("kiln/chain.ini")).unwrap(), original_ini, "{tag}");
        assert_eq!(std::fs::read(g.join("kiln/kiln-core.dll")).unwrap(), b"old core", "{tag}");
    }
}

#[test]
fn successive_installs_keep_independent_original_backups() {
    let t = tmp("backup-id");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    let original = kiln_proxy("0.1.0");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &original);
    install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &build_test_dll(&["emf_loader_identity"], b""));
    let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_ne!(r.replaced[0].backup, r.replaced[1].backup);
    assert_eq!(std::fs::read(g.join(r.replaced[0].backup.as_ref().unwrap())).unwrap(), original);
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), original);
}

#[test]
fn full_chain_lists_refuse_without_displacing_the_loader() {
    let t = tmp("chain-limit");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    for (tag, ini) in [("count", "a.dll\n".repeat(256)), ("size", ";".repeat(256 * 1024))] {
        let g = t.0.join(tag);
        let dll = build_test_dll(&["DirectInput8Create"], b"");
        put(&g, "enshrouded.exe", b"MZ");
        put(&g, "dinput8.dll", &dll);
        put(&g, "kiln/chain.ini", ini.as_bytes());
        assert_eq!(install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
        assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), dll);
        assert_eq!(std::fs::read(g.join("kiln/chain.ini")).unwrap(), ini.as_bytes());
    }
}

#[cfg(unix)]
#[test]
fn symlinks_and_dangling_chain_slots_never_write_outside_the_game() {
    use std::os::unix::fs::symlink;
    let t = tmp("symlinks");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let dll = build_test_dll(&["DirectInput8Create"], b"");
    let outside = t.0.join("outside");
    std::fs::create_dir_all(&outside).unwrap();
    for rel in ["kiln", "kiln/chain", "dinput8.dll"] {
        let g = t.0.join(rel.replace('/', "-"));
        put(&g, "enshrouded.exe", b"MZ");
        if rel != "dinput8.dll" { put(&g, "dinput8.dll", &dll); }
        let link = g.join(rel);
        std::fs::create_dir_all(link.parent().unwrap()).unwrap();
        symlink(&outside, &link).unwrap();
        assert_eq!(install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
        assert_eq!(std::fs::read_dir(&outside).unwrap().count(), 0);
    }
    let g = t.0.join("dangling");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &dll);
    std::fs::create_dir_all(g.join("kiln/chain")).unwrap();
    symlink(outside.join("missing.dll"), g.join("kiln/chain/unknown-dinput8.dll")).unwrap();
    let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(r.replaced[0].chain_path.as_deref(), Some("kiln/chain/unknown-dinput8-2.dll"));
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert!(g.join("kiln/chain/unknown-dinput8.dll").is_symlink());
}

#[test]
fn runtime_files_cannot_claim_other_proxy_or_recovery_paths() {
    let t = tmp("reserved");
    let dirs = DataDirs::at(t.0.join("data"));
    let dll = build_test_dll(&["emf_loader_identity"], b"");
    for (i, rel) in ["winmm.dll", "kiln/chain/emf-dinput8.dll", "kiln/backups/original.dll", "kiln/.install.json", "kiln/chain.ini"].iter().enumerate() {
        let s = stage(&t.0, &format!("a{i}"), false);
        put(&s, &format!("core/{rel}"), b"bundle file");
        let b = bundle::create(&s, &t.0.join(format!("out{i}")), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        let g = t.0.join(format!("game{i}"));
        put(&g, "enshrouded.exe", b"MZ");
        put(&g, "dinput8.dll", &dll);
        put(&g, "winmm.dll", b"another loader");
        assert_eq!(install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
        assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), dll);
        assert_eq!(std::fs::read(g.join("winmm.dll")).unwrap(), b"another loader");
    }
}

#[test]
fn failed_undo_keeps_originals_in_recovery_staging_on_later_attempts() {
    use kiln_manage::task::Progress;
    struct BlockUndo(PathBuf);
    impl Progress for BlockUndo {
        fn report(&mut self, _: Option<f32>, message: &str) {
            if message == "installed dinput8.dll" {
                std::fs::remove_file(self.0.join("dinput8.dll")).unwrap();
                std::fs::create_dir(self.0.join("dinput8.dll")).unwrap();
                std::fs::create_dir(self.0.join("kiln/.install.json")).unwrap();
            }
        }
    }
    let t = tmp("failed-undo");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    let original = build_test_dll(&["ShroudforgeSetDinput8Provider"], b"");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &original);
    let options = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
    let err = install::install(&dirs, &client(&g), &b, &options, &mut BlockUndo(g.clone())).unwrap_err();
    assert!(err.message.contains("rollback incomplete"), "{err}");
    let recovery = std::fs::read_dir(g.join("kiln")).unwrap().flatten().find(|e| e.file_name().to_string_lossy().starts_with(".staging-")).unwrap().path();
    assert_eq!(std::fs::read(recovery.join("previous/dinput8.dll")).unwrap(), original);
    std::fs::remove_dir(g.join("kiln/.install.json")).unwrap();
    assert!(install::install(&dirs, &client(&g), &b, &options, &mut NoProgress).is_err());
    assert_eq!(std::fs::read(recovery.join("previous/dinput8.dll")).unwrap(), original);
}

#[test]
fn receipt_paths_cannot_escape_the_game_folder() {
    let t = tmp("receipt-path");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    put(&g, "enshrouded.exe", b"MZ");
    let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let mut tampered = r.clone();
    tampered.files[0].path = "../outside.dll".into();
    put(&t.0, "outside.dll", b"keep");
    kiln_manage::util::write_json_atomic(&g.join("kiln/.install.json"), &tampered).unwrap();
    assert!(install::uninstall(&dirs, &client(&g), &mut NoProgress).is_err());
    assert_eq!(std::fs::read(t.0.join("outside.dll")).unwrap(), b"keep");
    kiln_manage::util::write_json_atomic(&g.join("kiln/.install.json"), &r).unwrap();
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
}

#[cfg(unix)]
#[test]
fn uninstall_refuses_symlinked_paths_before_removing_any_files() {
    let t = tmp("uninstall-link");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    let original = build_test_dll(&["emf_loader_identity"], b"");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &original);
    let r = install::install(&dirs, &client(&g), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let outside = t.0.join("outside");
    std::fs::rename(g.join("kiln/host"), &outside).unwrap();
    std::os::unix::fs::symlink(&outside, g.join("kiln/host")).unwrap();
    assert_eq!(install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
    assert_eq!(std::fs::read(outside.join("Kiln.Host.dll")).unwrap(), b"host");
    assert_eq!(install::read_receipt(&g).unwrap(), Some(r));
    std::fs::remove_file(g.join("kiln/host")).unwrap();
    std::fs::rename(&outside, g.join("kiln/host")).unwrap();
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), original);
}

/// `stage`, plus components: (name, default). Each gets one file `kiln/plugins/<name>/<name>.dll`.
fn stage_plus(root: &Path, version_tag: &str, extra: &[(&str, bool)]) -> PathBuf {
    let s = stage(root, version_tag, false);
    let manifest = s.join("kiln-runtime.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&manifest).unwrap()).unwrap();
    for (name, default) in extra {
        m["components"][*name] = serde_json::json!({"sides": ["server", "client"], "default": default, "requires": ["core"]});
        put(&s, &format!("{name}/kiln/plugins/{name}/{name}.dll"), format!("{name} {version_tag}").as_bytes());
    }
    std::fs::write(manifest, serde_json::to_vec(&m).unwrap()).unwrap();
    s
}

/// The compatibility components dev.18 made default on both sides.
const COMPAT: [(&str, bool); 3] = [("eml", true), ("shroudforge", true), ("enshwick", true)];

/// A receipt as kiln-manage wrote it before `runtime.deselected` existed: a plain component list.
fn make_legacy(game: &Path, components: &[&str]) {
    let p = game.join("kiln/.install.json");
    let mut v: serde_json::Value = serde_json::from_slice(&std::fs::read(&p).unwrap()).unwrap();
    v["runtime"]["components"] = serde_json::json!(components);
    v["runtime"].as_object_mut().unwrap().remove("deselected");
    std::fs::write(&p, serde_json::to_vec_pretty(&v).unwrap()).unwrap();
}

fn comps(r: &install::InstallReceipt) -> Vec<&str> {
    r.runtime.components.iter().map(String::as_str).collect()
}

#[test]
fn a_fresh_install_gets_the_defaults_and_turns_nothing_off() {
    let t = tmp("parts-fresh");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let b = bundle::create(&stage_plus(&t.0, "a", &[("eml", true), ("extra", false)]), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let r = install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "eml", "sigdb-client"]);
    assert_eq!(r.runtime.deselected.as_deref(), Some(&[][..]), "a new receipt says what was turned off, even when nothing was");
    assert!(game.join("kiln/plugins/eml/eml.dll").is_file() && !game.join("kiln/plugins/extra").exists());
    let on_disk = std::fs::read_to_string(game.join("kiln/.install.json")).unwrap();
    assert!(on_disk.contains("\"deselected\": []"), "{on_disk}");
}

#[test]
fn an_old_receipt_with_a_custom_list_gets_new_and_newly_default_components_on_update() {
    let t = tmp("parts-legacy");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    // the old bundle: `late` exists but is optional; the player's list (they once added emf by hand) is all it records
    let b1 = bundle::create(&stage_plus(&t.0, "a", &[("late", false)]), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    make_legacy(&game, &["core", "emf", "sigdb-client"]);
    // the new bundle: eml, shroudforge, enshwick are new defaults, `late` became one, `extra` is new but optional
    let b2 = bundle::create(&stage_plus(&t.0, "b", &[COMPAT[0], COMPAT[1], COMPAT[2], ("late", true), ("extra", false)]), &t.0.join("out"),
        &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r = install::install(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "eml", "enshwick", "late", "shroudforge", "sigdb-client"]);
    assert_eq!(r.runtime.deselected.as_deref(), Some(&[][..]));
    for c in ["eml", "shroudforge", "enshwick", "late"] {
        assert!(game.join(format!("kiln/plugins/{c}/{c}.dll")).is_file(), "{c} is installed");
    }
    assert!(!game.join("kiln/plugins/extra").exists(), "a new optional component is not installed");
    assert!(install::status(&dirs, &inst).unwrap().modified.is_empty());
}

#[test]
fn a_legacy_receipt_already_on_the_new_bundle_shows_and_gets_its_missing_parts() {
    // the reported client: the update to dev.18 kept the old list, so the receipt names dev.18 without its new parts
    let t = tmp("parts-missing");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    let b = bundle::create(&stage_plus(&t.0, "b", &COMPAT), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let b = bundle::import(&dirs, &b).unwrap().file;
    install::install(&dirs, &inst, &b, &InstallOptions { components: Some(vec!["core".into(), "emf".into(), "sigdb-client".into()]), ..Default::default() },
        &mut NoProgress).unwrap();
    make_legacy(&game, &["core", "emf", "sigdb-client"]);
    let st = install::status(&dirs, &inst).unwrap();
    assert_eq!(st.missing_parts, ["eml", "enshwick", "shroudforge"]);
    assert_eq!(st.upgrade_available, None);
    // installing the same bundle again (Runtime's Reinstall, `kilnctl client install`) adds them
    let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "eml", "enshwick", "shroudforge", "sigdb-client"]);
    assert!(game.join("kiln/plugins/shroudforge/shroudforge.dll").is_file());
    assert!(install::status(&dirs, &inst).unwrap().missing_parts.is_empty());
}

#[test]
fn an_explicit_deselection_is_kept_across_updates() {
    let t = tmp("parts-off");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    let b1 = bundle::create(&stage_plus(&t.0, "a", &COMPAT), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b1 = bundle::import(&dirs, &b1).unwrap().file;
    // the player turns eml and emf off
    let r1 = install::install(&dirs, &inst, &b1, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into(), "shroudforge".into(), "enshwick".into()]),
        ..Default::default()
    }, &mut NoProgress).unwrap();
    assert_eq!(r1.runtime.deselected.as_deref(), Some(&["emf".to_string(), "eml".to_string()][..]));
    assert!(install::status(&dirs, &inst).unwrap().missing_parts.is_empty(), "turned off is not missing");
    // the next bundle has a new default; the update adds it and keeps the two off
    let b2 = bundle::create(&stage_plus(&t.0, "b", &[COMPAT[0], COMPAT[1], COMPAT[2], ("fresh", true)]), &t.0.join("out"),
        &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r2 = install::install(&dirs, &inst, &b2, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r2), ["core", "enshwick", "fresh", "shroudforge", "sigdb-client"]);
    assert_eq!(r2.runtime.deselected, r1.runtime.deselected);
    assert!(!game.join("kiln/plugins/eml/eml.dll").exists() && !game.join("kiln/plugins/kiln-emf.dll").exists());
    // turning one back on is an explicit choice too: only emf stays off
    let r3 = install::install(&dirs, &inst, &b2, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into(), "eml".into(), "shroudforge".into(), "enshwick".into(), "fresh".into()]),
        ..Default::default()
    }, &mut NoProgress).unwrap();
    assert_eq!(r3.runtime.deselected.as_deref(), Some(&["emf".to_string()][..]));
    assert!(game.join("kiln/plugins/eml/eml.dll").is_file());
}

#[test]
fn a_rollback_to_a_bundle_without_new_components_works_and_keeps_the_choice() {
    let t = tmp("parts-rollback");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let inst = client(&game);
    let old = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let new = bundle::create(&stage_plus(&t.0, "b", &COMPAT), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    bundle::import(&dirs, &old).unwrap();
    let new = bundle::import(&dirs, &new).unwrap().file;
    // on the new bundle, shroudforge turned off
    install::install(&dirs, &inst, &new, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into(), "emf".into(), "eml".into(), "enshwick".into()]),
        ..Default::default()
    }, &mut NoProgress).unwrap();
    // the old bundle has neither eml nor enshwick: they are left out, not an error
    let rb = install::rollback(&dirs, &inst, "0.2.0-dev+20261104.aaaaaaa", &mut NoProgress).unwrap();
    assert_eq!(comps(&rb), ["core", "emf", "sigdb-client"]);
    assert_eq!(rb.runtime.deselected.as_deref(), Some(&["shroudforge".to_string()][..]), "the opt-out survives the rollback");
    assert!(!game.join("kiln/plugins/eml/eml.dll").exists() && !game.join("kiln/plugins/enshwick/enshwick.dll").exists());
    assert!(install::status(&dirs, &inst).unwrap().modified.is_empty());
    // forward again: eml and enshwick come back, shroudforge stays off
    let up = install::install(&dirs, &inst, &new, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&up), ["core", "emf", "eml", "enshwick", "sigdb-client"]);
    // a legacy receipt on the new bundle also rolls back (it used to fail: "the bundle has no component eml")
    make_legacy(&game, &["core", "emf", "eml", "enshwick", "shroudforge", "sigdb-client"]);
    let rb2 = install::rollback(&dirs, &inst, "0.2.0-dev+20261104.aaaaaaa", &mut NoProgress).unwrap();
    assert_eq!(comps(&rb2), ["core", "emf", "sigdb-client"]);
    assert_eq!(rb2.runtime.deselected.as_deref(), Some(&[][..]));
}

#[test]
fn resolve_components_follows_the_side_and_explicit_choices() {
    use kiln_manage::manifest::RunSide;
    let t = tmp("parts-resolve");
    let b = bundle::create(&stage_plus(&t.0, "a", &COMPAT), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let m = bundle::read(&b).unwrap();
    let server = install::resolve_components(&m, RunSide::Server, None, None).unwrap();
    assert_eq!(server.components, ["core", "emf", "eml", "enshwick", "shroudforge", "sigdb-server"]);
    assert!(server.deselected.is_empty());
    // an explicit choice records the defaults it leaves out (not the optional samples)
    let pick = install::resolve_components(&m, RunSide::Server, None, Some(&["sigdb-server".into(), "samples".into()])).unwrap();
    assert_eq!(pick.components, ["core", "samples", "sigdb-server"]);
    assert_eq!(pick.deselected, ["emf", "eml", "enshwick", "shroudforge"]);
    // a receipt of the other side does not count
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ fake game");
    let r = install::install(&DataDirs::at(t.0.join("data")), &client(&game), &b, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into()]),
        ..Default::default()
    }, &mut NoProgress).unwrap();
    assert_eq!(install::resolve_components(&m, RunSide::Server, Some(&r), None).unwrap(), server);
    let again = install::resolve_components(&m, RunSide::Client, Some(&r), None).unwrap();
    assert_eq!(again.components, ["core", "sigdb-client"]);
}

#[test]
fn review_opt_out_survives_an_explicit_choice_while_the_part_is_optional_or_on_another_side() {
    use kiln_manage::manifest::RunSide;
    let t = tmp("parts-off-optional");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let b = bundle::create(&stage_plus(&t.0, "a", &[("eml", true)]), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let r = install::install(&dirs, &client(&game), &b, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into()]), ..Default::default()
    }, &mut NoProgress).unwrap();
    let mut m = bundle::read(&b).unwrap();
    for sides in [vec![RunSide::Client], vec![RunSide::Server]] {
        m.components.get_mut("eml").unwrap().default = false;
        m.components.get_mut("eml").unwrap().sides = sides;
        let choice = install::resolve_components(&m, RunSide::Client, Some(&r), Some(&r.runtime.components)).unwrap();
        assert_eq!(choice.deselected, ["emf", "eml"]);
        let mut older = r.clone();
        older.runtime.deselected = Some(choice.deselected);
        m.components.get_mut("eml").unwrap().default = true;
        m.components.get_mut("eml").unwrap().sides = vec![RunSide::Client];
        assert!(!install::resolve_components(&m, RunSide::Client, Some(&older), None).unwrap().components.contains(&"eml".into()));
    }
}

#[test]
fn review_automatic_dependency_does_not_erase_an_opt_out() {
    use kiln_manage::manifest::RunSide;
    let t = tmp("parts-off-required");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let b = bundle::create(&stage_plus(&t.0, "a", &[("eml", true), ("bridge", false)]), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let r = install::install(&dirs, &client(&game), &b, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-client".into()]), ..Default::default()
    }, &mut NoProgress).unwrap();
    let mut m = bundle::read(&b).unwrap();
    m.components.get_mut("bridge").unwrap().default = true;
    m.components.get_mut("bridge").unwrap().requires = vec!["eml".into()];
    let required = install::resolve_components(&m, RunSide::Client, Some(&r), None).unwrap();
    assert!(required.components.contains(&"eml".into()), "requires takes precedence for this install");
    assert_eq!(required.deselected, ["emf", "eml"], "an automatic dependency is not a player changing their choice");
    let mut updated = r.clone();
    updated.runtime.components = required.components;
    updated.runtime.deselected = Some(required.deselected);
    m.components.remove("bridge");
    let later = install::resolve_components(&m, RunSide::Client, Some(&updated), None).unwrap();
    assert_eq!(later.components, ["core", "sigdb-client"]);
    assert_eq!(later.deselected, ["emf", "eml"]);
}

#[test]
fn review_status_includes_missing_transitive_requirements() {
    let t = tmp("parts-missing-required");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let s = stage_plus(&t.0, "a", &[("eml", true), ("helper", false), ("leaf", false)]);
    let path = s.join("kiln-runtime.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
    m["components"]["eml"]["requires"] = serde_json::json!(["helper"]);
    m["components"]["helper"]["requires"] = serde_json::json!(["leaf"]);
    std::fs::write(path, serde_json::to_vec(&m).unwrap()).unwrap();
    let b = bundle::create(&s, &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b = bundle::import(&dirs, &b).unwrap();
    install::install(&dirs, &client(&game), &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    make_legacy(&game, &["core", "emf", "sigdb-client"]);
    assert_eq!(install::status(&dirs, &client(&game)).unwrap().missing_parts, ["eml", "helper", "leaf"]);
    let r = install::install(&dirs, &client(&game), &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "eml", "helper", "leaf", "sigdb-client"]);
    assert!(install::status(&dirs, &client(&game)).unwrap().missing_parts.is_empty());
}

#[test]
fn review_deselection_removes_only_unchanged_files_and_receipt_failure_restores_the_old_choice() {
    use kiln_manage::task::Progress;
    struct FailReceipt(PathBuf);
    impl Progress for FailReceipt {
        fn report(&mut self, _: Option<f32>, message: &str) {
            if message == "installed dinput8.dll" {
                std::fs::create_dir_all(self.0.join("kiln/.install.json.tmp")).unwrap();
            }
        }
    }
    let t = tmp("parts-remove-atomic");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let s = stage_plus(&t.0, "a", &[("eml", true), ("fresh", false)]);
    put(&s, "eml/kiln/plugins/eml/edited.dll", b"original edit");
    put(&s, "eml/kiln/plugins/eml/settings.json", b"settings");
    let manifest_path = s.join("kiln-runtime.json");
    let mut manifest: serde_json::Value = serde_json::from_slice(&std::fs::read(&manifest_path).unwrap()).unwrap();
    manifest["config"] = serde_json::json!(["kiln/kiln.json", "kiln/plugins/eml/settings.json"]);
    std::fs::write(manifest_path, serde_json::to_vec(&manifest).unwrap()).unwrap();
    let b1 = bundle::create(&s, &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let old = install::install(&dirs, &client(&game), &b1, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&game, "kiln/plugins/eml/edited.dll", b"player edit");
    let receipt_before = std::fs::read(game.join("kiln/.install.json")).unwrap();
    let b2 = bundle::create(&stage_plus(&t.0, "b", &[("eml", true), ("fresh", false)]), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let options = InstallOptions { components: Some(vec!["core".into(), "sigdb-client".into(), "fresh".into()]), ..Default::default() };
    let err = install::install(&dirs, &client(&game), &b2, &options, &mut FailReceipt(game.clone())).unwrap_err();
    assert_eq!(err.code, BLOCKED_TEMP_FILE);
    assert_eq!(std::fs::read(game.join("kiln/.install.json")).unwrap(), receipt_before);
    assert_eq!(install::read_receipt(&game).unwrap(), Some(old.clone()));
    for f in &old.files {
        if f.path != "kiln/plugins/eml/edited.dll" {
            assert_eq!(hash::sha256_file(&game.join(&f.path)).unwrap().0, f.sha256, "{} restored", f.path);
        }
    }
    assert!(!game.join("kiln/plugins/fresh/fresh.dll").exists());
    assert_eq!(std::fs::read(game.join("kiln/plugins/eml/edited.dll")).unwrap(), b"player edit");
    std::fs::remove_dir(game.join("kiln/.install.json.tmp")).unwrap();
    let r = install::install(&dirs, &client(&game), &b2, &options, &mut NoProgress).unwrap();
    assert_eq!(r.runtime.deselected.as_deref().unwrap(), ["emf", "eml"]);
    assert!(!game.join("kiln/plugins/eml/eml.dll").exists());
    assert_eq!(std::fs::read(game.join("kiln/plugins/eml/edited.dll")).unwrap(), b"player edit");
    assert!(game.join("kiln/plugins/fresh/fresh.dll").is_file());
    assert_eq!(std::fs::read(game.join("kiln/plugins/eml/settings.json")).unwrap(), b"settings");
}

#[test]
fn review_samples_addition_keeps_opt_outs_and_resolves_the_server_selection_under_the_install_lock() {
    let t = tmp("parts-server-samples");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("server");
    put(&game, "enshrouded_server.exe", b"MZ");
    let mut inst = client(&game);
    inst.kind = GameKind::Server;
    inst.exe = "enshrouded_server.exe".into();
    let b1 = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&dirs, &inst, &b1, &InstallOptions {
        components: Some(vec!["core".into(), "sigdb-server".into()]), ..Default::default()
    }, &mut NoProgress).unwrap();
    let s = stage_plus(&t.0, "b", &[("eml", true)]);
    let path = s.join("kiln-runtime.json");
    let mut m: serde_json::Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
    m["components"]["eml"]["requires"] = serde_json::json!(["emf"]);
    std::fs::write(path, serde_json::to_vec(&m).unwrap()).unwrap();
    let b2 = bundle::create(&s, &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let r = install::install_adding(&dirs, &inst, &b2, &InstallOptions::default(), &["samples".into()], &mut NoProgress).unwrap();
    assert_eq!(comps(&r), ["core", "emf", "eml", "samples", "sigdb-server"]);
    assert_eq!(r.runtime.deselected.as_deref().unwrap(), ["emf"]);
    assert!(game.join("kiln/mods/hello/Hello.dll").is_file());
    assert!(!game.join("kiln/sigdb/client.json").exists());
    // A server-to-client receipt mismatch must fail before changing either files or preference.
    put(&game, "enshrouded.exe", b"MZ");
    let before = std::fs::read(game.join("kiln/.install.json")).unwrap();
    assert_eq!(install::install(&dirs, &client(&game), &b1, &InstallOptions::default(), &mut NoProgress).unwrap_err().code, ErrorCode::Conflict);
    assert_eq!(std::fs::read(game.join("kiln/.install.json")).unwrap(), before);
    assert_eq!(std::fs::read(game.join("kiln/plugins/eml/eml.dll")).unwrap(), b"eml b");
}

/// A file-level inventory, including nested SF config/mods and legacy EML backups (not just the proxy).
fn sf_inventory(game: &Path) -> std::collections::BTreeMap<String, String> {
    fn walk(root: &Path, dir: &Path, out: &mut std::collections::BTreeMap<String, String>) {
        for e in std::fs::read_dir(dir).unwrap().flatten() {
            let p = e.path();
            if p == root.join("kiln") { continue; }
            if e.file_type().unwrap().is_dir() { walk(root, &p, out); }
            else { out.insert(p.strip_prefix(root).unwrap().to_string_lossy().into_owned(), hash::sha256_file(&p).unwrap().0); }
        }
    }
    let mut out = Default::default();
    walk(game, game, &mut out);
    out
}

fn sf_package(root: &Path, id: &str) -> PathBuf {
    let folder = root.join(id);
    put(&folder, "mod.json", format!(r#"{{"id":"{id}","name":"{id}","version":"1.0.0"}}"#).as_bytes());
    put(&folder, "src/mod.lua", b"return {}");
    put(&folder, "extended.mod.json", b"{\r\n  \"schemaVersion\": 1,\r\n  \"enabled\": true,\r\n  \"settings\": {\"speed\": 2}\r\n}\r\n");
    folder
}

fn sf_setup(root: &Path) -> (DataDirs, GameInstall, PathBuf, kiln_manage::profile::Profile) {
    use kiln_manage::{library, profile};
    let dirs = DataDirs::at(root.join("data"));
    let game = root.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    put(&game, "dinput8.dll", &build_test_dll(&["ShroudforgeSetDinput8Provider"], b"original SF"));
    put(&game, "dbghelp.dll", &build_test_dll(&["MiniDumpWriteDump"], b"shroudforge/shroudforge-runtime.dll"));
    put(&game, "winmm.dll", &build_test_dll(&["ShroudforgeStop"], b""));
    put(&game, "shroudforge/shroudforge-runtime.dll", b"player SF runtime");
    put(&game, "shroudforge/config/modloader-config.json", br#"{"paths":{"mods":"SF-user-mods"},"modules":{"updater":false}}"#);
    put(&game, "shroudforge/state.json", br#"{"previousPlayerState":true}"#);
    // An earlier SF/EML writer's working patch and immutable backup must not be made vanilla by uninstall.
    for (name, bytes) in [("enshrouded.kfc", "previous SF patch"), ("enshrouded.kfc_resources", "previous SF resources"),
        ("enshrouded.kfc.bak", "prior vanilla"), ("enshrouded.kfc_resources.bak", "prior resource baseline"),
        ("enshrouded.kfc.bak.integrity", "previous writer seal"), ("enshrouded_000.dat", "original payload")] {
        put(&game, name, bytes.as_bytes());
    }
    sf_package(&game.join("SF-user-mods"), "player-mod");
    let src = sf_package(&root.join("src"), "kiln-added");
    let imported = library::import(&dirs, &[src], &mut NoProgress).unwrap();
    let r = imported.imported.first().expect("SF imported");
    let mut profile = profile::create(&dirs, "SF profile", None).unwrap();
    profile.mods.shroudforge.push(profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true });
    profile = profile::save(&dirs, &profile).unwrap();
    let zip = bundle::create(&stage(root, "sf-a", false), &root.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    (dirs, client(&game), zip, profile)
}

#[test]
fn sf_restore_install_use_switch_repeat_upgrade_uninstall_file_roundtrip() {
    use kiln_manage::profile;
    let t = tmp("sf-roundtrip");
    let (dirs, gi, zip, p) = sf_setup(&t.0);
    let before = sf_inventory(&gi.path);
    let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
    let first = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    let original = first.replaced.iter().find(|r| r.path == "dinput8.dll").unwrap().clone();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    assert!(kiln_manage::shroudforge::read_mod(&gi.path.join("SF-user-mods/kiln-added")).unwrap().enabled);
    let empty = profile::create(&dirs, "Empty", None).unwrap();
    profile::activate(&dirs, &empty.id, &gi).unwrap();
    assert!(!kiln_manage::shroudforge::read_mod(&gi.path.join("SF-user-mods/kiln-added")).unwrap().enabled);
    profile::activate(&dirs, &p.id, &gi).unwrap();
    let twice = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    assert_eq!(twice.replaced.iter().find(|r| r.path == "dinput8.dll"), Some(&original), "first backup survives repeat install");
    let upgrade = bundle::create(&stage(&t.0, "sf-b", false), &t.0.join("out"), &self::opts(1_793_880_000, "bbbbbbb")).unwrap();
    let upgraded = install::install(&dirs, &gi, &upgrade, &opts, &mut NoProgress).unwrap();
    assert_eq!(upgraded.replaced.iter().find(|r| r.path == "dinput8.dll"), Some(&original));
    install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(sf_inventory(&gi.path), before, "uninstall must undo unchanged placed SF files, not just restore the proxy");
    // A second install/use/uninstall is the same roundtrip, despite retained kiln/ configuration and profiles.
    install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(sf_inventory(&gi.path), before);
}

#[test]
fn sf_restore_deactivate_removes_unchanged_placed_mods_but_not_player_mods() {
    let t = tmp("sf-deactivate");
    let (dirs, gi, zip, p) = sf_setup(&t.0);
    install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    let before = sf_inventory(&gi.path);
    kiln_manage::profile::activate(&dirs, &p.id, &gi).unwrap();
    kiln_manage::profile::deactivate(&dirs, &gi).unwrap();
    assert_eq!(sf_inventory(&gi.path), before, "legacy mode must not keep running a profile's SF mods");
}

#[test]
fn sf_restore_retains_player_edits_unknown_old_receipts_and_unreceipted_markers() {
    use kiln_manage::profile;
    for scenario in ["settings", "added-file", "changed-code", "old-receipt", "unreceipted"] {
        let t = tmp(&format!("sf-conflict-{scenario}"));
        let (dirs, gi, zip, p) = sf_setup(&t.0);
        install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
        profile::activate(&dirs, &p.id, &gi).unwrap();
        let dst = gi.path.join("SF-user-mods/kiln-added");
        match scenario {
            "settings" => { kiln_manage::shroudforge::set_setting(&dst, "speed", &serde_json::json!(7)).unwrap(); }
            "added-file" => put(&dst, ".player-settings/private.txt", b"keep me"),
            "changed-code" => put(&dst, "src/mod.lua", b"player code"),
            "old-receipt" | "unreceipted" => {
                let file = gi.path.join("kiln/state/library-placements.json");
                let mut v: serde_json::Value = serde_json::from_slice(&std::fs::read(&file).unwrap()).unwrap();
                if scenario == "old-receipt" { for p in v.as_array_mut().unwrap() { p.as_object_mut().unwrap().remove("extension"); } }
                else { v = serde_json::json!([]); }
                std::fs::write(file, serde_json::to_vec(&v).unwrap()).unwrap();
            }
            _ => unreachable!(),
        }
        let own_before = sf_inventory(&gi.path);
        let report = install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
        assert!(dst.is_dir(), "{scenario}: player files must not disappear");
        for (path, expected) in own_before.iter().filter(|(p, _)| p.starts_with("SF-user-mods/")) {
            assert_eq!(&sf_inventory(&gi.path)[path], expected, "{scenario}: {path} changed");
        }
        if scenario != "unreceipted" {
            assert_eq!(report.placements.retained.len(), 1, "{scenario}: {report:?}");
            assert_eq!(report.placements.retained[0].path, dst);
            assert!(report.placements.retained[0].may_run);
            assert!(report.placements.warning().unwrap().contains("may still run through Kiln or another loader"));
        }
    }
}

#[test]
fn sf_restore_settings_remain_player_owned_across_switch_and_mod_upgrade() {
    use kiln_manage::{library, profile};
    let t = tmp("sf-settings-upgrade");
    let (dirs, gi, zip, mut p) = sf_setup(&t.0);
    install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    let dst = gi.path.join("SF-user-mods/kiln-added");
    kiln_manage::shroudforge::set_setting(&dst, "speed", &serde_json::json!(7)).unwrap();
    let empty = profile::create(&dirs, "Empty", None).unwrap();
    profile::activate(&dirs, &empty.id, &gi).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    let src = t.0.join("src/kiln-added");
    put(&src, "mod.json", br#"{"id":"kiln-added","name":"Upgrade","version":"2.0.0"}"#);
    let imported = library::import(&dirs, &[src], &mut NoProgress).unwrap();
    let r = &imported.imported[0];
    p.mods.shroudforge[0].version = r.version.clone();
    p.mods.shroudforge[0].hash = r.hash.clone();
    p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    let report = profile::deactivate_report(&dirs, &gi).unwrap();
    assert_eq!(report.retained.len(), 1);
    assert_eq!(kiln_manage::shroudforge::read_mod(&dst).unwrap().settings[0].value, 7);
    assert_eq!(report.retained[0].path, dst);
}

/// A retained SET folder can be read by Kiln itself, not only a separately installed loader.
#[test]
fn retained_set_cleanup_warns_that_kiln_can_still_run_it_without_a_standalone_loader() {
    use kiln_manage::{library, manifest::ModKind, own_loaders, profile, task::Progress};
    #[derive(Default)]
    struct Said(Vec<String>);
    impl Progress for Said {
        fn report(&mut self, _: Option<f32>, message: &str) { self.0.push(message.into()); }
    }
    for uninstall in [false, true] {
        let t = tmp(&format!("set-cleanup-warning-{uninstall}"));
        let dirs = DataDirs::at(t.0.join("data"));
        let game = t.0.join("game");
        put(&game, "enshrouded.exe", b"MZ");
        let gi = client(&game);
        let zip = bundle::create(&stage(&t.0, "set-warning", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        install::install(&dirs, &gi, &zip, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert!(own_loaders::find(&game, None).is_empty(), "there is no standalone loader");
        let src = t.0.join("src/set-player");
        put(&src, "init.lua", b"return {}");
        let imported = library::import(&dirs, &[src], &mut NoProgress).unwrap();
        let r = imported.imported.iter().find(|r| r.kind == ModKind::Set).unwrap();
        let mut p = profile::create(&dirs, "SET", None).unwrap();
        p.mods.set.push(profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true });
        let p = profile::save(&dirs, &p).unwrap();
        profile::activate(&dirs, &p.id, &gi).unwrap();
        let dst = game.join("shrouded_engine_tweaks/mods/set-player");
        put(&dst, "init.lua", b"player code");
        let empty = profile::create(&dirs, "Empty", None).unwrap();
        let activation = profile::activate(&dirs, &empty.id, &gi).unwrap();
        let retained = activation.retained.iter().find(|r| r.path == dst).unwrap();
        assert!(retained.may_run && retained.reason.contains("Kiln's SET plugin"), "{activation:?}");
        let mut said = Said::default();
        let cleanup = if uninstall {
            install::uninstall_report(&dirs, &gi, &mut said).unwrap().placements
        } else {
            let cleanup = profile::deactivate_report(&dirs, &gi).unwrap();
            assert!(profile::read_game_profile(&game).unwrap().is_none(), "the next start uses legacy mode");
            cleanup
        };
        assert!(cleanup.retained.iter().any(|r| r.path == dst && r.may_run), "{cleanup:?}");
        let warning = cleanup.warning().unwrap();
        assert!(warning.contains("These mods may still run through Kiln or another loader; review or move these folders with the game closed."),
            "retained SET can still run through Kiln without a standalone loader: {warning}");
        assert!(!warning.contains("standalone loader"));
        if uninstall { assert!(said.0.contains(&warning), "uninstall progress must carry the warning: {:?}", said.0); }
        assert_eq!(std::fs::read(dst.join("init.lua")).unwrap(), b"player code");
    }
}

/// Ownership accepts generated and documented mutable files for reapply, but cleanup must not turn that acceptance
/// into authority to delete them. Exercise both callers on the combined SET/SF receipt implementation.
#[test]
fn cleanup_retains_runtime_settings_on_deactivate_and_uninstall() {
    use kiln_manage::{engine_mods, library, manifest::ModKind, profile};
    for uninstall in [false, true] {
        for kind in [ModKind::Set, ModKind::Eml, ModKind::ShroudForge] {
            for shipped in [false, true] {
                let t = tmp(&format!("cleanup-player-{}-{uninstall}-{shipped}", kind.as_str()));
                let (dirs, gi, zip, mut p) = sf_setup(&t.0);
                let (src, id, rel, dst) = match kind {
                    ModKind::Set => {
                        let src = t.0.join("src/set-player");
                        put(&src, "init.lua", b"return {}");
                        (src, "set-player", "settings.json", gi.path.join("shrouded_engine_tweaks/mods/set-player"))
                    }
                    ModKind::Eml => {
                        let src = t.0.join("src/eml-player");
                        put(&src, "mod.json", br#"{"id":"eml-player","name":"EML Player","version":"1.0.0","capabilities":["patch"]}"#);
                        put(&src, "src/mod.lua", b"return {}");
                        (src, "eml-player", "config.txt", gi.path.join("SF-user-mods/eml-player"))
                    }
                    ModKind::ShroudForge => (t.0.join("src/kiln-added"), "kiln-added", "runtime/settings.json", gi.path.join("SF-user-mods/kiln-added")),
                    _ => unreachable!(),
                };
                // SF has no arbitrary mutable shipped-file exception: its "shipped" case is a changed setting in its
                // shipped extended.mod.json, the other one a runtime file it adds after placement.
                if shipped && kind != ModKind::ShroudForge { put(&src, rel, b"defaults"); }
                let imported = library::import(&dirs, &[src], &mut NoProgress).unwrap();
                let r = imported.imported.iter().chain(&imported.existing).find(|r| r.kind == kind && r.id == id).unwrap();
                *p.mods.list_mut(kind) = vec![profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true }];
                p = profile::save(&dirs, &p).unwrap();
                install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
                profile::activate(&dirs, &p.id, &gi).unwrap();
                if shipped && kind == ModKind::ShroudForge {
                    kiln_manage::shroudforge::set_setting(&dst, "speed", &serde_json::json!(7)).unwrap();
                } else {
                    put(&dst, rel, b"player runtime settings");
                }
                let folder = sf_inventory(&dst);
                let report = if uninstall {
                    install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap().placements
                } else {
                    profile::deactivate_report(&dirs, &gi).unwrap()
                };
                assert!(report.retained.iter().any(|r| r.path == dst && r.may_run), "{kind:?}/{shipped}/{uninstall}: {report:?}");
                assert!(!report.removed.contains(&dst));
                assert_eq!(sf_inventory(&dst), folder, "{kind:?}/{shipped}/{uninstall}: the whole folder stays as it was");
                // The receipt still records this as a retained placement; a second cleanup cannot adopt it as disposable.
                let again = engine_mods::unplace(&dirs, &gi.path).unwrap();
                assert!(again.retained.iter().any(|r| r.path == dst));
                assert_eq!(sf_inventory(&dst), folder);
            }
        }
    }
}

fn sf_legacy_helpers(game: &Path, receipt: &mut install::InstallReceipt) {
    use install::{ReplacedAction, ReplacedClass, ReplacedFile};
    // A real pre-compat receipt shape: old switch-from-SF displaced all three bootstrap/helper DLLs.
    for rel in ["dbghelp.dll", "winmm.dll"] {
        let (sha256, size) = hash::sha256_file(&game.join(rel)).unwrap();
        let backup = format!("kiln/backups/legacy/{rel}");
        put(game, &backup, &std::fs::read(game.join(rel)).unwrap());
        std::fs::remove_file(game.join(rel)).unwrap();
        receipt.replaced.push(ReplacedFile { path: rel.into(), sha256, size: Some(size), class: Some(ReplacedClass::ShroudForge),
            action: ReplacedAction::BackedUp, chain_path: None, backup: Some(backup), engine: None });
    }
    std::fs::write(game.join("kiln/.install.json"), serde_json::to_vec(&receipt).unwrap()).unwrap();
}

#[test]
fn sf_restore_legacy_switch_receipt_repairs_missing_helpers_during_reinstall() {
    let t = tmp("sf-legacy-helpers");
    let (dirs, gi, zip, _) = sf_setup(&t.0);
    let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
    let before = sf_inventory(&gi.path);
    let mut receipt = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    sf_legacy_helpers(&gi.path, &mut receipt);
    install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    for rel in ["dbghelp.dll", "winmm.dll"] {
        assert!(gi.path.join(rel).is_file(), "legacy switch backup must restore {rel} before SF is used again");
        assert_eq!(hash::sha256_file(&gi.path.join(rel)).unwrap().0, before[rel]);
    }
    install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(sf_inventory(&gi.path), before);
}

#[test]
fn sf_restore_legacy_helper_recovery_preserves_newer_helpers_and_first_backups() {
    let t = tmp("sf-legacy-conflict");
    let (dirs, gi, zip, _) = sf_setup(&t.0);
    let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
    let mut receipt = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    sf_legacy_helpers(&gi.path, &mut receipt);
    let replacement = build_test_dll(&["MiniDumpWriteDump"], b"player updated SF helper");
    put(&gi.path, "dbghelp.dll", &replacement);
    let (updated, report) = install::install_report(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    assert_eq!(updated.replaced, receipt.replaced);
    assert_eq!(report.restored_shroudforge, ["winmm.dll"]);
    assert_eq!(report.warnings.len(), 1);
    assert!(report.warnings[0].contains("kiln/backups/legacy/dbghelp.dll"));
    let report = install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(report.warnings.len(), 1);
    assert_eq!(std::fs::read(gi.path.join("dbghelp.dll")).unwrap(), replacement);
    assert_eq!(hash::sha256_file(&gi.path.join("kiln/backups/legacy/dbghelp.dll")).unwrap().0,
        receipt.replaced.iter().find(|r| r.path == "dbghelp.dll").unwrap().sha256);
}

#[test]
fn sf_restore_legacy_helper_recovery_rolls_back_a_later_failed_install() {
    let t = tmp("sf-legacy-rollback-late-receipt-failure");
    let (dirs, gi, zip, _) = sf_setup(&t.0);
    let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
    let mut receipt = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
    sf_legacy_helpers(&gi.path, &mut receipt);
    std::fs::create_dir(gi.path.join("kiln/.install.json.tmp")).unwrap();
    let before = sf_inventory(&gi.path);
    let installed_before = std::fs::read(gi.path.join("dinput8.dll")).unwrap();
    let error = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap_err();
    assert_eq!(error.code, BLOCKED_TEMP_FILE);
    assert_eq!(sf_inventory(&gi.path), before, "no partially recovered helpers");
    assert_eq!(std::fs::read(gi.path.join("dinput8.dll")).unwrap(), installed_before);
    assert_eq!(install::read_receipt(&gi.path).unwrap(), Some(receipt));
}

/// The helpers are a courtesy restore of files Kiln does not own: a backup that is gone or changed (the player cleaned
/// kiln/backups), with no good copy in the launcher's data folder either, is a warning, never a refused update. With
/// ShroudForge itself removed from the game folder they are not put back at all.
#[test]
fn legacy_shroudforge_helper_backups_never_block_an_update() {
    for scenario in ["missing", "corrupt", "data-copy", "shroudforge-removed"] {
        let t = tmp(&format!("sf-legacy-courtesy-{scenario}"));
        let (dirs, gi, zip, _) = sf_setup(&t.0);
        let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
        let mut receipt = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
        sf_legacy_helpers(&gi.path, &mut receipt);
        let winmm = std::fs::read(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap();
        match scenario {
            "missing" => std::fs::remove_file(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap(),
            "corrupt" => put(&gi.path, "kiln/backups/legacy/winmm.dll", b"corrupt backup"),
            "data-copy" => {
                // the second copy every install backup has in the launcher's data folder
                put(&dirs.backups().join("install").join(&receipt.install_id), "legacy/winmm.dll", &winmm);
                std::fs::remove_file(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap();
            }
            _ => std::fs::remove_dir_all(gi.path.join("shroudforge")).unwrap(),
        }
        let r = install::install_report(&dirs, &gi, &zip, &opts, &mut NoProgress);
        assert!(r.is_ok(), "{scenario}: {:?}", r.err());
        let (updated, report) = r.unwrap();
        assert_eq!(updated.replaced, receipt.replaced, "{scenario}: the receipt keeps both originals");
        match scenario {
            "missing" | "corrupt" => {
                assert_eq!(report.restored_shroudforge, ["dbghelp.dll"], "{scenario}");
                assert!(!gi.path.join("winmm.dll").exists());
                assert!(report.warnings.iter().any(|w| w.contains("winmm.dll") && w.contains("kiln/backups/legacy/winmm.dll")), "{scenario}: {report:?}");
            }
            "data-copy" => {
                assert_eq!(report.restored_shroudforge, ["dbghelp.dll", "winmm.dll"]);
                assert_eq!(std::fs::read(gi.path.join("winmm.dll")).unwrap(), winmm);
            }
            _ => {
                assert!(report.restored_shroudforge.is_empty(), "{report:?}");
                assert!(!gi.path.join("dbghelp.dll").exists() && !gi.path.join("winmm.dll").exists());
            }
        }
    }
}

/// Uninstall in the state an update now accepts: a legacy helper backup gone, the helper itself back at its path with
/// its original bytes, or only the launcher's copy of the backup left. It uninstalls, and warns where nothing can come back.
#[test]
fn uninstall_after_legacy_helper_backups_went_missing() {
    for scenario in ["already-there", "data-copy", "gone"] {
        let t = tmp(&format!("sf-legacy-uninstall-{scenario}"));
        let (dirs, gi, zip, _) = sf_setup(&t.0);
        let opts = InstallOptions { switch_from_shroudforge: true, ..Default::default() };
        let before = sf_inventory(&gi.path);
        let mut receipt = install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap();
        sf_legacy_helpers(&gi.path, &mut receipt);
        let winmm = std::fs::read(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap();
        match scenario {
            "already-there" => {
                install::install(&dirs, &gi, &zip, &opts, &mut NoProgress).unwrap(); // the helpers come back
                std::fs::remove_file(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap();
            }
            "data-copy" => {
                put(&dirs.backups().join("install").join(&receipt.install_id), "legacy/winmm.dll", &winmm);
                std::fs::remove_file(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap();
            }
            _ => std::fs::remove_file(gi.path.join("kiln/backups/legacy/winmm.dll")).unwrap(),
        }
        let r = install::uninstall_report(&dirs, &gi, &mut NoProgress);
        assert!(r.is_ok(), "{scenario}: {:?}", r.err());
        let r = r.unwrap();
        match scenario {
            "gone" => {
                assert!(!gi.path.join("winmm.dll").exists());
                assert!(r.warnings.iter().any(|w| w.contains("winmm.dll")), "{r:?}");
            }
            _ => assert_eq!(sf_inventory(&gi.path), before, "{scenario}"),
        }
    }
}

#[cfg(unix)]
#[test]
fn sf_restore_cleanup_retains_symlinked_placement_without_touching_its_target() {
    use kiln_manage::profile;
    let t = tmp("sf-cleanup-link");
    let (dirs, gi, zip, p) = sf_setup(&t.0);
    install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    let dst = gi.path.join("SF-user-mods/kiln-added");
    let outside = t.0.join("player-elsewhere");
    std::fs::rename(&dst, &outside).unwrap();
    std::os::unix::fs::symlink(&outside, &dst).unwrap();
    let before = sf_inventory(&outside);
    let report = profile::deactivate_report(&dirs, &gi).unwrap();
    assert_eq!(report.retained.len(), 1);
    assert_eq!(report.retained[0].path, dst);
    assert!(report.retained[0].reason.contains("symlink"));
    assert_eq!(sf_inventory(&outside), before);
    assert!(dst.is_symlink());
}

#[test]
fn sf_restore_player_proxy_replacement_survives_uninstall_with_recovery_path() {
    let t = tmp("sf-proxy-conflict");
    let (dirs, gi, zip, _) = sf_setup(&t.0);
    let receipt = install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    let original = receipt.replaced.iter().find(|r| r.path == "dinput8.dll").unwrap();
    let replacement = build_test_dll(&["ShroudforgeSetDinput8Provider"], b"player updated SF");
    put(&gi.path, "dinput8.dll", &replacement);
    let report = install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(gi.path.join("dinput8.dll")).unwrap(), replacement, "uninstall must not undo the player's newer loader");
    assert!(report.kept.contains(&"dinput8.dll".into()));
    assert_eq!(report.warnings.len(), 1);
    assert!(report.warnings[0].contains(original.backup.as_deref().unwrap()));
    assert_eq!(hash::sha256_file(&gi.path.join(original.backup.as_ref().unwrap())).unwrap().0, original.sha256);
}

#[test]
fn sf_restore_activation_never_changes_a_players_own_sf_package_even_when_profile_switch_differs() {
    use kiln_manage::{library, profile};
    let t = tmp("sf-original-switch");
    let (dirs, gi, zip, mut p) = sf_setup(&t.0);
    install::install(&dirs, &gi, &zip, &InstallOptions { switch_from_shroudforge: true, ..Default::default() }, &mut NoProgress).unwrap();
    let own = gi.path.join("SF-user-mods/player-mod");
    let imported = library::import(&dirs, &[own.clone()], &mut NoProgress).unwrap();
    let r = &imported.imported[0];
    p.mods.shroudforge.push(profile::ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: false });
    p = profile::save(&dirs, &p).unwrap();
    let before = std::fs::read(own.join("extended.mod.json")).unwrap();
    profile::activate(&dirs, &p.id, &gi).unwrap();
    assert_eq!(std::fs::read(own.join("extended.mod.json")).unwrap(), before);
    assert!(kiln_manage::shroudforge::read_mod(&own).unwrap().enabled);
    profile::deactivate(&dirs, &gi).unwrap();
    install::uninstall_report(&dirs, &gi, &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(own.join("extended.mod.json")).unwrap(), before);
}

#[test]
fn kiln_from_a_test_build_goes_back_with_the_launcher() {
    // dev.29: the beta's launcher installed its newer Kiln; the player switched the launcher back to the release, whose
    // own Kiln is older. Its next Play puts it in (InstallState.switch_back); the install is the ordinary one.
    let t = tmp("switchback");
    let dirs = DataDirs::at(t.0.join("data"));
    let release = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "f1ad110")).unwrap();
    let beta = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_793_600 + 3600, "8d20598")).unwrap();
    let r = bundle::import(&dirs, &release).unwrap();
    let b = bundle::import(&dirs, &beta).unwrap();
    let game = t.0.join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    let inst = client(&game);
    let by_beta = InstallOptions { installer: Some("kiln-launcher 0.2.0-dev beta 3".into()), ..Default::default() };
    install::install(&dirs, &inst, &beta, &by_beta, &mut NoProgress).unwrap();
    let st = install::status(&dirs, &inst).unwrap();
    assert_eq!(st.upgrade_available, None, "the older Kiln is no update");
    assert_eq!(st.switch_back, None, "kiln-manage alone does not know the launcher's runtime");
    let receipt = st.receipt.as_ref().unwrap();
    assert!(install::installed_by_test_build(receipt));
    let list = bundle::list(&dirs).unwrap();
    let back = install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Client, Some(&r.version), false, &list);
    assert_eq!(back, Some(install::SwitchBack { from: b.version.clone(), to: r.version.clone() }));
    // a test build of the launcher keeps what the game has; the same Kiln is nothing to do; no receipt, nothing
    assert_eq!(install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Client, Some(&r.version), true, &list), None);
    assert_eq!(install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Client, Some(&b.version), false, &list), None);
    assert_eq!(install::switch_back(None, kiln_manage::manifest::RunSide::Client, Some(&r.version), false, &list), None);
    assert_eq!(install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Client, None, false, &list), None);
    // the launcher's runtime must be one this side can take
    assert_eq!(install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Server, Some(&r.version), false, &[]), None);

    // the existing install path puts the older Kiln in, with its receipt; then there is nothing to switch back
    let by_release = InstallOptions { installer: Some("kiln-launcher 0.2.0-dev".into()), ..Default::default() };
    install::install(&dirs, &inst, &release, &by_release, &mut NoProgress).unwrap();
    let st = install::status(&dirs, &inst).unwrap();
    let receipt = st.receipt.as_ref().unwrap();
    assert_eq!(receipt.runtime.version, r.version);
    assert!(!install::installed_by_test_build(receipt));
    assert_eq!(install::switch_back(Some(receipt), kiln_manage::manifest::RunSide::Client, Some(&r.version), false, &list), None);
    assert_eq!(st.upgrade_available.as_deref(), Some(b.version.as_str()), "the beta's Kiln is newer: offered as before, to a tester");
    // a release launcher whose own Kiln is newer than the beta's Kiln in the game: the ordinary update, no switch back
    install::install(&dirs, &inst, &beta, &by_beta, &mut NoProgress).unwrap();
    let receipt = install::status(&dirs, &inst).unwrap().receipt.unwrap();
    assert_eq!(install::switch_back(Some(&receipt), kiln_manage::manifest::RunSide::Client, Some(&b.version), false, &list), None);
}

#[test]
fn only_a_launcher_test_build_counts_as_one() {
    let receipt = |installer: Option<&str>| install::InstallReceipt {
        format: 1, install_id: "x".into(), installed: "2026-11-15T00:00:00Z".into(), updated: None, installer: installer.map(String::from),
        runtime: install::ReceiptRuntime { version: "0.2.0-dev+20261115.0000000".into(), sha256: None, components: vec![], deselected: None },
        side: kiln_manage::manifest::RunSide::Client, platform: None, game: None, files: vec![], replaced: vec![], emf_content: None,
    };
    assert!(install::installed_by_test_build(&receipt(Some("kiln-launcher 0.2.0-dev beta 3"))));
    assert!(install::installed_by_test_build(&receipt(Some("kiln-launcher 0.2.0-dev.29 beta 12"))));
    for i in [None, Some("kiln-launcher 0.2.0-dev"), Some("kilnctl 0.2.0-dev beta 3"), Some("kiln-manage 0.2.0-dev"), Some("kiln-launcher 0.2.0-dev beta"),
              Some("kiln-launcher 0.2.0-dev beta x"), Some("kiln-launcher 0.2.0-dev beta 3 extra"), Some("kiln-launcher 0.2.0-dev+beta.3")] {
        assert!(!install::installed_by_test_build(&receipt(i)), "{i:?}");
    }
}

/// Enshrouded ModLoader 0.6.15 installs itself next to Kiln as a Kiln native module (its Install.cmd:
/// kiln/native/enshrouded-modloader/modloader.dll + native.json) and keeps its per-world profiles and settings, and its
/// installer's backups, beside the game (Mods/EnshroudedModLoader/worlds/, RandomWorld/). Kiln's runtime install, update,
/// repair (the same bundle again), profile activation, rollback and uninstall never touch any of it: none of it is in
/// Kiln's receipt or placements.
#[test]
fn enshrouded_modloaders_native_module_and_its_worlds_survive_install_repair_activation_and_uninstall() {
    use kiln_manage::profile;
    let t = tmp("dllmod-native-module");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let inst = client(&game);
    let make = |tag: &str, epoch, git| bundle::import(&dirs, &bundle::create(&stage(&t.0, tag, false), &t.0.join("out"), &opts(epoch, git)).unwrap()).unwrap();
    let a = make("a", 1_793_793_600, "aaaaaaa");
    let b = make("b", 1_793_880_000, "bbbbbbb");
    install::install(&dirs, &inst, &a.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    // what his Install.cmd leaves, after Kiln was installed
    let his: Vec<(&str, Vec<u8>)> = vec![
        ("kiln/native/enshrouded-modloader/modloader.dll", build_test_dll(&["DirectInput8Create", "kiln_native_init"], b"ENSHROUDED_MODS_V1\0")),
        ("kiln/native/enshrouded-modloader/native.json", br#"{"format":1,"id":"enshrouded-modloader","version":"0.6.15","dlls":["modloader.dll"],"phase":"boot","init":"kiln_native_init","builds":["5D9EF2F140B8ED49E30DBEE655841B89D08BAEC20F799A1817E171A18A850C77"]}"#.to_vec()),
        ("Mods/EnshroudedModLoader/worlds/0123456789abcdef0123456789abcdef.mods", b"ENSHROUDED_MODS_V1\ncarryon/carryon.dll\n".to_vec()),
        ("Mods/EnshroudedModLoader/worlds/0123456789abcdef0123456789abcdef.settings-v2/ab.ini", b"ENSHROUDED_SETTINGS_V1\nmove_chests=false\n".to_vec()),
        ("Mods/EnshroudedModLoader/carryon/carryon.dll", build_test_dll(&["EnshroudedModInitialize", "EnshroudedModConfigure"], b"c")),
        ("Mods/EnshroudedModLoader/carryon/carryon.dll.mod", b"ENSHROUDED_PACKAGE_V1\nkind=mod\nversion=0.1.52-dev\nabi=1\n".to_vec()),
        ("RandomWorld/worlds-backup.1/0123456789abcdef0123456789abcdef.mods", b"old".to_vec()),
    ];
    for (rel, data) in &his { put(&game, rel, data); }
    let same = |when: &str| for (rel, data) in &his {
        assert_eq!(std::fs::read(game.join(rel)).ok().as_deref(), Some(data.as_slice()), "{when}: {rel}");
    };
    install::install(&dirs, &inst, &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    same("update");
    install::install(&dirs, &inst, &b.file, &InstallOptions::default(), &mut NoProgress).unwrap();
    same("repair");
    let mut p = profile::create(&dirs, "With his loader", None).unwrap();
    p.dropins = kiln_manage::manifest::ModKind::ALL.to_vec();
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    same("activation");
    install::rollback(&dirs, &inst, &a.version, &mut NoProgress).unwrap();
    same("rollback");
    install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
    same("uninstall");
}

#[test]
fn uninstall_always_keeps_character_and_world_storage_even_if_a_receipt_lists_it() {
    let t = tmp("storage-retention");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let staged = stage(&t.0, "storage", false);
    for path in ["kiln/data/characters/a.json", "kiln/data/worlds/world-a/generations/1.json"] {
        put(&staged, &format!("core/{path}"), b"stored items");
    }
    let bundle = bundle::create(&staged, &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    install::install(&dirs, &inst, &bundle, &InstallOptions::default(), &mut NoProgress).unwrap();
    install::uninstall_report(&dirs, &inst, &mut NoProgress).unwrap();
    for path in ["kiln/data/characters/a.json", "kiln/data/worlds/world-a/generations/1.json"] {
        assert_eq!(std::fs::read(game.join(path)).unwrap(), b"stored items", "{path}");
    }
    assert!(!game.join("kiln/kiln-core.dll").exists());
}

// ---- Ultimate ASI Loader under both names (KR-NXM5, launcher 31.24) ----

/// A stand-in Ultimate ASI Loader; `version` puts a VS_VERSION_INFO resource with the file version a.b.c in it.
fn ual(tag: &str, version: Option<(u16, u16, u16)>) -> Vec<u8> {
    let mut extra = format!("{tag}\0").into_bytes();
    if let Some((a, b, c)) = version {
        let mut v = vec![0u8; 6];
        v.extend("VS_VERSION_INFO\0".encode_utf16().flat_map(|u| u.to_le_bytes()));
        while v.len() % 4 != 0 { v.push(0); }
        for x in [0xFEEF_04BDu32, 0x0001_0000, (u32::from(a) << 16) | u32::from(b), u32::from(c) << 16] { v.extend(x.to_le_bytes()); }
        v.extend([0u8; 36]);
        extra.extend(v);
    }
    build_test_dll(&["DirectInput8Create", "IsUltimateASILoader"], &extra)
}

/// Progress lines, as the launcher's log gets them.
#[derive(Default)]
struct Lines(Vec<String>);
impl kiln_manage::task::Progress for Lines {
    fn report(&mut self, _: Option<f32>, message: &str) { self.0.push(message.to_string()); }
}

fn is_kiln_proxy(p: &Path) -> bool {
    kiln_manage::pe::classify_proxy(p).unwrap().kind == kiln_manage::pe::ProxyKind::Kiln
}

/// The sentence the install result, the launcher's message and the log carry for a second copy of UAL.
fn says_second_copy(warnings: &[String], lines: &Lines) -> String {
    let w = warnings.iter().find(|w| w.contains("second copy of Ultimate ASI Loader"))
        .unwrap_or_else(|| panic!("no second-copy warning in {warnings:?}")).clone();
    assert!(w.contains("Multi DLL Installer") && w.contains("Vortex") && w.contains("kiln/backups/install-"), "{w}");
    assert!(lines.0.iter().any(|l| l == &w), "the log has it too: {:?}", lines.0);
    // (31.25 review, support) what to do when it comes back: Repair again. Never "turn off its deployment": a Vortex
    // purge could then delete what is by then Kiln's dinput8.dll, and Multi DLL Installer may have no such switch
    assert!(w.contains("press Repair on the Runtime page again") && !w.contains("turn off"), "{w}");
    w
}

/// Kiln chained UAL as xinput9_1_0.dll; then another mod manager wrote the same UAL back as dinput8.dll. An update no
/// longer refuses: the second copy goes to the backup, Kiln's proxy is dinput8.dll again, the chained copy stays.
#[test]
fn ual_redeployed_over_kilns_proxy_with_the_same_bytes_is_backed_up_not_refused() {
    let t = tmp("ual-same");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b = bundle::create(&stage(&t.0, "b", false), &t.0.join("out"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let g = t.0.join("game");
    let asi = ual("one", Some((5, 2, 1)));
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &asi);
    let before = outside_kiln(&g);
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), asi);
    // Multi DLL Installer / Vortex deploys it again
    put(&g, "dinput8.dll", &asi);
    let mut lines = Lines::default();
    let (r, rep) = install::install_report(&dirs, &client(&g), &b, &InstallOptions::default(), &mut lines).unwrap();
    assert!(is_kiln_proxy(&g.join("dinput8.dll")));
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), asi);
    assert_eq!(chain::read(&g).unwrap().chain.iter().filter(|e| e.path.eq_ignore_ascii_case("..\\xinput9_1_0.dll")).count(), 1);
    let w = says_second_copy(&rep.warnings, &lines);
    assert!(w.starts_with("Kiln put its loader back as dinput8.dll"), "an installed Kiln's proxy came back: {w}");
    let last = r.replaced.last().unwrap();
    assert_eq!((last.path.as_str(), last.action, last.engine), ("dinput8.dll", install::ReplacedAction::BackedUp, Some(kiln_manage::pe::ProxyKind::UltimateAsiLoader)));
    let backup = last.backup.as_deref().unwrap();
    assert!(w.contains(backup), "{w}");
    assert_eq!(std::fs::read(g.join(backup)).unwrap(), asi);
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&g), before, "uninstall gives back the folder Kiln first found");
}

/// Repair (the installed bundle again) on the same folder: the same outcome.
#[test]
fn repair_with_ual_under_both_names_works() {
    let t = tmp("ual-repair");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    let asi = ual("one", None);
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &asi);
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &asi);
    let st = install::status(&dirs, &client(&g)).unwrap();
    assert!(st.modified.contains(&"dinput8.dll".to_string()), "the Runtime page shows it changed: {:?}", st.modified);
    let mut lines = Lines::default();
    let (r, rep) = install::install_report(&dirs, &client(&g), &a, &InstallOptions::default(), &mut lines).unwrap();
    says_second_copy(&rep.warnings, &lines);
    assert!(is_kiln_proxy(&g.join("dinput8.dll")));
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), asi);
    assert!(install::modified_files(&g, &r).is_empty());
    // and once more: nothing to back up, no warning
    let (_, rep) = install::install_report(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(rep.warnings.is_empty(), "{:?}", rep.warnings);
}

#[cfg(unix)]
#[test]
fn repair_never_replaces_an_unreadable_player_edit() {
    use std::os::unix::fs::PermissionsExt;
    let t = tmp("repair-unreadable");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    put(&g, "enshrouded.exe", b"MZ");
    let reinstall = || install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress);
    reinstall().unwrap();
    let rel = "kiln/kiln-core.dll";
    put(&g, rel, b"player edit");
    let path = g.join(rel);
    std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0)).unwrap();
    if std::fs::File::open(&path).is_ok() { return; } // a privileged test runner can still back it up
    let status = serde_json::to_value(install::status(&dirs, &client(&g)).unwrap()).unwrap();
    let result = reinstall();
    std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600)).unwrap();
    assert_eq!(std::fs::read(&path).unwrap(), b"player edit");
    assert!(result.is_err());
    assert!(status["repairBlocked"].as_str().unwrap_or("").contains(rel));
}

#[test]
fn repair_status_reports_proxy_conflicts_but_allows_an_unknown_dll() {
    let t = tmp("repair-eligibility");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    put(&g, "enshrouded.exe", b"MZ");
    let reinstall = || install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress);
    let blocked = || serde_json::to_value(install::status(&dirs, &client(&g)).unwrap()).unwrap()["repairBlocked"].clone();
    reinstall().unwrap();
    put(&g, "xinput9_1_0.dll", b"player file");
    put(&g, "dinput8.dll", &ual("one", None));
    assert!(blocked().as_str().unwrap_or("").contains("xinput9_1_0.dll"));
    assert!(install::ual_over_proxy(&g).unwrap().contains("move one of them away first"));
    put(&g, "dinput8.dll", b"not a DLL");
    assert!(blocked().as_str().unwrap_or("").contains("not a 64-bit DLL"));
    let unknown = build_test_dll(&["DirectInput8Create"], b"unknown");
    put(&g, "dinput8.dll", &unknown);
    put(&g, "kiln/chain.ini", &vec![b';'; chain::MAX_BYTES - 1]);
    assert!(blocked().is_string(), "adding a line would exceed the size limit");
    std::fs::remove_file(g.join("kiln/chain.ini")).unwrap();
    assert!(blocked().is_null());
    reinstall().unwrap();
    assert_eq!(std::fs::read(g.join("kiln/chain/unknown-dinput8.dll")).unwrap(), unknown);
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), b"player file");
}

/// Two different builds of UAL: the newer one runs as xinput9_1_0.dll, the other goes to the backup.
#[test]
fn ual_under_both_names_with_different_versions_keeps_the_newer_one_chained() {
    let t = tmp("ual-versions");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let (old, new) = (ual("old", Some((4, 8, 0))), ual("new", Some((5, 2, 1))));
    // a newer UAL deployed over Kiln's proxy: it takes the chained name, the older chained copy goes to the backup
    let g = t.0.join("newer");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &old);
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &new);
    let mut lines = Lines::default();
    let (r, rep) = install::install_report(&dirs, &client(&g), &a, &InstallOptions::default(), &mut lines).unwrap();
    assert!(is_kiln_proxy(&g.join("dinput8.dll")));
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), new);
    let w = says_second_copy(&rep.warnings, &lines);
    assert!(w.contains("5.2.1") && w.contains("4.8.0"), "{w}");
    let kept_old = std::fs::read_dir(g.join("kiln/backups")).unwrap().flatten()
        .any(|d| std::fs::read(d.path().join("xinput9_1_0.dll")).is_ok_and(|b| b == old));
    assert!(kept_old, "the older copy is in kiln/backups");
    assert!(install::modified_files(&g, &r).is_empty());
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(g.join("dinput8.dll")).unwrap(), new, "uninstall puts the newer UAL back as dinput8.dll");
    assert!(!g.join("xinput9_1_0.dll").exists());

    // an older UAL deployed over Kiln's proxy: the newer chained copy stays, the older goes to the backup
    let g = t.0.join("older");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &new);
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &old);
    let mut lines = Lines::default();
    let (r, rep) = install::install_report(&dirs, &client(&g), &a, &InstallOptions::default(), &mut lines).unwrap();
    assert!(is_kiln_proxy(&g.join("dinput8.dll")));
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), new);
    says_second_copy(&rep.warnings, &lines);
    assert_eq!(std::fs::read(g.join(r.replaced.last().unwrap().backup.as_deref().unwrap())).unwrap(), old);

    // both placed by hand before Kiln, the newer as dinput8.dll: uninstall gives the folder back as it was
    let g = t.0.join("by-hand");
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &new);
    put(&g, "xinput9_1_0.dll", &old);
    let before = outside_kiln(&g);
    let mut lines = Lines::default();
    let (_, rep) = install::install_report(&dirs, &client(&g), &a, &InstallOptions::default(), &mut lines).unwrap();
    let w = says_second_copy(&rep.warnings, &lines);
    // (31.25 review) a first install puts nothing "back": the player's state before it was Install, not Repair
    assert!(w.starts_with("Kiln installed its loader as dinput8.dll") && !w.contains("put its loader back"), "{w}");
    assert!(is_kiln_proxy(&g.join("dinput8.dll")));
    assert_eq!(std::fs::read(g.join("xinput9_1_0.dll")).unwrap(), new);
    assert!(chain::read(&g).unwrap().chain.iter().any(|e| e.path.eq_ignore_ascii_case("..\\xinput9_1_0.dll")), "the kept copy is loaded");
    install::uninstall(&dirs, &client(&g), &mut NoProgress).unwrap();
    assert_eq!(outside_kiln(&g), before);
}

/// UAL at dinput8.dll and a file under xinput9_1_0.dll that is not UAL: still refused, nothing changed (also when
/// Kiln is installed and the UAL came back over its proxy).
#[test]
fn ual_at_dinput8_with_a_foreign_xinput9_1_0_is_still_refused() {
    let t = tmp("ual-foreign");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    put(&g, "enshrouded.exe", b"MZ");
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &ual("one", None));
    for foreign in [b"something else".to_vec(), build_test_dll(&["XInputGetState"], b"a real xinput")] {
        put(&g, "xinput9_1_0.dll", &foreign);
        let before = outside_kiln(&g);
        let e = install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap_err();
        assert_eq!(e.code, ErrorCode::Refused);
        assert!(e.message.contains("another file has that name"), "{}", e.message);
        assert_eq!(outside_kiln(&g), before);
    }
}

/// The other mod manager deploys UAL again after a Repair: Play says so plainly instead of starting the game without
/// Kiln; Repair fixes it again.
#[test]
fn play_says_when_ual_came_back_over_kilns_proxy() {
    let t = tmp("ual-play");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let g = t.0.join("game");
    let asi = ual("one", None);
    put(&g, "enshrouded.exe", b"MZ");
    put(&g, "dinput8.dll", &asi);
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    put(&g, "dinput8.dll", &asi);
    let opened = std::cell::RefCell::new(0);
    let opener = |_: &str| { *opened.borrow_mut() += 1; Ok(()) };
    let req = |mode| kiln_manage::launch::LaunchRequest { mode, profile_id: None, skip_backup: true, unverified_build: None };
    for mode in [kiln_manage::launch::LaunchMode::Profile, kiln_manage::launch::LaunchMode::NoMods] {
        let e = kiln_manage::launch::play_with(&dirs, &client(&g), &req(mode), Some(&[]), &opener).unwrap_err();
        assert_eq!(e.code, ErrorCode::Refused);
        assert!(e.message.contains("Ultimate ASI Loader") && e.message.contains("Repair") && e.message.contains("Vortex"), "{}", e.message);
        assert!(e.message.contains("press Repair again") && !e.message.contains("turn off"), "{}", e.message);
    }
    assert_eq!(*opened.borrow(), 0, "the game is not started without Kiln");
    install::install(&dirs, &client(&g), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    kiln_manage::launch::play_with(&dirs, &client(&g), &req(kiln_manage::launch::LaunchMode::Profile), Some(&[]), &opener).unwrap();
    assert_eq!(*opened.borrow(), 1);
}

fn server(dir: &Path) -> GameInstall {
    let mut srv = client(dir);
    srv.kind = GameKind::Server;
    srv.exe = "enshrouded_server.exe".into();
    srv.platform = Platform::Windows;
    srv
}

/// The files a server install of `bundle` brings (bundle::read + install::plan): what verify_tree checks.
fn server_files(bundle: &Path) -> Vec<kiln_manage::bundle::RuntimeFile> {
    install::plan(&bundle::read(bundle).unwrap(), kiln_manage::manifest::RunSide::Server, None).unwrap()
}

/// (0.2.0-dev.32.17, lane win-deploy) The installed tree is read back from disk: every file the bundle brings, config
/// files aside; a file that is missing or other bytes is named, dinput8.dll first (without it the game runs vanilla).
#[test]
fn the_installed_tree_is_read_back_and_what_differs_is_named() {
    let t = tmp("verify-tree");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let game = t.0.join("EnshroudedServer");
    put(&game, "enshrouded_server.exe", b"MZ");
    let r = install::install(&dirs, &server(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let files = server_files(&b);
    assert_eq!(files.len(), r.files.len());
    install::verify_tree(&game, &files).unwrap();
    // a config file is the player's once it is there
    std::fs::write(game.join("kiln/kiln.json"), b"{\"policy\": \"any\"}").unwrap();
    install::verify_tree(&game, &files).unwrap();
    // a changed core and a proxy that is not the bundle's: both named, the proxy first
    std::fs::write(game.join("kiln/kiln-core.dll"), b"something else").unwrap();
    std::fs::write(game.join("dinput8.dll"), build_test_dll(&["DirectInput8Create"], b"another dinput8")).unwrap();
    let e = install::verify_tree(&game, &files).unwrap_err();
    assert_eq!(e.code, ErrorCode::HashMismatch);
    assert!(e.message.starts_with("the install was undone: 2 file(s)"), "{}", e.message);
    assert!(e.message.contains("dinput8.dll (other bytes), kiln/kiln-core.dll (other bytes)"), "{}", e.message);
    assert!(e.message.contains("starts without Kiln"), "{}", e.message);
    assert_eq!(e.detail.as_ref().unwrap()["files"], serde_json::json!(["dinput8.dll", "kiln/kiln-core.dll"]));
    // a missing file
    std::fs::remove_file(game.join("dinput8.dll")).unwrap();
    let e = install::verify_tree(&game, &files).unwrap_err();
    assert!(e.message.contains("dinput8.dll (missing or unreadable)"), "{}", e.message);
    // the same bundle again puts the tree back, and the install checks it said so
    let mut said = Vec::new();
    let mut p = |_: Option<f32>, m: &str| said.push(m.to_string());
    install::install(&dirs, &server(&game), &b, &InstallOptions::default(), &mut p).unwrap();
    assert!(said.iter().any(|m| m == "checking the installed files"), "{said:?}");
    install::verify_tree(&game, &files).unwrap();
}

/// (0.2.0-dev.32.17, lane win-deploy) A launcher deploy over a server folder that runs an older Kiln: Kiln's own proxy
/// is never taken for a foreign loader (never chained, never moved to kiln/chain), whether the receipt names it (the
/// previous launcher deploy) or not (a server zip unpacked by hand over it), and the folder ends as the new bundle.
#[test]
fn a_server_upgrade_replaces_kilns_own_proxy_and_never_chains_it() {
    let t = tmp("srv-upgrade");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out-a"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b = bundle::create(&stage(&t.0, "b", false), &t.0.join("out-b"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let game = t.0.join("EnshroudedServer");
    put(&game, "enshrouded_server.exe", b"MZ");
    // the previous launcher's deploy, then this one's
    install::install(&dirs, &server(&game), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    let r = install::install(&dirs, &server(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(!r.replaced.iter().any(|x| x.path == "dinput8.dll"), "the receipt's own proxy is no foreign file: {:?}", r.replaced);
    assert!(chain::read(&game).unwrap().chain.is_empty());
    assert!(!game.join("kiln/chain").exists());
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), kiln_proxy("0.2.0-dev+b"));
    install::verify_tree(&game, &server_files(&b)).unwrap();
    // a Kiln proxy the receipt does not name (a server zip of another version unpacked by hand): replaced as Kiln's
    put(&game, "dinput8.dll", &kiln_proxy("0.2.0-dev+hand"));
    let r = install::install(&dirs, &server(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let rec = r.replaced.iter().find(|x| x.path == "dinput8.dll").expect("recorded");
    assert_eq!((rec.class, rec.action), (Some(install::ReplacedClass::Kiln), install::ReplacedAction::Replaced));
    assert!(chain::read(&game).unwrap().chain.is_empty(), "Kiln's own proxy is never chained");
    assert_eq!(std::fs::read(game.join("dinput8.dll")).unwrap(), kiln_proxy("0.2.0-dev+b"));
    install::verify_tree(&game, &server_files(&b)).unwrap();
}

#[test]
fn a_readback_failure_rolls_back_the_upgrade_and_its_receipt() {
    let t = tmp("readback-rollback");
    let dirs = DataDirs::at(t.0.join("data"));
    let a = bundle::create(&stage(&t.0, "a", false), &t.0.join("out-a"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let b = bundle::create(&stage(&t.0, "b", false), &t.0.join("out-b"), &opts(1_793_880_000, "bbbbbbb")).unwrap();
    let game = t.0.join("EnshroudedServer");
    put(&game, "enshrouded_server.exe", b"MZ");
    install::install(&dirs, &server(&game), &a, &InstallOptions::default(), &mut NoProgress).unwrap();
    let receipt = std::fs::read(game.join("kiln/.install.json")).unwrap();
    let mut tamper = |_: Option<f32>, m: &str| {
        if m == "checking the installed files" {
            std::fs::write(game.join("dinput8.dll"), b"changed after placement").unwrap();
        }
    };
    let e = install::install(&dirs, &server(&game), &b, &InstallOptions::default(), &mut tamper).unwrap_err();
    assert_eq!(e.code, ErrorCode::HashMismatch);
    assert!(e.message.contains("dinput8.dll"), "{}", e.message);
    assert_eq!(std::fs::read(game.join("kiln/.install.json")).unwrap(), receipt);
    install::verify_tree(&game, &server_files(&a)).unwrap();
}

/// Archive streams are not payload. The extractor writes a new primary stream, rather than asking Explorer to
/// extract or copying a file (which can carry ADS). Check both a tagged zip and a tagged unpacked source on NTFS.
#[cfg(windows)]
#[test]
fn motw_on_a_bundle_or_folder_source_does_not_propagate_to_deployed_files() {
    let t = tmp("motw");
    let dirs = DataDirs::at(t.0.join("data"));
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let ads = |p: &Path| { let mut s = p.as_os_str().to_os_string(); s.push(":Zone.Identifier"); PathBuf::from(s) };
    std::fs::write(ads(&b), b"[ZoneTransfer]\r\nZoneId=3\r\n").unwrap();
    let folder = t.0.join("folder-source");
    // Use Windows' built-in archive reader only on this fixture archive, never on a player archive.
    let output = std::process::Command::new("tar.exe").args(["-xf"]).arg(&b).arg("-C").arg({std::fs::create_dir(&folder).unwrap(); &folder}).output().unwrap();
    assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    for f in bundle::read(&folder).unwrap().files {
        std::fs::write(ads(&folder.join(f.path)), b"[ZoneTransfer]\r\nZoneId=3\r\n").unwrap();
    }
    for (name, source) in [("zip", &b), ("folder", &folder)] {
        let game = t.0.join(name);
        put(&game, "enshrouded_server.exe", b"MZ");
        let r = install::install(&dirs, &server(&game), source, &InstallOptions::default(), &mut NoProgress).unwrap();
        for f in &r.files {
            assert!(!ads(&game.join(&f.path)).exists(), "Zone.Identifier propagated to {}", f.path);
        }
        install::verify_tree(&game, &server_files(source)).unwrap();
    }
}

#[test]
fn play_refuses_emf_redeployed_over_kiln_until_repair() {
    use kiln_manage::launch::{self, LaunchMode, LaunchRequest};
    let t = tmp("emf-over-proxy");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let inst = client(&game);
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    let emf = build_test_dll(&["emf_loader_identity"], b"");
    put(&game, "dinput8.dll", &emf);
    for mode in [LaunchMode::Profile, LaunchMode::Once, LaunchMode::NoMods] {
        let req = LaunchRequest { mode, profile_id: None, skip_backup: true, unverified_build: None };
        let e = launch::play_with(&dirs, &inst, &req, Some(&[]), &|_| panic!("must not start EMF")).unwrap_err();
        assert_eq!(e.detail.as_ref().unwrap()["emfOverProxy"], true);
        assert!(e.message.contains("Repair Kiln"));
    }
    assert!(!game.join("kiln/play-once.ini").exists());
    install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(install::ual_over_proxy(&game).is_none());
    assert!(chain::read(&game).unwrap().chain.is_empty());
    assert!(install::read_receipt(&game).unwrap().unwrap().replaced.iter().any(|r| r.class == Some(install::ReplacedClass::Emf)));
}

#[test]
fn repair_does_not_push_other_loaders_over_the_proxy_list_size_limit() {
    let t = tmp("emf-chain-full");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    let mut ini = b"[chain]\nemf_core.dll\nother.dll\n;".to_vec();
    ini.resize(chain::MAX_BYTES, b'!');
    put(&game, "dinput8-chain.ini", &ini);
    install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(game.join("dinput8-chain.ini")).unwrap().len(), ini.len(), "leave a full list readable; the proxy still skips EMF");
}

#[cfg(unix)]
#[test]
fn repair_leaves_a_linked_shared_list_under_its_owners_control() {
    let t = tmp("linked-shared-list");
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    let bytes = b"[chain]\nother.dll\n";
    put(&t.0, "shared.ini", bytes);
    std::os::unix::fs::symlink(t.0.join("shared.ini"), game.join("dinput8-chain.ini")).unwrap();
    let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
    install::install(&DataDirs::at(t.0.join("data")), &client(&game), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
    assert!(game.join("dinput8-chain.ini").is_symlink());
    assert_eq!(std::fs::read(t.0.join("shared.ini")).unwrap(), bytes);
}

/// fix-emf-beside (0.2.0-dev.32.25): EMF's loader builds the EML mods' content itself unless `[content] mode=off` in
/// emf/emf_core.ini, and Kiln builds that content. Install (and Repair, the same install again) switches EMF's off when
/// the game has an emf/ folder, records what was there, and Uninstall puts that back.
mod emf_content {
    use super::*;
    use kiln_manage::emf_content::Prior;

    const INI: &str = "emf/emf_core.ini";

    /// A game folder with EMF's folder and, when given, its emf_core.ini; installed with Kiln.
    fn installed(t: &Tmp, tag: &str, ini: Option<&[u8]>) -> (DataDirs, PathBuf, GameInstall, PathBuf, install::InstallReceipt) {
        let dirs = DataDirs::at(t.0.join(format!("data-{tag}")));
        let game = t.0.join(tag);
        put(&game, "enshrouded.exe", b"MZ");
        put(&game, "emf/emf_core.dll", b"EMF core");
        if let Some(bytes) = ini { put(&game, INI, bytes); }
        let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        let inst = client(&game);
        let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        (dirs, game, inst, b, r)
    }

    #[test]
    fn install_creates_the_ini_and_uninstall_removes_it() {
        let t = tmp("emf-ini-create");
        let (dirs, game, inst, _, r) = installed(&t, "g", None);
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\r\nmode=off\r\n");
        assert_eq!(r.emf_content, Some(Prior::FileAbsent));
        assert_eq!(install::read_receipt(&game).unwrap().unwrap().emf_content, Some(Prior::FileAbsent));
        install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
        assert!(!game.join(INI).exists());
        assert_eq!(std::fs::read(game.join("emf/emf_core.dll")).unwrap(), b"EMF core", "EMF's own files stay");

        // no emf/ folder: nothing is created or recorded
        let bare = t.0.join("bare");
        put(&bare, "enshrouded.exe", b"MZ");
        let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        let r = install::install(&dirs, &client(&bare), &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert!(!bare.join("emf").exists());
        assert_eq!(r.emf_content, None);
    }

    #[test]
    fn install_edits_only_the_mode_value_and_uninstall_restores_each_prior_state() {
        let t = tmp("emf-ini-edit");
        // (file before, file after Install, the record)
        let cases: [(&[u8], &[u8], Prior); 4] = [
            // a value: UTF-8 BOM, a comment, other sections, a key in another case, spaces and a comment after the value
            (b"\xef\xbb\xbf; EMF settings\r\n[backup]\r\non_start=1\r\n\r\n[Content]\r\nlog_opens=0\r\n  Mode = auto ; default\r\n[chat]\nadmins=Steam_1\n",
             b"\xef\xbb\xbf; EMF settings\r\n[backup]\r\non_start=1\r\n\r\n[Content]\r\nlog_opens=0\r\n  Mode = off ; default\r\n[chat]\nadmins=Steam_1\n",
             Prior::Value { value: "auto".into(), bytes: None }),
            // an empty value (EMF reads it as auto)
            (b"[content]\r\nmode=\r\n", b"[content]\r\nmode=off\r\n", Prior::Value { value: String::new(), bytes: None }),
            // no mode in [content] (LF line endings): added right after the section line
            (b"[content]\nlog_opens=1\n[chat]\nadmins=x\n", b"[content]\nmode=off\nlog_opens=1\n[chat]\nadmins=x\n", Prior::KeyAbsent),
            // no [content] at all, last line without a line ending: the section goes at the end
            (b"[backup]\r\non_start=1", b"[backup]\r\non_start=1\r\n[content]\r\nmode=off\r\n", Prior::KeyAbsent),
        ];
        for (i, (before, after, prior)) in cases.into_iter().enumerate() {
            let (dirs, game, inst, _, r) = installed(&t, &format!("g{i}"), Some(before));
            assert_eq!(std::fs::read(game.join(INI)).unwrap(), after, "case {i}");
            assert_eq!(r.emf_content.as_ref(), Some(&prior), "case {i}");
            install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
            let back = std::fs::read(game.join(INI)).unwrap();
            if i == 3 {
                // the section Kiln added stays, empty: EMF reads no mode there, as before
                assert_eq!(back, b"[backup]\r\non_start=1\r\n[content]\r\n", "case {i}");
            } else {
                assert_eq!(back, before, "case {i}: byte for byte");
            }
        }
        // UTF-16 (EMF's own settings files are UTF-16 once a value needs it): edited in UTF-16, BOM kept
        let utf16 = |s: &str| [b"\xff\xfe".as_slice(), &s.encode_utf16().flat_map(u16::to_le_bytes).collect::<Vec<u8>>()].concat();
        let (dirs, game, inst, _, r) = installed(&t, "utf16", Some(&utf16("[content]\r\nmode=on\r\n[chat]\r\nadmins=Zoë\r\n")));
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), utf16("[content]\r\nmode=off\r\n[chat]\r\nadmins=Zoë\r\n"));
        assert_eq!(r.emf_content, Some(Prior::Value { value: "on".into(), bytes: None }));
        install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), utf16("[content]\r\nmode=on\r\n[chat]\r\nadmins=Zoë\r\n"));
    }

    #[test]
    fn repair_is_idempotent_and_keeps_the_first_record() {
        let t = tmp("emf-ini-repair");
        let (dirs, game, inst, b, r) = installed(&t, "g", Some(b"[content]\r\nmode=on\r\n"));
        assert_eq!(r.emf_content, Some(Prior::Value { value: "on".into(), bytes: None }));
        let off = b"[content]\r\nmode=off\r\n";
        // Repair: nothing to change, the record of what was there before Kiln stays
        let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), off);
        assert_eq!(r.emf_content, Some(Prior::Value { value: "on".into(), bytes: None }));
        // EMF.exe set it back to auto: Repair switches it off again and still remembers "on"
        put(&game, INI, b"[content]\r\nmode=auto\r\n");
        let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), off);
        assert_eq!(r.emf_content, Some(Prior::Value { value: "on".into(), bytes: None }));
        // the file is gone: Repair writes it again, the record stays the first one
        std::fs::remove_file(game.join(INI)).unwrap();
        let r = install::install(&dirs, &inst, &b, &InstallOptions::default(), &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\r\nmode=off\r\n");
        assert_eq!(r.emf_content, Some(Prior::Value { value: "on".into(), bytes: None }));
        install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\r\nmode=on\r\n");
    }

    #[test]
    fn failed_install_restores_the_ini_and_preserves_the_old_receipt() {
        struct FailReceipt { path: PathBuf }
        impl kiln_manage::task::Progress for FailReceipt {
            fn report(&mut self, _: Option<f32>, message: &str) {
                if message == "installed dinput8.dll" {
                    std::fs::create_dir_all(&self.path).unwrap();
                }
            }
        }
        let t = tmp("emf-content-rollback");
        let dirs = DataDirs::at(t.0.join("data"));
        let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        for (i, before) in [None, Some(b"[content]\r\nmode=auto\r\n".as_slice()), Some(b"[chat]\nname=x\n".as_slice())].into_iter().enumerate() {
            let game = t.0.join(format!("g{i}"));
            put(&game, "enshrouded.exe", b"MZ");
            put(&game, "emf/emf_core.dll", b"EMF core");
            if let Some(before) = before { put(&game, INI, before); }
            let mut fail = FailReceipt { path: game.join("kiln/.install.json") };
            let err = install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut fail).unwrap_err();
            assert!(!err.message.contains("rollback incomplete"), "{err}");
            assert_eq!(std::fs::read(game.join(INI)).ok().as_deref(), before);
        }
        // An unsuccessful Repair restores its immediate input, not the original install's mode.
        struct BreakProxy { path: PathBuf }
        impl kiln_manage::task::Progress for BreakProxy {
            fn report(&mut self, _: Option<f32>, message: &str) {
                if message == "checking the installed files" { std::fs::write(&self.path, b"broken").unwrap(); }
            }
        }
        let (dirs, game, inst, bundle, _) = installed(&t, "repair", Some(b"[content]\nmode=on\n"));
        let receipt = std::fs::read(game.join("kiln/.install.json")).unwrap();
        put(&game, INI, b"[content]\nmode=auto\n");
        let mut fail = BreakProxy { path: game.join("dinput8.dll") };
        assert!(install::install(&dirs, &inst, &bundle, &InstallOptions::default(), &mut fail).is_err());
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\nmode=auto\n");
        assert_eq!(std::fs::read(game.join("kiln/.install.json")).unwrap(), receipt);
    }

    #[test]
    fn emf_directory_links_are_refused_on_install_repair_and_uninstall() {
        let t = tmp("emf-directory-link");
        for uninstall in [false, true] {
            let (dirs, game, inst, bundle, _) = installed(&t, if uninstall { "uninstall" } else { "repair" }, None);
            let original = game.join("emf-original");
            std::fs::rename(game.join("emf"), &original).unwrap();
            let shared = t.0.join(if uninstall { "shared-uninstall" } else { "shared-repair" });
            put(&shared, "emf_core.ini", if uninstall { b"[content]\r\nmode=off\r\n" } else { b"[content]\r\nmode=on\r\n" });
            let before = std::fs::read(shared.join("emf_core.ini")).unwrap();
            #[cfg(unix)]
            std::os::unix::fs::symlink(&shared, game.join("emf")).unwrap();
            #[cfg(windows)] {
                use std::os::windows::process::CommandExt;
                let output = std::process::Command::new("cmd").args(["/D", "/V:OFF", "/C"])
                    .raw_arg(r#"mklink /J "%KILN_TEST_JUNCTION%" "%KILN_TEST_JUNCTION_TARGET%""#)
                    .env("KILN_TEST_JUNCTION", game.join("emf"))
                    .env("KILN_TEST_JUNCTION_TARGET", &shared).output().unwrap();
                assert!(output.status.success(), "{output:?}");
            }
            if uninstall {
                install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
            } else {
                install::install(&dirs, &inst, &bundle, &InstallOptions::default(), &mut NoProgress).unwrap();
            }
            assert_eq!(std::fs::read(shared.join("emf_core.ini")).unwrap(), before, "uninstall={uninstall}");
        }
    }

    #[cfg(unix)]
    #[test]
    fn failed_install_does_not_follow_a_linked_ini_rollback_temp() {
        struct FailReceipt { path: PathBuf }
        impl kiln_manage::task::Progress for FailReceipt {
            fn report(&mut self, _: Option<f32>, message: &str) {
                if message == "installed dinput8.dll" { std::fs::create_dir_all(&self.path).unwrap(); }
            }
        }
        let t = tmp("emf-rollback-temp-link");
        let game = t.0.join("game");
        put(&game, "enshrouded.exe", b"MZ");
        put(&game, "emf/emf_core.ini", b"[content]\nmode=on\n");
        let shared = t.0.join("shared.ini");
        std::fs::write(&shared, b"another tool's settings").unwrap();
        std::os::unix::fs::symlink(&shared, game.join("emf/emf_core.ini.tmp")).unwrap();
        let dirs = DataDirs::at(t.0.join("data"));
        let b = bundle::create(&stage(&t.0, "a", false), &t.0.join("out"), &opts(1_793_793_600, "aaaaaaa")).unwrap();
        let mut fail = FailReceipt { path: game.join("kiln/.install.json") };
        assert!(install::install(&dirs, &client(&game), &b, &InstallOptions::default(), &mut fail).is_err());
        assert_eq!(std::fs::read(&shared).unwrap(), b"another tool's settings");
        assert!(!game.join(INI).is_symlink());
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\nmode=on\n");
        assert!(game.join("emf/emf_core.ini.tmp").is_symlink());
    }

    #[cfg(unix)]
    #[test]
    fn ini_file_symlinks_are_never_replaced_or_restored() {
        let t = tmp("emf-file-link");
        let (dirs, game, inst, bundle, _) = installed(&t, "g", Some(b"[content]\nmode=auto\n"));
        std::fs::remove_file(game.join(INI)).unwrap();
        let shared = t.0.join("shared.ini");
        std::fs::write(&shared, b"[content]\nmode=off\n").unwrap();
        std::os::unix::fs::symlink(&shared, game.join(INI)).unwrap();
        install::install(&dirs, &inst, &bundle, &InstallOptions::default(), &mut NoProgress).unwrap();
        install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
        assert!(game.join(INI).is_symlink());
        assert_eq!(std::fs::read(&shared).unwrap(), b"[content]\nmode=off\n");
    }

    #[test]
    fn uninstall_leaves_a_mode_the_player_changed_since() {
        let t = tmp("emf-ini-changed");
        // (file before Install, the player's file after it)
        let cases: [(Option<&[u8]>, &[u8]); 4] = [
            (Some(b"[content]\r\nmode=auto\r\n"), b"[content]\r\nmode=on\r\n"),
            (None, b"[content]\r\nmode=auto\r\n"),
            (Some(b"[chat]\r\nadmins=x\r\n"), b"[chat]\r\nadmins=x\r\n[content]\r\nmode=OFF\r\n"),
            (Some(b"[content]\r\nmode=auto\r\n"), b"[content]\r\n"),
        ];
        for (i, (before, changed)) in cases.into_iter().enumerate() {
            let (dirs, game, inst, _, _) = installed(&t, &format!("g{i}"), before);
            put(&game, INI, changed);
            install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
            assert_eq!(std::fs::read(game.join(INI)).unwrap(), changed, "case {i}: the player's setting stays");
        }
        // created by Kiln, then the player added a section: only Kiln's line goes, the file and the rest stay
        let (dirs, game, inst, _, _) = installed(&t, "added", None);
        put(&game, INI, b"[content]\r\nmode=off\r\n[backup]\r\non_start=1\r\n");
        install::uninstall(&dirs, &inst, &mut NoProgress).unwrap();
        assert_eq!(std::fs::read(game.join(INI)).unwrap(), b"[content]\r\n[backup]\r\non_start=1\r\n");
    }
}
