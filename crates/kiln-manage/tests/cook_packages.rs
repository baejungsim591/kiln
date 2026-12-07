//! The launcher's cook of `.kiln` packages (kiln_manage::cook): a package's cooked files are made where the game reads
//! them, the folder Kiln.Host unpacks the package into (`<data>/<id>/.kiln-content/<sha256>`), never in the package.
//! The cook itself is a stand-in here (it writes what the tools would: a cooked file and its receipt); cook_real.rs runs
//! the real tools on a folder mod.
#![cfg(all(feature = "zip", feature = "cooktools"))]

use kiln_manage::cook::{self, CookReason};
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::mod_package;
use sha2::Digest;
use std::io::Write;
use std::path::{Path, PathBuf};

struct Scratch(PathBuf);
impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = kiln_manage::util::make_tree_writable(&self.0);
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn zip(path: &Path, entries: &[(&str, &[u8])]) {
    std::fs::create_dir_all(path.parent().unwrap()).unwrap();
    let mut z = zip::ZipWriter::new(std::fs::File::create(path).unwrap());
    for (name, data) in entries {
        z.start_file(*name, zip::write::SimpleFileOptions::default()).unwrap();
        z.write_all(data).unwrap();
    }
    z.finish().unwrap();
}

fn manifest(id: &str, version: &str, boot: bool) -> String {
    format!(r#"{{"id":"{id}","name":"{id} name","version":"{version}","apiVersion":"0.2","entryAssembly":"Mod.dll","boot":{boot}}}"#)
}

/// A mod with a model recipe, as Flamebound Ledger 0.9.0 ships: no assets/cooked.
fn ledger(path: &Path, version: &str) {
    zip(path, &[("kiln.mod.json", manifest("ledger", version, true).as_bytes()), ("Mod.dll", version.as_bytes()),
        ("assets/", b""), ("assets/cook.json", br#"{ "format": 1, "tool": "modelcook", "out": "cooked", "steps": [] }"#),
        ("assets/assets.json", br#"{ "format": 1, "entries": [ { "kind": "blob", "file": "cooked/ledger.blob" } ] }"#),
        ("assets/models/ledger.glb", b"glTF"), ("blocks/ledger.materials.json", b"{}")]);
}

fn install(game: &Path, kind: GameKind, exe: &str) -> GameInstall {
    std::fs::create_dir_all(game.join("kiln/state")).unwrap();
    GameInstall { id: format!("g-{exe}"), kind, path: game.to_path_buf(), exe: exe.into(), app_id: kiln_manage::CLIENT_APP_ID, library: None,
        platform: Platform::Proton, prefix: None, build_id: Some("100".into()), exe_sha256: None, steam_flavor: None,
        path_mode: PathMode::Copy, source: "manual".into() }
}

/// What the cook tools write: a file into the folder's assets/cooked, and its receipt in the game.
fn cook_stand_in(game: &Path, folder: &Path, bytes: &[u8]) {
    std::fs::create_dir_all(folder.join("assets/cooked")).unwrap();
    std::fs::write(folder.join("assets/cooked/ledger.blob"), bytes).unwrap();
    let receipts = cook::receipts_dir(game);
    std::fs::create_dir_all(&receipts).unwrap();
    let doc = serde_json::json!({ "format": 1, "tool": "modelcook", "mod": folder, "recipe": "assets/cook.json",
        "files": { "cooked/ledger.blob": kiln_manage::hash::hex(&sha2::Sha256::digest(bytes)) } });
    std::fs::write(receipts.join("ledger.json"), doc.to_string()).unwrap();
}

#[test]
fn a_package_is_cooked_in_the_folder_its_host_unpacks_it_into() {
    let s = Scratch(std::env::temp_dir().join(format!("km-cook-packages-{}", std::process::id())));
    let _ = std::fs::remove_dir_all(&s.0);
    let g = s.0.join("game");
    let inst = install(&g, GameKind::Client, "enshrouded.exe");
    let kiln = |id: &str| g.join(format!("kiln/profiles/p/kiln/{id}.kiln"));
    ledger(&kiln("ledger"), "0.9.0");
    // nothing to cook in it; a package with a recipe that is switched off
    zip(&kiln("plain"), &[("kiln.mod.json", manifest("plain", "1.0.0", false).as_bytes()), ("Mod.dll", b"x")]);
    ledger(&kiln("off"), "1.0.0");
    let entry = |id: &str, on: bool| serde_json::json!({ "id": id, "path": format!("profiles/p/kiln/{id}.kiln"), "enabled": on });
    std::fs::write(g.join("kiln/profile.json"), serde_json::json!({ "format": 1, "id": "p", "generation": 1,
        "mods": { "kiln": [entry("ledger", true), entry("plain", true), entry("off", false)] } }).to_string()).unwrap();
    let package = kiln("ledger");
    let shipped = std::fs::read(&package).unwrap();

    // Play's plan: the package is due, in the folder Kiln.Host unpacks it into; planning writes nothing
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs.iter().map(|j| (j.id.as_str(), j.reason)).collect::<Vec<_>>(), [("ledger", Some(CookReason::NotCooked))]);
    let c = mod_package::content(&package).unwrap();
    let folder = g.join("kiln/data/ledger/.kiln-content").join(&c.sha256);
    assert_eq!((&jobs[0].folder, jobs[0].package.as_deref()), (&folder, Some(package.as_path())));
    assert_eq!(c.sha256, kiln_manage::hash::sha256_file(&package).unwrap().0);
    assert_eq!(jobs[0].identity, mod_package::logical_hash(&package).unwrap());
    assert_eq!(jobs[0].name, "ledger name");
    assert!(!folder.exists());
    // an OnBoot package is one that asks for the boot game data
    assert_eq!(kiln_manage::boot_snapshot::boot_mods(&inst), ["ledger"]);

    // Play's cook: unpacked first (as the host does), cooked there; the package itself is not touched
    let mut cook_ran = |job: &cook::CookJob, _: &mut dyn FnMut(&str)| {
        assert!(job.folder.join("kiln.mod.json").is_file() && job.folder.join("assets/cook.json").is_file(), "unpacked before the tools run");
        cook_stand_in(&g, &job.folder, b"cooked on this PC");
        (true, String::new())
    };
    let run = cook::cook_mods(&inst, &jobs, Ok(()), &mut cook_ran, &mut |_, _, _, _| {}, &|| false).unwrap();
    assert_eq!(run.mods.iter().map(|m| (m.id.as_str(), m.ok)).collect::<Vec<_>>(), [("ledger", true)], "{:?}", run.mods);
    assert_eq!(std::fs::read(&package).unwrap(), shipped);
    assert!(std::fs::metadata(folder.join("Mod.dll")).unwrap().permissions().readonly(), "read-only, as the host unpacks it");
    assert_eq!(std::fs::read(folder.join("assets/cooked/ledger.blob")).unwrap(), b"cooked on this PC");
    assert!(c.complete(&folder), "the host keeps this folder, with what the cook made in it");
    let state = cook::read_state(&g);
    assert!(state.mods["ledger"].ok && state.mods["ledger"].files && state.mods["ledger"].identity == c.identity);

    // the next Play: current, no tool runs
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, None);
    // its cooked file changed: due again
    std::fs::write(folder.join("assets/cooked/ledger.blob"), b"from elsewhere").unwrap();
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::FilesGone));
    cook_stand_in(&g, &folder, b"cooked on this PC");
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, None);
    // a file of the package changed in its folder: the host unpacks it again at the start (the cooked files go), so due
    kiln_manage::util::make_writable(&folder.join("Mod.dll")).unwrap();
    std::fs::write(folder.join("Mod.dll"), b"swapped").unwrap();
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs[0].reason, Some(CookReason::FilesGone));
    cook::cook_mods(&inst, &jobs, Ok(()), &mut cook_ran, &mut |_, _, _, _| {}, &|| false).unwrap();
    assert_eq!(std::fs::read(folder.join("Mod.dll")).unwrap(), b"0.9.0", "unpacked again before the cook");
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, None);

    // updated (another package in the profile's place): due, in the folder of its own bytes
    ledger(&package, "0.9.1");
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs[0].reason, Some(CookReason::ModChanged));
    let next = g.join("kiln/data/ledger/.kiln-content").join(mod_package::content(&package).unwrap().sha256);
    assert_eq!(jobs[0].folder, next);
    assert_ne!(next, folder);

    // a cook that writes into the package's own files (a manifest its author did not ship as a cook writes it) fails:
    // the host would unpack the package again at the start; the folder is unpacked again now
    let run = cook::cook_mods(&inst, &jobs, Ok(()), &mut |job, _| {
        let manifest = job.folder.join("assets/assets.json");
        std::fs::write(job.folder.join("assets/.tmp"), b"{ \"rewritten\": true }").unwrap();
        std::fs::rename(job.folder.join("assets/.tmp"), &manifest).unwrap();
        cook_stand_in(&g, &job.folder, b"cooked on this PC");
        (true, String::new())
    }, &mut |_, _, _, _| {}, &|| false).unwrap();
    assert!(!run.mods[0].ok && run.mods[0].error.as_deref().is_some_and(|e| e.contains("unpacked again")), "{:?}", run.mods);
    assert!(mod_package::content(&package).unwrap().complete(&next));
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::LastFailed));
}

