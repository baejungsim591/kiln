//! An EMF mod switched on in the launcher also says enabled=1 in its own switch, `<profile>/config/emf/<id>.ini`
//! (owner pick A, 12-06). kiln-emf reads that file at the start and keeps a mod whose ini says enabled=0 off, and older
//! kiln-emf builds wrote enabled=0 there themselves (Beastmaster, Nexus 412): the player switched it on and it stayed off.
//! Every way the launcher switches an EMF entry on (the profile page, Add mods, Found's "Add it", mod packs) ends in
//! `profile::save`, which flips that one value in place; switching off writes nothing, and no file is made.
#![cfg(unix)]

use kiln_manage::found;
use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::quick;
use kiln_manage::task::NoProgress;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-emf-switch-on-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    write(&root.join(rel), data);
}
fn write(p: &Path, data: &[u8]) {
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

/// An EMF Lua mod shaped like Beastmaster: mod.json ships "enabled": false.
fn lua_mod(dir: &Path, id: &str) {
    put(dir, "mod.json", format!(r#"{{"id":"{id}","name":"{id}","version":"1.17.1","enabled":false,"emf":14,"main":"main.lua"}}"#).as_bytes());
    put(dir, "main.lua", b"-- x\n");
}

fn import_one(dirs: &DataDirs, src: &Path, id: &str) -> LibraryRef {
    let r = library::import(dirs, &[src.to_path_buf()], &mut NoProgress).unwrap();
    r.imported.iter().chain(&r.existing).find(|x| x.kind == ModKind::Emf && x.id == id).cloned()
        .unwrap_or_else(|| panic!("emf {id} not imported: {r:?}"))
}

fn pm(r: &LibraryRef, enabled: bool) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled }
}

fn ini(dirs: &DataDirs, pid: &str, id: &str) -> PathBuf {
    dirs.profile(pid).join("config/emf").join(format!("{id}.ini"))
}

/// What kiln-emf wrote (settings.cpp kHeader + write_section), with a player's comment, CRLF and a second section.
const SEEDED: &[u8] = b"; EMF mod settings, kept by Kiln (kiln-emf).\r\n[beastmaster]\r\nenabled = 0 \r\nwheel_key=F3\r\n; mine\r\n\r\n[other]\r\nenabled=0\r\n";
const ON: &[u8] = b"; EMF mod settings, kept by Kiln (kiln-emf).\r\n[beastmaster]\r\nenabled = 1 \r\nwheel_key=F3\r\n; mine\r\n\r\n[other]\r\nenabled=0\r\n";

/// A client game folder with Kiln in it, profile paths through Proton's Z: drive.
fn game(t: &Path) -> GameInstall {
    let game = t.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let pfx = t.join("pfx");
    std::fs::create_dir_all(pfx.join("dosdevices")).unwrap();
    std::os::unix::fs::symlink("/", pfx.join("dosdevices/z:")).unwrap();
    GameInstall {
        id: "g-emf-switch-on".into(), kind: GameKind::Client, path: game, exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix: Some(pfx), build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Z, source: "manual".into(),
    }
}

#[test]
fn the_profile_page_switching_an_emf_entry_on_writes_enabled_1_and_nothing_else() {
    let t = tmp("save");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = t.0.join("src/beastmaster");
    lua_mod(&src, "beastmaster");
    let beast = import_one(&dirs, &src, "beastmaster");
    let mut p = profile::create(&dirs, "P", None).unwrap();
    p.mods.emf = vec![pm(&beast, false)];
    let p = profile::save(&dirs, &p).unwrap();
    let file = ini(&dirs, &p.id, "beastmaster");
    write(&file, SEEDED);

    // off -> on: the one value, every other byte as it was
    let mut on = p.clone();
    on.mods.emf[0].enabled = true;
    let on = profile::save(&dirs, &on).unwrap();
    assert_eq!(String::from_utf8_lossy(&std::fs::read(&file).unwrap()), String::from_utf8_lossy(ON));

    // on -> on (a name change): a 0 the player wrote since is theirs, left as it is
    std::fs::write(&file, SEEDED).unwrap();
    let mut renamed = on.clone();
    renamed.name = "Q".into();
    let renamed = profile::save(&dirs, &renamed).unwrap();
    assert_eq!(std::fs::read(&file).unwrap(), SEEDED);

    // on -> off: nothing written (the profile's off keeps it off)
    let mut off = renamed.clone();
    off.mods.emf[0].enabled = false;
    let off = profile::save(&dirs, &off).unwrap();
    assert_eq!(std::fs::read(&file).unwrap(), SEEDED);

    // what kiln-emf would not read as off is not touched: a comment after the value, a key of another case, a second
    // section of the name (only the first is read)
    for odd in [&b"[beastmaster]\nenabled=0 ; off\n"[..], b"[beastmaster]\nEnabled=0\n", b"[beastmaster]\nwheel_key=F3\n[beastmaster]\nenabled=0\n"] {
        std::fs::write(&file, odd).unwrap();
        let mut again = profile::get(&dirs, &off.id).unwrap();
        again.mods.emf[0].enabled = false;
        let again = profile::save(&dirs, &again).unwrap();
        let mut again = again.clone();
        again.mods.emf[0].enabled = true;
        profile::save(&dirs, &again).unwrap();
        assert_eq!(std::fs::read(&file).unwrap(), odd, "{}", String::from_utf8_lossy(odd));
    }
}

#[test]
fn an_emf_entry_added_switched_on_writes_enabled_1_and_a_missing_file_stays_missing() {
    let t = tmp("added");
    let dirs = DataDirs::at(t.0.join("data"));
    let (a, b) = (t.0.join("src/beastmaster"), t.0.join("src/bounty"));
    lua_mod(&a, "beastmaster");
    lua_mod(&b, "bounty");
    let beast = import_one(&dirs, &a, "beastmaster");
    let bounty = import_one(&dirs, &b, "bounty");
    let p = profile::create(&dirs, "P", None).unwrap();
    // left from an earlier time in the profile (removed since), LF and a UTF-8 byte order mark; the last `enabled`
    // is the one kiln-emf reads
    let left = b"\xef\xbb\xbf[beastmaster]\nenabled=1\nenabled=off\nwheel_key=F3\n";
    write(&ini(&dirs, &p.id, "beastmaster"), left);
    let mut added = p.clone();
    added.mods.emf = vec![pm(&beast, true), pm(&bounty, true)];
    profile::save(&dirs, &added).unwrap();
    assert_eq!(std::fs::read(ini(&dirs, &p.id, "beastmaster")).unwrap(), b"\xef\xbb\xbf[beastmaster]\nenabled=1\nenabled=1\nwheel_key=F3\n");
    assert!(!ini(&dirs, &p.id, "bounty").exists(), "no file: kiln-emf seeds enabled=1 itself");
}

#[test]
fn add_mods_and_founds_add_it_switch_the_ini_on_too() {
    let t = tmp("paths");
    let dirs = DataDirs::at(t.0.join("data"));
    let g = game(&t.0);
    let p = profile::create(&dirs, "P", None).unwrap();
    profile::activate(&dirs, &p.id, &g).unwrap();
    // Add mods (a dropped folder) into the profile active in this game
    let src = t.0.join("src/beastmaster");
    lua_mod(&src, "beastmaster");
    write(&ini(&dirs, &p.id, "beastmaster"), SEEDED);
    let rep = quick::add_with(&dirs, &g, &[src], false, &mut NoProgress).unwrap();
    assert_eq!(rep.profile_id.as_deref(), Some(p.id.as_str()), "{rep:#?}");
    assert_eq!(std::fs::read(ini(&dirs, &p.id, "beastmaster")).unwrap(), ON);
    // Found's "Add it" on the player's own folder in emf/mods
    lua_mod(&g.path.join("emf/mods/bounty"), "bounty");
    write(&ini(&dirs, &p.id, "bounty"), b"[bounty]\nenabled=0\n");
    let r = found::add(&dirs, &g, &p.id, "emf/mods/bounty", &mut NoProgress).unwrap();
    assert!(r.added.iter().any(|a| a.kind == ModKind::Emf && a.id == "bounty"), "{r:?}");
    assert_eq!(std::fs::read(ini(&dirs, &p.id, "bounty")).unwrap(), b"[bounty]\nenabled=1\n");
}

#[test]
fn a_linked_emf_folder_or_ini_is_left_alone() {
    let t = tmp("links");
    let dirs = DataDirs::at(t.0.join("data"));
    let src = t.0.join("src/beastmaster");
    lua_mod(&src, "beastmaster");
    let beast = import_one(&dirs, &src, "beastmaster");
    let elsewhere = t.0.join("elsewhere");
    put(&elsewhere, "beastmaster.ini", SEEDED);
    for linked_dir in [true, false] {
        let mut p = profile::create(&dirs, if linked_dir { "Dir" } else { "File" }, None).unwrap();
        p.mods.emf = vec![pm(&beast, false)];
        let p = profile::save(&dirs, &p).unwrap();
        let emf = dirs.profile(&p.id).join("config/emf");
        if linked_dir {
            std::os::unix::fs::symlink(&elsewhere, &emf).unwrap();
        } else {
            std::fs::create_dir_all(&emf).unwrap();
            std::os::unix::fs::symlink(elsewhere.join("beastmaster.ini"), emf.join("beastmaster.ini")).unwrap();
        }
        let mut on = p.clone();
        on.mods.emf[0].enabled = true;
        profile::save(&dirs, &on).expect("the switch itself is saved");
        assert_eq!(std::fs::read(elsewhere.join("beastmaster.ini")).unwrap(), SEEDED, "linked_dir={linked_dir}");
        assert!(std::fs::symlink_metadata(emf.join("beastmaster.ini")).is_ok());
    }
}
