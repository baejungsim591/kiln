//! The launcher's cook of a `.kiln` package with the real cook tools (kiln_manage::cook::cook_due), as Flamebound Ledger
//! 0.9.0 needs it: the package's model is cooked from the game into the folder Kiln.Host unpacks the package into, the
//! package itself is not touched, and the next start finds it current. The made-up game and the mod come from
//! tools/modelcook/tests/fakegame.py (nothing from the real game). Skipped when python3 cannot build them or cannot run
//! the tools.
//!
//! One test in this file, on purpose: it sets KILN_OUT for the tools it starts (the made-up exe's reflection is there).
#![cfg(all(unix, feature = "cooktools", feature = "zip"))]

use kiln_manage::cook::{self, CookOptions, CookReason};
use kiln_manage::cooktools::{self, Locate};
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::paths::DataDirs;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use kiln_manage::{library, mod_package};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::Command;

fn repo() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../..").canonicalize().unwrap()
}

/// The mod as `kiln pack` makes its package: every file but assets/cooked.
fn pack(dir: &Path, package: &Path) {
    let mut z = zip::ZipWriter::new(std::fs::File::create(package).unwrap());
    let mut pending = vec![dir.to_path_buf()];
    while let Some(d) = pending.pop() {
        for e in std::fs::read_dir(&d).unwrap().flatten() {
            let rel = e.path().strip_prefix(dir).unwrap().to_string_lossy().replace('\\', "/");
            if rel == "assets/cooked" {
                continue;
            }
            if e.file_type().unwrap().is_dir() {
                pending.push(e.path());
            } else {
                z.start_file(rel, zip::write::SimpleFileOptions::default()).unwrap();
                z.write_all(&std::fs::read(e.path()).unwrap()).unwrap();
            }
        }
    }
    z.finish().unwrap();
}

#[test]
fn the_launchers_cook_makes_a_packages_files_where_its_host_reads_them() {
    let root = std::env::temp_dir().join(format!("km-cook-package-real-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).unwrap();
    let root = root.canonicalize().unwrap();
    let (game, sword) = (root.join("client"), root.join("src/fake-sword"));
    let made = Command::new("python3").arg(repo().join("tools/modelcook/tests/fakegame.py")).arg(&game)
        .args(["--side", "client", "--mod"]).arg(&sword).arg("--kiln-out").arg(root.join("out")).output();
    if !made.as_ref().is_ok_and(|o| o.status.success()) {
        eprintln!("skipped: the made-up game could not be built: {made:?}");
        std::fs::remove_dir_all(&root).unwrap();
        return;
    }
    // SAFETY: the only test of this binary, and nothing else reads the environment while it is set.
    unsafe { std::env::set_var("KILN_OUT", root.join("out")) };
    let locate = Locate::from_process(None, Some(root.join("data/cooktools")), None);
    let tools = match cooktools::locate(&locate) {
        Ok(t) => t,
        Err(e) => {
            eprintln!("skipped: the cook tools cannot run here: {}", e.message);
            std::fs::remove_dir_all(&root).unwrap();
            return;
        }
    };

    // The author's side: built (the cook writes assets/assets.json, which ships), then packed without assets/cooked.
    let _ = std::fs::remove_file(sword.join("CMakeLists.txt"));
    std::fs::write(sword.join("kiln.mod.json"),
        r#"{ "id": "fake-sword", "name": "Fake Sword", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both" }"#).unwrap();
    std::fs::write(sword.join("M.dll"), b"code").unwrap();
    let built = cook::cook_folder(&tools, &sword, &CookOptions { game: Some(game.clone()), ..CookOptions::default() }, &mut |_| {}).unwrap();
    assert!(built.ok, "the author's cook: {}", built.text);
    let shipped = root.join("fake-sword-1.0.0.kiln");
    pack(&sword, &shipped);

    // The player's side: the .kiln in the Library and in the active profile (Kiln's copy in the game: Copy mode).
    let dirs = DataDirs::at(root.join("data"));
    let r = library::import(&dirs, std::slice::from_ref(&shipped), &mut NoProgress).unwrap();
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let inst = GameInstall {
        id: "g-test".into(), kind: GameKind::Client, path: game.clone(), exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: None, build_id: Some("100".into()),
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Copy, source: "manual".into(),
    };
    let mut p = profile::create(&dirs, "p", None).unwrap();
    let x = &r.imported[0];
    p.mods.kiln = vec![ProfileMod { id: x.id.clone(), version: x.version.clone(), hash: x.hash.clone(), enabled: true }];
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    let package = game.join("kiln").join(&profile::read_game_profile(&game).unwrap().unwrap().mods.kiln[0].path);
    assert!(package.is_file() && mod_package::is_package(&package), "{}", package.display());
    let bytes = std::fs::read(&package).unwrap();

    // Play: the package is due, and cooked from this game where its host reads it
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs.iter().map(|j| (j.id.as_str(), j.reason)).collect::<Vec<_>>(), [("fake-sword", Some(CookReason::NotCooked))]);
    let folder = jobs[0].folder.clone();
    assert_eq!(folder, game.join("kiln/data/fake-sword/.kiln-content").join(mod_package::content(&package).unwrap().sha256));
    let mut lines = Vec::new();
    let run = cook::cook_due(&dirs, &inst, None, &locate, &mut |_, _, job, line| lines.push(format!("{}: {}", job.id, line.unwrap_or("start"))), &|| false).unwrap();
    assert_eq!(run.mods.iter().map(|m| (m.id.as_str(), m.ok)).collect::<Vec<_>>(), [("fake-sword", true)], "{lines:#?}");
    assert!(lines.iter().any(|l| l.starts_with("fake-sword: kiln: cooking ")), "the tools ran: {lines:#?}");
    assert!(folder.join("assets/cooked/cook-report.json").is_file() && folder.join("assets/cooked/a.bin").is_file(), "{lines:#?}");
    let (listed, intact) = cook::check_receipts(&game, &folder);
    assert!(listed >= 3 && intact, "{listed} {intact}");
    assert!(mod_package::content(&package).unwrap().complete(&folder), "Kiln.Host keeps the folder with what the cook made");
    assert_eq!(std::fs::read(&package).unwrap(), bytes, "the package is only read");
    assert_eq!(kiln_manage::hash::mod_identity(&folder).unwrap(), jobs[0].identity, "the same mod as the package");

    // the next Play: current, no tool starts
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, None);
    let run = cook::cook_due(&dirs, &inst, None, &locate, &mut |_, _, _, _| panic!("nothing is cooked"), &|| false).unwrap();
    assert!(run.mods.is_empty());
    std::fs::remove_dir_all(&root).unwrap();
}