/// A dedicated server's `kiln/mods/<id>.kiln` (a standalone server's sync): `kiln cook <package> --game <server>` cooks it in
/// the folder the server's Kiln.Host unpacks it into, `<server>/kiln/data/<id>/.kiln-content/<sha256>`.
#[test]
fn a_servers_package_is_unpacked_for_its_cook_in_the_servers_data_folder() {
    let s = Scratch(std::env::temp_dir().join(format!("km-cook-packages-server-{}", std::process::id())));
    let _ = std::fs::remove_dir_all(&s.0);
    let server = s.0.join("server");
    let inst = install(&server, GameKind::Server, "enshrouded_server.exe");
    let package = server.join("kiln/mods/ledger.kiln");
    ledger(&package, "0.9.0");
    let folder = cook::package_folder(&inst, &package).unwrap();
    assert_eq!(folder, server.join("kiln/data/ledger/.kiln-content").join(mod_package::content(&package).unwrap().sha256));
    assert!(folder.join("assets/cook.json").is_file() && folder.join("blocks/ledger.materials.json").is_file());
    // what a cook made there stays when it is asked again (a second kiln cook)
    cook_stand_in(&server, &folder, b"cooked on the server");
    assert_eq!(cook::package_folder(&inst, &package).unwrap(), folder);
    assert_eq!(std::fs::read(folder.join("assets/cooked/ledger.blob")).unwrap(), b"cooked on the server");
    assert_eq!(cook::package_changed(&package, &folder), None);
    // the package's folder holds something else (left by hand outside assets/cooked): unpacked again, the rest goes
    std::fs::write(folder.join("extra.txt"), b"x").unwrap();
    assert!(!mod_package::content(&package).unwrap().complete(&folder));
    cook::package_folder(&inst, &package).unwrap();
    assert!(!folder.join("extra.txt").exists() && !folder.join("assets/cooked").exists());
    // a recipe of another folder (an Impact program) in a package without an assets folder: the cook makes both
    let impact = server.join("kiln/mods/impact.kiln");
    zip(&impact, &[("kiln.mod.json", manifest("impact", "1.0.0", false).as_bytes()), ("impact/cook.json", b"{}")]);
    let made = cook::package_folder(&inst, &impact).unwrap();
    std::fs::create_dir_all(made.join("assets/cooked")).unwrap();
    std::fs::write(made.join("assets/cooked/program.bin"), b"x").unwrap();
    assert!(mod_package::content(&impact).unwrap().complete(&made));
}

/// Play asks of every enabled package whether it has something to cook; a package with nothing to cook is told from the names
/// in its central directory, never read, hashed or checked (a 32.25 review leftover). The rule is `Content::cookable`'s.
#[test]
fn a_package_with_nothing_to_cook_is_told_from_its_names_alone() {
    let s = Scratch(std::env::temp_dir().join(format!("km-cook-packages-names-{}", std::process::id())));
    let _ = std::fs::remove_dir_all(&s.0);
    let m = manifest("p", "1.0.0", false);
    let make = |name: &str, entries: &[(&str, &[u8])]| {
        let mut all: Vec<(&str, &[u8])> = vec![("kiln.mod.json", m.as_bytes()), ("Mod.dll", b"x")];
        all.extend_from_slice(entries);
        let path = s.0.join(name);
        zip(&path, &all);
        path
    };
    // names that are no cook input: not under a folder, deeper than one folder, blocks that are no .json, a folder entry
    let plain = make("plain.kiln", &[("cook.json", b"{}"), ("assets/sub/cook.json", b"{}"), ("blocks/deep/x.json", b"{}"),
        ("blocks/readme.txt", b"x"), ("assets/models/a.glb", b"glTF"), ("assets/cook.json.bak", b"x")]);
    let recipe = make("recipe.kiln", &[("assets/cook.json", b"{}")]);
    let blocks = make("blocks.kiln", &[("blocks/a.json", b"{}")]);
    for (package, cook) in [(&plain, false), (&recipe, true), (&blocks, true)] {
        assert_eq!(mod_package::may_cook(package), cook, "{}", package.display());
        assert_eq!(mod_package::content(package).unwrap().cookable(), cook, "the same rule as content: {}", package.display());
    }

    // not read, hashed or checked: a package whose data is damaged still says "nothing to cook" from its names (the full
    // read of it fails, which is what Play no longer pays for), and one that cannot be read at all is left to that read
    let damaged = s.0.join("damaged.kiln");
    {
        let mut z = zip::ZipWriter::new(std::fs::File::create(&damaged).unwrap());
        let stored = zip::write::SimpleFileOptions::default().compression_method(zip::CompressionMethod::Stored);
        z.start_file("kiln.mod.json", stored).unwrap();
        z.write_all(manifest("damaged", "1.0.0", false).as_bytes()).unwrap();
        z.start_file("Mod.dll", stored).unwrap();
        z.write_all(b"MARKER-MARKER-MARKER").unwrap();
        z.finish().unwrap();
    }
    let mut bytes = std::fs::read(&damaged).unwrap();
    let at = bytes.windows(20).position(|w| w == b"MARKER-MARKER-MARKER").unwrap();
    bytes[at + 19] = b'X';
    std::fs::write(&damaged, &bytes).unwrap();
    assert!(mod_package::content(&damaged).is_err(), "the full read sees the damage");
    assert!(!mod_package::may_cook(&damaged));
    let junk = s.0.join("junk.kiln");
    std::fs::write(&junk, b"not a zip").unwrap();
    assert!(mod_package::may_cook(&junk), "unreadable: the full read decides");
    assert!(mod_package::may_cook(&s.0.join("missing.kiln")));
}
