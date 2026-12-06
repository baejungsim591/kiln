//! The mod library (detection, content-addressed import) and profiles (create/save/resolve/activate, Z and copy
//! mode, chain.ini [profile], native.json state, play-once profiles) on temp folders.

use kiln_manage::game::{GameInstall, GameKind, PathMode, Platform};
use kiln_manage::library::{self, DetectKind, LibraryRef};
use kiln_manage::manifest::{ModKind, RunSide};
use kiln_manage::paths::DataDirs;
use kiln_manage::pe::build_test_dll;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::task::NoProgress;
use kiln_manage::{ErrorCode, chain, config, hash};
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-profiles-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

fn kiln_mod(root: &Path, id: &str, version: &str, extra: &str) -> PathBuf {
    let d = root.join(format!("src/{id}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both"{extra} }}"#).as_bytes());
    put(&d, "M.dll", id.as_bytes());
    put(&d, ".kiln-source.json", b"{}"); // dot entries are not part of a mod
    d
}

fn native_mod(root: &Path, id: &str, phase: &str, after: &str) -> PathBuf {
    let d = root.join(format!("src/{id}"));
    let init = if phase == "dllmain" { "null" } else { "\"kiln_native_init\"" };
    put(&d, "native.json", format!(r#"{{ "format": 1, "id": "{id}", "version": "1.0.0", "dlls": ["{id}.dll"], "phase": "{phase}", "init": {init}, "after": [{after}] }}"#).as_bytes());
    put(&d, &format!("{id}.dll"), &build_test_dll(&["kiln_native_init"], id.as_bytes()));
    d
}

fn install_at(game: &Path, prefix: Option<PathBuf>) -> GameInstall {
    GameInstall {
        id: "g-test".into(), kind: GameKind::Client, path: game.to_path_buf(), exe: "enshrouded.exe".into(),
        app_id: kiln_manage::CLIENT_APP_ID, library: None, platform: Platform::Proton, prefix, build_id: None,
        exe_sha256: None, steam_flavor: None, path_mode: PathMode::Copy, source: "manual".into(),
    }
}

fn refs(r: &library::ImportReport, kind: ModKind, id: &str) -> LibraryRef {
    r.imported.iter().chain(&r.existing).find(|x| x.kind == kind && x.id == id).cloned().unwrap_or_else(|| panic!("{id} not imported: {r:?}"))
}

fn pm(r: &LibraryRef, enabled: bool) -> ProfileMod {
    ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled }
}

#[test]
fn detection_by_manifest_and_exports() {
    let t = tmp("detect");
    let k = kiln_mod(&t.0, "new-items", "1.0.0", "");
    assert_eq!(library::detect(&k).unwrap().kind, DetectKind::Kiln);
    let n = native_mod(&t.0, "fps-unlock", "dllmain", "");
    assert_eq!(library::detect(&n).unwrap().kind, DetectKind::Native);
    let e = t.0.join("src/beast");
    put(&e, "mod.json", br#"{ "id": "beastmaster", "name": "Beastmaster", "version": "0.3.3", "emf": 21 }"#);
    put(&e, "beastmaster.dll", &build_test_dll(&["emf_mod_load"], b""));
    let d = library::detect(&e).unwrap();
    assert_eq!((d.kind, d.id.as_deref()), (DetectKind::Emf, Some("beastmaster")));
    // mod.json without a numeric "emf" is not an EMF mod
    put(&t.0, "src/notemf/mod.json", br#"{ "id": "x", "emf": "21" }"#);
    put(&t.0, "src/notemf/x.dll", b"");
    assert_eq!(library::detect(&t.0.join("src/notemf")).unwrap().kind, DetectKind::Unknown);
    put(&t.0, "src/pack/kiln-modpack.json", b"{}");
    assert_eq!(library::detect(&t.0.join("src/pack")).unwrap().kind, DetectKind::Modpack);
    let dll = |name: &str, exports: &[&str], extra: &[u8]| {
        let p = t.0.join("dlls").join(name);
        put(&t.0, &format!("dlls/{name}"), &build_test_dll(exports, extra));
        library::detect(&p).unwrap()
    };
    assert_eq!(dll("plug.dll", &["kiln_plugin_main"], b"").kind, DetectKind::Plugin);
    assert_eq!(dll("emfmod.dll", &["emf_mod_load"], b"").kind, DetectKind::Emf);
    let proxy = dll("reshade.dll", &["DirectInput8Create"], b"");
    assert_eq!(proxy.kind, DetectKind::BareDll);
    assert!(proxy.reason.contains("dllmain"), "{}", proxy.reason);
    assert_eq!(dll("kilnproxy.dll", &["DirectInput8Create", "KilnProxyInfo"], b"KilnProxy/2 0.2.0").kind, DetectKind::Unknown);
    let plain = dll("Fancy Thing.dll", &["Whatever"], b"");
    assert_eq!((plain.kind, plain.id.as_deref()), (DetectKind::BareDll, Some("fancy-thing")));
    put(&t.0, "dlls/readme.txt", b"hi");
    assert_eq!(library::detect(&t.0.join("dlls/readme.txt")).unwrap().kind, DetectKind::Unknown);
}

#[test]
fn import_is_content_addressed_and_immutable() {
    let t = tmp("import");
    let dirs = DataDirs::at(t.0.join("data"));
    let k = kiln_mod(&t.0, "new-items", "1.0.0", "");
    let r = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    let nr = refs(&r, ModKind::Kiln, "new-items");
    assert_eq!(nr.hash, hash::dirhash(&k).unwrap(), "the library hash is the source folder's kdh1 (dot entries skipped)");
    let folder = library::path_of(&dirs, &nr).unwrap();
    // a Kiln mod is known by its identity: the same mod with what a cook left in assets/cooked is the same entry
    put(&k, "assets/cooked/model.bin", b"made from this machine's game");
    put(&k, "assets/cooked/cook-report.json", b"{}");
    assert_ne!(hash::dirhash(&k).unwrap(), nr.hash);
    assert_eq!(hash::mod_identity(&k).unwrap(), nr.hash);
    let cooked = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    assert_eq!((cooked.imported.len(), cooked.existing.len()), (0, 1), "{cooked:?}");
    assert_eq!(refs(&cooked, ModKind::Kiln, "new-items"), nr);
    std::fs::remove_dir_all(k.join("assets")).unwrap();
    assert!(folder.ends_with(format!("library/kiln/new-items/1.0.0+{}", &nr.hash[5..13])));
    assert!(!folder.join(".kiln-source.json").exists());
    assert!(folder.with_extension("").with_file_name(format!("1.0.0+{}.json", &nr.hash[5..13])).exists());
    // the same again: existing; changed content: a second version folder
    let again = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    assert_eq!((again.imported.len(), again.existing.len()), (0, 1));
    std::fs::write(k.join("M.dll"), b"changed").unwrap();
    let r2 = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    assert_eq!(r2.imported.len(), 1);
    let l = library::list(&dirs, Some(ModKind::Kiln)).unwrap();
    assert_eq!(l[0].versions.len(), 2);
    assert!(l[0].versions[0].manifest.is_some());
    // bare DLLs become mod folders with a generated manifest
    put(&t.0, "dlls/fps.dll", &build_test_dll(&["DirectInput8Create"], b"fps"));
    put(&t.0, "dlls/plain.dll", &build_test_dll(&["DoThing"], b""));
    put(&t.0, "dlls/plug.dll", &build_test_dll(&["kiln_plugin_main"], b""));
    let r3 = library::import(&dirs, &[t.0.join("dlls/fps.dll"), t.0.join("dlls/plain.dll"), t.0.join("dlls/plug.dll")], &mut NoProgress).unwrap();
    assert_eq!(r3.imported.len(), 3, "{r3:?}");
    let fps = refs(&r3, ModKind::Native, "fps");
    let n = kiln_manage::manifest::read_native(&library::path_of(&dirs, &fps).unwrap()).unwrap();
    assert_eq!((n.phase, n.dlls.as_slice()), (kiln_manage::manifest::NativePhase::Dllmain, &["fps.dll".to_string()][..]));
    let plain = refs(&r3, ModKind::Native, "plain");
    assert_eq!(kiln_manage::manifest::read_native(&library::path_of(&dirs, &plain).unwrap()).unwrap().phase, kiln_manage::manifest::NativePhase::Early);
    let plug = refs(&r3, ModKind::Plugin, "plug");
    assert_eq!(plug.hash, hash::sha256_file(&t.0.join("dlls/plug.dll")).unwrap().0);
    assert!(library::path_of(&dirs, &plug).unwrap().ends_with("plug.dll"));
    // removal refuses while a profile lists the entry
    let mut p = profile::create(&dirs, "Uses it", None).unwrap();
    p.mods.kiln.push(pm(&nr, true));
    profile::save(&dirs, &p).unwrap();
    assert_eq!(library::remove(&dirs, &nr, false).unwrap_err().code, ErrorCode::Conflict);
    library::remove(&dirs, &nr, true).unwrap();
    assert!(!folder.exists());
}

#[cfg(feature = "zip")]
#[test]
fn zips_with_several_mods_import_each() {
    use std::io::Write;
    let t = tmp("zip");
    let dirs = DataDirs::at(t.0.join("data"));
    let z = t.0.join("pack.zip");
    let mut w = zip::ZipWriter::new(std::fs::File::create(&z).unwrap());
    let o = zip::write::SimpleFileOptions::default();
    for (name, data) in [
        ("Mods/a/kiln.mod.json", br#"{"id":"a","version":"1.0.0","apiVersion":"0.2","entryAssembly":"A.dll"}"#.to_vec()),
        ("Mods/a/A.dll", b"a".to_vec()),
        ("Mods/b/native.json", br#"{"id":"b","version":"2.0.0","dlls":["b.dll"]}"#.to_vec()),
        ("Mods/b/b.dll", build_test_dll(&["x"], b"")),
    ] {
        w.start_file(name, o).unwrap();
        w.write_all(&data).unwrap();
    }
    w.finish().unwrap();
    let d = library::detect(&z).unwrap();
    assert_eq!(d.items.len(), 2, "{d:#?}");
    let r = library::import(&dirs, &[z], &mut NoProgress).unwrap();
    assert_eq!(r.imported.len(), 2, "{r:?}");
    assert_eq!(library::list(&dirs, None).unwrap().len(), 2);
}

#[test]
fn profiles_save_with_generations_and_resolve() {
    let t = tmp("resolve");
    let dirs = DataDirs::at(t.0.join("data"));
    let lib = kiln_mod(&t.0, "lib", "1.2.0", "");
    let app = kiln_mod(&t.0, "app", "1.0.0", r#", "dependencies": { "lib": "^1.0" }"#);
    let off = kiln_mod(&t.0, "off", "1.0.0", "");
    let na = native_mod(&t.0, "na", "early", r#""nb""#);
    let nb = native_mod(&t.0, "nb", "boot", "");
    let r = library::import(&dirs, &[lib, app, off, na, nb], &mut NoProgress).unwrap();
    let p = profile::create(&dirs, "Server: Ember Isles", None).unwrap();
    assert_eq!(p.id, "server-ember-isles");
    assert_eq!(profile::create(&dirs, "Server: Ember Isles", None).unwrap().id, "server-ember-isles-2");
    let mut p2 = p.clone();
    p2.mods.kiln = vec![pm(&refs(&r, ModKind::Kiln, "app"), true), pm(&refs(&r, ModKind::Kiln, "lib"), true), pm(&refs(&r, ModKind::Kiln, "off"), false)];
    p2.mods.native = vec![pm(&refs(&r, ModKind::Native, "na"), true), pm(&refs(&r, ModKind::Native, "nb"), true)];
    let saved = profile::save(&dirs, &p2).unwrap();
    assert_eq!(saved.generation, 2);
    assert_eq!(profile::save(&dirs, &p2).unwrap_err().code, ErrorCode::Conflict, "a stale generation");
    let pre = profile::resolve_preview(&dirs, &saved, RunSide::Client).unwrap();
    assert_eq!(pre.kiln.order, ["lib", "app"]);
    assert!(pre.kiln.rejected.iter().any(|x| x.id == "off" && x.state == kiln_manage::resolver::ModState::Disabled));
    assert_eq!(pre.native.iter().map(|n| n.id.as_str()).collect::<Vec<_>>(), ["nb", "na"], "after = load after");
    assert!(pre.warnings.is_empty(), "{:?}", pre.warnings);
    assert_ne!(profile::fingerprint(&saved), profile::fingerprint(&p));
    assert_eq!(profile::list(&dirs).unwrap().len(), 2);
    profile::delete(&dirs, "server-ember-isles-2").unwrap();
    assert_eq!(profile::list(&dirs).unwrap().len(), 1);
}

/// A Kiln mod with `side` set ("server" on a client: Loot Leveler, Enemy Leveler).
fn kiln_mod_on(root: &Path, id: &str, side: &str, extra: &str) -> PathBuf {
    let d = root.join(format!("src/{id}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "{side}"{extra} }}"#).as_bytes());
    put(&d, "M.dll", id.as_bytes());
    d
}

/// Player report (Nexus, 2026-11-11): the launcher said Loot Leveler and Enemy Leveler (`side: "server"`) are "not
/// loaded on a client", so the player took them for server-only. On a client they start with the player's own world
/// (single-player or hosting; Kiln.Host ModManager.StartHosting), and the mods that need them come with them.
#[test]
fn server_mods_on_a_client_profile_start_with_the_players_world() {
    let t = tmp("hosted");
    let dirs = DataDirs::at(t.0.join("data"));
    let r = library::import(&dirs, &[
        kiln_mod_on(&t.0, "loot-leveler", "server", ""),
        kiln_mod_on(&t.0, "hud", "client", ""),
        kiln_mod_on(&t.0, "loot-hud", "client", r#", "dependencies": { "loot-leveler": "^1" }"#),
        kiln_mod_on(&t.0, "broken", "server", r#", "dependencies": { "nope": "^1" }"#),
    ], &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Single player", None).unwrap();
    p.mods.kiln = ["loot-leveler", "hud", "loot-hud", "broken"].iter().map(|id| pm(&refs(&r, ModKind::Kiln, id), true)).collect();
    let p = profile::save(&dirs, &p).unwrap();
    let pre = profile::resolve_preview(&dirs, &p, RunSide::Client).unwrap();
    let why = |id: &str| pre.kiln.rejected.iter().find(|x| x.id == id).map(|x| (x.state, x.reason.clone()));
    for x in &pre.kiln.rejected {
        assert!(!x.reason.contains("not loaded on a client"), "{}: {}", x.id, x.reason);
    }
    use kiln_manage::resolver::ModState::{Failed, Skipped};
    assert_eq!(pre.kiln.order, ["hud"], "the menu loads the client mod");
    assert_eq!(why("loot-leveler"), Some((Skipped, profile::WITH_WORLD.to_string())));
    assert_eq!(why("loot-hud"), Some((Skipped, profile::WITH_WORLD.to_string())), "needs loot-leveler: starts with it");
    assert_eq!(why("broken"), Some((Failed, "Will not start with your world: missing dependency nope ^1".to_string())));
    assert_eq!(pre.with_world, ["loot-leveler", "loot-hud"], "in the order they load with the world");

    // kiln.json "mods": {"hosted": false}: they stay off on this client, and say why
    let game = t.0.join("game");
    assert!(profile::hosted_server_mods(&game), "no kiln.json: on");
    put(&game, "kiln/kiln.json", br#"{ "policy": "any", "mods": { /* by hand */ "hosted": false, }, }"#);
    assert!(!profile::hosted_server_mods(&game));
    let off = profile::resolve_preview_for(&dirs, &p, RunSide::Client, profile::hosted_server_mods(&game)).unwrap();
    assert!(off.with_world.is_empty());
    let off_why = |id: &str| off.kiln.rejected.iter().find(|x| x.id == id).map(|x| (x.state, x.reason.clone()));
    assert_eq!(off_why("loot-leveler"), Some((Skipped, profile::HOSTED_OFF.to_string())));
    assert_eq!(off_why("broken"), Some((Skipped, profile::HOSTED_OFF.to_string())));
    for (text, on) in [(r#"{"mods":{"hosted":true}}"#, true), (r#"{"mods":{"hosted":"no"}}"#, true), (r#"{"mods":false}"#, true), ("{ not json", true)] {
        put(&game, "kiln/kiln.json", text.as_bytes());
        assert_eq!(profile::hosted_server_mods(&game), on, "{text}");
    }

    // a server loads them like any other mod; nothing starts "with the world" there
    let server = profile::resolve_preview(&dirs, &p, RunSide::Server).unwrap();
    assert_eq!(server.kiln.order, ["loot-leveler"]);
    assert!(server.with_world.is_empty());
    assert!(server.kiln.rejected.iter().any(|x| x.id == "hud" && x.state == Skipped && x.reason == "side 'client': not loaded on a server"));
}

#[cfg(unix)]
#[test]
fn activation_writes_profile_json_chain_and_native_state() {
    let t = tmp("activate");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    put(&game, "kiln/chain.ini", b"[chain]\r\nchain\\emf-dinput8.dll\r\n");
    let pfx = t.0.join("pfx");
    std::fs::create_dir_all(pfx.join("dosdevices")).unwrap();
    std::os::unix::fs::symlink("/", pfx.join("dosdevices/z:")).unwrap();
    let r = library::import(&dirs, &[kiln_mod(&t.0, "new-items", "1.0.0", ""), native_mod(&t.0, "fps", "dllmain", ""),
        native_mod(&t.0, "creative", "early", "")], &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Ember run", None).unwrap();
    p.mods.kiln = vec![pm(&refs(&r, ModKind::Kiln, "new-items"), true)];
    p.mods.native = vec![pm(&refs(&r, ModKind::Native, "fps"), true), pm(&refs(&r, ModKind::Native, "creative"), false)];
    let p = profile::save(&dirs, &p).unwrap();
    // Z mode
    let inst = install_at(&game, Some(pfx.clone()));
    let a = profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!((a.path_mode, a.generation, a.copied), (PathMode::Z, 1, 0));
    let f = profile::read_game_profile(&game).unwrap().unwrap();
    let lib_path = library::path_of(&dirs, &refs(&r, ModKind::Kiln, "new-items")).unwrap();
    assert_eq!(f.mods.kiln[0].path, kiln_manage::winpath::unix_to_z(&lib_path).unwrap());
    assert!(f.mods.kiln[0].path.starts_with("Z:\\"));
    assert_eq!(f.config_dir.as_deref().unwrap(), kiln_manage::winpath::unix_to_z(&dirs.profile(&p.id).join("config")).unwrap());
    assert_eq!(f.fingerprint.as_deref(), Some(profile::fingerprint(&p).as_str()));
    assert!(!f.mods.native[1].enabled);
    let c = chain::read(&game).unwrap();
    assert_eq!(c.chain[0].path, "chain\\emf-dinput8.dll", "[chain] kept");
    assert_eq!(c.profile.len(), 1);
    assert!(c.profile[0].path.starts_with("Z:\\") && c.profile[0].path.ends_with("\\fps.dll"), "{:?}", c.profile[0]);
    let st = config::read_native_state(&dirs.profile(&p.id).join("config")).unwrap();
    assert_eq!(st.mods["creative"].enabled, Some(false));
    assert_eq!(st.mods["fps"].enabled, Some(true));
    // the file matches the contract schema shape
    let v: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(game.join("kiln/profile.json")).unwrap()).unwrap();
    assert_eq!((v["format"].as_u64(), v["pathMode"].as_str()), (Some(1), Some("z")));
    assert_eq!(profile::active(&dirs, &inst).unwrap().unwrap().profile_id, p.id);
    // again: generation + 1
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().generation, 2);
    // play once with this profile
    profile::write_once(&dirs, &p.id, &inst).unwrap();
    assert!(game.join("kiln/profile.once.json").exists());
    assert_eq!(chain::parse_once(&std::fs::read(game.join("kiln/chain/once.ini")).unwrap()).profile.len(), 1);
    // copy mode: no usable Z: drive
    std::fs::remove_file(pfx.join("dosdevices/z:")).unwrap();
    let a2 = profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!((a2.path_mode, a2.copied), (PathMode::Copy, 2), "the enabled kiln + native folders are copied");
    assert!(!game.join("kiln/profile.once.json").exists() && !game.join("kiln/chain/once.ini").exists(), "activation clears play-once files");
    let f2 = profile::read_game_profile(&game).unwrap().unwrap();
    assert_eq!(f2.mods.kiln[0].path, format!("profiles/{}/kiln/new-items", p.id));
    assert_eq!(f2.config_dir.as_deref(), Some(format!("profiles/{}/config", p.id).as_str()));
    let copy = game.join("kiln").join(&f2.mods.kiln[0].path);
    assert_eq!(hash::dirhash(&copy).unwrap(), refs(&r, ModKind::Kiln, "new-items").hash);
    assert_eq!(chain::read(&game).unwrap().profile[0].path, format!("profiles\\{}\\native\\fps\\fps.dll", p.id));
    // Kiln writes a config in the game copy; the next activation copies it back first
    put(&game, &format!("kiln/profiles/{}/config/new-items.json", p.id), b"{ \"x\": 1 }");
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().copied, 0, "unchanged copies are kept");
    assert!(dirs.profile(&p.id).join("config/new-items.json").exists());
    // the player cooks the copy the game loads (kiln cook): it is still that mod, and its cooked files stay
    put(&copy, "assets/cooked/model.bin", b"made from this machine's game");
    put(&copy, "assets/cooked/cook-report.json", b"{}");
    assert_ne!(hash::dirhash(&copy).unwrap(), refs(&r, ModKind::Kiln, "new-items").hash);
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().copied, 0, "a cooked copy is kept");
    assert_eq!(std::fs::read(copy.join("assets/cooked/model.bin")).unwrap(), b"made from this machine's game");
    // a changed shipped file is still replaced (with what the cook made for the old files)
    put(&copy, "M.dll", b"changed in the game folder");
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().copied, 1);
    assert_eq!(hash::dirhash(&copy).unwrap(), refs(&r, ModKind::Kiln, "new-items").hash);
    // deactivate: the legacy layout, a backup of profile.json, [chain] kept
    profile::deactivate(&dirs, &inst).unwrap();
    assert!(profile::read_game_profile(&game).unwrap().is_none());
    let c = chain::read(&game).unwrap();
    assert_eq!((c.chain.len(), c.profile.len()), (1, 0));
    assert!(std::fs::read_dir(game.join("kiln/backups")).unwrap().count() >= 1);
}

/// Windows: native path mode. profile.json and chain.ini [profile] carry real Windows paths (no Z:, no `\\?\`), with
/// spaces and non-ASCII characters in the launcher data and game folders, and they resolve back to the library.
#[cfg(windows)]
#[test]
fn activation_native_mode_windows_paths() {
    let t = tmp("activate-win");
    activation_native_mode_windows_paths_at(t.0.join("verbatim"));
    // a plain path, as %LOCALAPPDATA% gives it (tmp() canonicalizes, which adds the verbatim prefix on Windows)
    activation_native_mode_windows_paths_at(kiln_manage::steam::strip_verbatim(t.0.join("plain")));
}

#[cfg(windows)]
fn activation_native_mode_windows_paths_at(base: PathBuf) {
    let dirs = DataDirs::at(base.join("Jörg Müller").join("AppData Local").join("Kiln"));
    let game = base.join("Program Files (x86)").join("Steam Ü").join("steamapps").join("common").join("Enshrouded");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    put(&game, "kiln/chain.ini", b"[chain]\r\nchain\\emf-dinput8.dll\r\n");
    let r = library::import(&dirs, &[kiln_mod(&base, "new-items", "1.0.0", ""), native_mod(&base, "fps", "dllmain", "")], &mut NoProgress)
        .unwrap();
    let mut p = profile::create(&dirs, "Ember run", None).unwrap();
    p.mods.kiln = vec![pm(&refs(&r, ModKind::Kiln, "new-items"), true)];
    p.mods.native = vec![pm(&refs(&r, ModKind::Native, "fps"), true)];
    let p = profile::save(&dirs, &p).unwrap();
    let mut inst = install_at(&game, None);
    inst.platform = Platform::Windows;
    inst.path_mode = PathMode::Native;
    assert_eq!(kiln_manage::game::path_mode(&inst, &dirs).unwrap(), PathMode::Native);
    let a = profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!((a.path_mode, a.copied), (PathMode::Native, 0));
    let f = profile::read_game_profile(&game).unwrap().unwrap();
    let lib_path = kiln_manage::steam::strip_verbatim(library::path_of(&dirs, &refs(&r, ModKind::Kiln, "new-items")).unwrap());
    let kp = &f.mods.kiln[0].path;
    assert_eq!(Path::new(kp), lib_path.as_path());
    assert!(kp.contains("Jörg Müller") && kp.contains("AppData Local") && kp.as_bytes()[1] == b':', "{kp}");
    assert!(!kp.starts_with("Z:") && !kp.starts_with(r"\\?\") && !kp.contains('/'), "{kp}");
    assert_eq!(Path::new(f.config_dir.as_deref().unwrap()), kiln_manage::steam::strip_verbatim(dirs.profile(&p.id).join("config")).as_path());
    let v: serde_json::Value = serde_json::from_str(&std::fs::read_to_string(game.join("kiln/profile.json")).unwrap()).unwrap();
    assert_eq!(v["pathMode"].as_str(), Some("native"));
    // chain.ini [profile]: the dllmain DLL as an absolute Windows path that resolves to the library's file; [chain] kept
    let c = chain::read(&game).unwrap();
    assert_eq!(c.chain[0].path, "chain\\emf-dinput8.dll");
    assert_eq!(c.profile.len(), 1);
    let line = &c.profile[0].path;
    assert!(line.ends_with(r"\fps.dll") && !line.contains('/') && line.contains("Jörg Müller"), "{line}");
    let dll = kiln_manage::winpath::to_host(line, &inst).unwrap();
    assert!(dll.is_file(), "{}", dll.display());
    // written as UTF-8 (the proxy decodes UTF-8 first and falls back to the ANSI code page only for invalid UTF-8)
    let raw = std::fs::read(game.join("kiln/chain.ini")).unwrap();
    assert!(std::str::from_utf8(&raw).unwrap().contains("Jörg Müller"));
    let st = config::read_native_state(&dirs.profile(&p.id).join("config")).unwrap();
    assert_eq!(st.mods["fps"].enabled, Some(true));
    // play once with the profile: the same DLL line in chain/once.ini
    profile::write_once(&dirs, &p.id, &inst).unwrap();
    let once = chain::parse_once(&std::fs::read(game.join("kiln/chain/once.ini")).unwrap());
    assert_eq!(once.profile[0].path, *line);
    profile::deactivate(&dirs, &inst).unwrap();
    assert!(profile::read_game_profile(&game).unwrap().is_none());
}

#[test]
fn api_version_constant_matches_kiln_api() {
    let mods = std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../managed/Kiln.Api/Mods.cs")).unwrap();
    assert!(mods.contains(&format!("ApiVersion = \"{}\"", profile::KILN_API)), "profile::KILN_API is stale");
    assert!(mods.contains(&format!("Waiting = \"{}\"", profile::GAME_HOSTED_WAITING)), "profile::GAME_HOSTED_WAITING is stale");
    assert!(mods.contains(&format!("Off = \"{}\"", profile::GAME_HOSTED_OFF)), "profile::GAME_HOSTED_OFF is stale");
}

#[test]
fn a_changed_active_profile_is_written_again_before_play() {
    use kiln_manage::launch::{self, LaunchMode, LaunchRequest};
    let t = tmp("refresh");
    let dirs = DataDirs::at(t.0.join("data"));
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let r1 = library::import(&dirs, &[kiln_mod(&t.0, "frost", "0.1.0", "")], &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Frost", None).unwrap();
    p.mods.kiln = vec![pm(&refs(&r1, ModKind::Kiln, "frost"), true)];
    let p = profile::save(&dirs, &p).unwrap();
    let inst = install_at(&game, None);
    profile::activate(&dirs, &p.id, &inst).unwrap();
    assert!(profile::refresh_active(&dirs, &inst).unwrap().is_none(), "current: nothing to write");
    let written = profile::read_game_profile(&game).unwrap().unwrap().generation;
    // the profile moves to 0.1.1 outside the game folder (kilnctl profile add, the profile pages)
    let r2 = library::import(&dirs, &[kiln_mod(&t.0, "frost", "0.1.1", "")], &mut NoProgress).unwrap();
    let mut p = profile::get(&dirs, &p.id).unwrap();
    p.mods.kiln = vec![pm(&refs(&r2, ModKind::Kiln, "frost"), true)];
    let p = profile::save(&dirs, &p).unwrap();
    // Play writes profile.json again before Steam starts the game
    let req = LaunchRequest { mode: LaunchMode::Profile, profile_id: None, skip_backup: true, unverified_build: None };
    launch::play_with(&dirs, &inst, &req, Some(&[][..]), &|_: &str| Ok(())).unwrap();
    let f = profile::read_game_profile(&game).unwrap().unwrap();
    assert_eq!(f.mods.kiln[0].version.as_deref(), Some("0.1.1"));
    assert_eq!(f.fingerprint.as_deref(), Some(profile::fingerprint(&p).as_str()));
    assert_eq!(f.generation, written + 1);
    assert!(profile::refresh_active(&dirs, &inst).unwrap().is_none(), "written once");
    // a profile.json of a profile this data folder does not have is left alone
    let mut other = f.clone();
    other.id = "not-here".into();
    std::fs::write(game.join("kiln/profile.json"), serde_json::to_string(&other).unwrap()).unwrap();
    assert!(profile::refresh_active(&dirs, &inst).unwrap().is_none());
}

/// A mod built against a newer Kiln than the game's runtime is named before Play (GameStatus.newer_mods): its `kilnBuild`
/// against the receipt's bundle version and that bundle's commit time.
#[test]
fn mods_built_against_a_newer_kiln_are_named() {
    use kiln_manage::manifest::KilnBuild;
    let t = tmp("newer");
    let dirs = DataDirs::at(t.0.join("data"));
    let stamp = |v: &str, c: &str| format!(r#", "kilnBuild": {{ "version": "{v}", "created": "{c}" }}"#);
    let newer = kiln_mod(&t.0, "item-blocks", "0.1.1", &stamp("0.2.0-dev+20261106.0f0a3f6", "2026-11-06T12:12:16Z"));
    let same = kiln_mod(&t.0, "frostbolt-block", "0.1.2", &stamp("0.2.0-dev+20261106.10a0d37", "2026-11-06T10:54:02Z"));
    let unstamped = kiln_mod(&t.0, "hello", "0.1.0", "");
    let off = kiln_mod(&t.0, "off", "1.0.0", &stamp("0.3.0", "2027-01-01T00:00:00Z"));
    let r = library::import(&dirs, &[newer, same, unstamped, off], &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Test S1 hosted", None).unwrap();
    p.mods.kiln = ["item-blocks", "frostbolt-block", "hello"].iter().map(|id| pm(&refs(&r, ModKind::Kiln, id), true)).collect();
    p.mods.kiln.push(pm(&refs(&r, ModKind::Kiln, "off"), false));
    let p = profile::save(&dirs, &p).unwrap();
    let runtime = KilnBuild::from_parts("0.2.0-dev+20261106.10a0d37", Some("2026-11-06T10:54:02Z")).unwrap();
    let named = profile::built_for_newer(&dirs, &p, &runtime);
    assert_eq!(named.len(), 1, "{named:?}");
    assert_eq!((named[0].id.as_str(), named[0].version.as_str(), named[0].built_with.as_str()), ("item-blocks", "0.1.1", "0.2.0-dev+20261106.0f0a3f6"));
    // a runtime of the same day whose bundle is gone has no time: the order is unknown, nothing is named
    let dayonly = KilnBuild::from_parts("0.2.0-dev+20261106.10a0d37", None).unwrap();
    assert!(profile::built_for_newer(&dirs, &p, &dayonly).is_empty());
    // an updated runtime names nothing
    let updated = KilnBuild::from_parts("0.2.0-dev+20261106.0f0a3f6", Some("2026-11-06T12:12:16Z")).unwrap();
    assert!(profile::built_for_newer(&dirs, &p, &updated).is_empty());

    // One release's SDK may have a later commit than its runtime. Only the next release should be named.
    let same_release = kiln_mod(&t.0, "same-release", "1.0.0", &stamp("0.2.0-dev.32.23+20261206.2fc1f50", "2026-12-06T07:55:00Z"));
    let next_release = kiln_mod(&t.0, "next-release", "1.0.0", &stamp("0.2.0-dev.32.24+20261206.1111111", "2026-12-06T01:00:00Z"));
    let r = library::import(&dirs, &[same_release, next_release], &mut NoProgress).unwrap();
    let mut p = p.clone();
    p.mods.kiln = ["same-release", "next-release"].iter().map(|id| pm(&refs(&r, ModKind::Kiln, id), true)).collect();
    let p = profile::save(&dirs, &p).unwrap();
    for created in [Some("2026-12-06T06:59:00Z"), None] {
        let runtime = KilnBuild::from_parts("0.2.0-dev.32.23+20261206.8fdcec3", created).unwrap();
        let named = profile::built_for_newer(&dirs, &p, &runtime);
        assert_eq!(named.iter().map(|m| m.id.as_str()).collect::<Vec<_>>(), ["next-release"]);
    }
}

/// Review of dev.27's identity rule: a Kiln mod's cook outputs are outside its hash, so nothing a folder or an archive
/// carries there may reach the folder the game loads. The Library leaves `assets/cooked` out at the import, whatever
/// is in it (a payload the manifest names, a cook report that vouches for it); cooked files are made on this PC.
#[test]
fn shipped_cook_outputs_never_reach_the_library_or_the_folder_the_game_loads() {
    let t = tmp("shipped-cooked");
    let dirs = DataDirs::at(t.0.join("data"));
    let k = kiln_mod(&t.0, "blades", "1.0.0", "");
    put(&k, "assets/assets.json", br#"{ "format": 1, "entries": [ { "kind": "resource", "guid": "11111111-2222-4333-8444-555555555555", "type": "keen::ImpactProgram", "part": 0, "mode": "new", "file": "cooked/p.bin" } ] }"#);
    put(&k, "assets/cooked/p.bin", b"a program nobody cooked here");
    put(&k, "assets/cooked/cook-report.json", br#"{ "ok": true, "outputs": [ { "file": "cooked/p.bin", "sha256": "whatever the shipper says" } ] }"#);
    let r = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    let e = refs(&r, ModKind::Kiln, "blades");
    assert_eq!(e.hash, hash::mod_identity(&k).unwrap());
    assert!(r.notes.iter().any(|n| n.text.contains("its cooked files (assets/cooked) were left out")), "{:?}", r.notes);
    let folder = library::path_of(&dirs, &e).unwrap();
    assert!(folder.join("assets/assets.json").is_file() && !folder.join("assets/cooked").exists(), "the mod's files, without the cooked folder");
    // another payload under the same hash changes nothing in the Library: it never gets there
    put(&k, "assets/cooked/p.bin", b"another program under the same hash");
    let again = library::import(&dirs, std::slice::from_ref(&k), &mut NoProgress).unwrap();
    assert_eq!((again.imported.len(), again.existing.len()), (0, 1));
    assert!(!folder.join("assets/cooked").exists());
    // a mod without cooked files gets no note
    let plain = kiln_mod(&t.0, "plain", "1.0.0", "");
    put(&plain, "assets/cooked/.keep", b"");
    assert!(library::import(&dirs, &[plain], &mut NoProgress).unwrap().notes.is_empty());
    // what the game loads: the entry itself where the game reads the Library (Z mode), and its copy in copy mode
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let inst = install_at(&game, None);
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln.push(pm(&e, true));
    let p = profile::save(&dirs, &p).unwrap();
    let a = profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!(a.path_mode, PathMode::Copy);
    let f = profile::read_game_profile(&game).unwrap().unwrap();
    let loaded = game.join("kiln").join(&f.mods.kiln[0].path);
    assert!(loaded.join("kiln.mod.json").is_file() && loaded.join("assets/assets.json").is_file());
    assert!(!loaded.join("assets/cooked").exists(), "kiln.assets finds no file to serve for the manifest's entry");
}

/// A Kiln entry imported by 0.2.0-dev.26 from a cooked folder is recorded under the kdh1 of the whole folder. Before the
/// fix an activation in copy mode copied it again and failed with a hash mismatch, and a server sync was refused. It is
/// verified against its old hash and moved to its identity, with the profiles that list it.
#[test]
fn a_dev26_entry_recorded_with_its_cook_outputs_moves_to_its_identity() {
    let t = tmp("legacy-cooked");
    let dirs = DataDirs::at(t.0.join("data"));
    let k = kiln_mod(&t.0, "blades", "1.0.0", "");
    put(&k, "assets/cooked/clip.bin", b"cooked by the importer, with dev.26");
    put(&k, "assets/cooked/cook-report.json", b"{}");
    std::fs::remove_file(k.join(".kiln-source.json")).unwrap();
    // as dev.26 imported it: the whole folder in the Library, recorded and addressed by its kdh1
    let (old, identity) = (hash::dirhash(&k).unwrap(), hash::mod_identity(&k).unwrap());
    assert_ne!(old, identity);
    let legacy = dirs.library_entry(ModKind::Kiln, "blades", "1.0.0", &old).unwrap();
    kiln_manage::util::copy_tree(&k, &legacy).unwrap();
    let record = |hash: &str| serde_json::json!({ "format": 1, "kind": "kiln", "id": "blades", "version": "1.0.0", "hash": hash, "imported": "2026-11-12T10:00:00Z", "size": 64 });
    kiln_manage::util::write_json_atomic(&legacy.with_file_name(format!("1.0.0+{}.json", &old[5..13])), &record(&old)).unwrap();
    let old_ref = LibraryRef { kind: ModKind::Kiln, id: "blades".into(), version: "1.0.0".into(), hash: old.clone() };
    assert_eq!(library::path_of(&dirs, &old_ref).unwrap(), legacy);
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln.push(pm(&old_ref, true));
    let p = profile::save(&dirs, &p).unwrap();
    // another entry whose files changed since its import is not touched (it was "changed" before, and still is)
    let changed = dirs.library_entry(ModKind::Kiln, "edited", "1.0.0", &old).unwrap();
    kiln_manage::util::copy_tree(&k, &changed).unwrap();
    put(&changed, "M.dll", b"edited since");
    let mut rec = record(&old);
    rec["id"] = "edited".into();
    kiln_manage::util::write_json_atomic(&changed.with_file_name(format!("1.0.0+{}.json", &old[5..13])), &rec).unwrap();

    // activate (copy mode): moved first, then copied and checked by the identity
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let inst = install_at(&game, None);
    let a = profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!((a.path_mode, a.copied), (PathMode::Copy, 1));
    let p = profile::get(&dirs, &p.id).unwrap();
    assert_eq!(p.mods.kiln[0].hash, identity, "the profile lists the entry by its identity");
    let new_ref = LibraryRef { hash: identity.clone(), ..old_ref.clone() };
    let moved = library::path_of(&dirs, &new_ref).unwrap();
    assert!(moved.ends_with(format!("1.0.0+{}", &identity[5..13])));
    assert!(moved.join("kiln.mod.json").is_file() && !moved.join("assets/cooked").exists(),
        "its files came along, its cook outputs did not: nothing proves this PC made them, the launcher cooks the mod");
    assert_eq!(library::moved_to(&dirs, &old_ref), new_ref, "the move is kept");
    assert_eq!(library::record(&dirs, &new_ref).unwrap().hash, identity);
    assert!(!legacy.exists() && library::record(&dirs, &old_ref).is_err(), "the old entry is gone once nothing uses it");
    assert!(changed.is_dir(), "an entry that changed since its import stays where it was");
    let f = profile::read_game_profile(&game).unwrap().unwrap();
    assert_eq!(hash::mod_identity(&game.join("kiln").join(&f.mods.kiln[0].path)).unwrap(), identity);
    // again: nothing left to move, the copy is kept
    assert!(library::migrate_identities(&dirs).unwrap().is_empty());
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().copied, 0);

    // a server sync that still names the entry by its old hash (a list made before the move) gets the entry it became
    #[cfg(feature = "server")]
    {
        use kiln_manage::server::{control, instance::ServerInstance};
        let server = t.0.join("server");
        std::fs::create_dir_all(server.join("kiln")).unwrap();
        let inst: ServerInstance = serde_json::from_value(serde_json::json!({
            "id": "t", "name": "t", "kind": "local", "dir": server, "port": 27141, "queryPort": 27141, "wine": null,
            "policy": "any", "source": "launcher", "remote": null })).unwrap();
        // a second legacy entry, moved by the sync itself
        let k2 = kiln_mod(&t.0, "shields", "2.0.0", "");
        put(&k2, "assets/cooked/model.bin", b"cooked");
        std::fs::remove_file(k2.join(".kiln-source.json")).unwrap();
        let (old2, identity2) = (hash::dirhash(&k2).unwrap(), hash::mod_identity(&k2).unwrap());
        let legacy2 = dirs.library_entry(ModKind::Kiln, "shields", "2.0.0", &old2).unwrap();
        kiln_manage::util::copy_tree(&k2, &legacy2).unwrap();
        kiln_manage::util::write_json_atomic(&legacy2.with_file_name(format!("2.0.0+{}.json", &old2[5..13])),
            &serde_json::json!({ "format": 1, "kind": "kiln", "id": "shields", "version": "2.0.0", "hash": old2, "imported": "2026-11-12T10:00:00Z", "size": 64 })).unwrap();
        // blades by the hash it had before the activation above moved it (a list made before that call), shields by its
        // old hash too: both are the entries they became
        let want = [old_ref.clone(), LibraryRef { kind: ModKind::Kiln, id: "shields".into(), version: "2.0.0".into(), hash: old2.clone() }];
        let listed = control::sync(&dirs, &inst, &want, &mut NoProgress).unwrap();
        for id in ["blades", "shields"] {
            assert!(server.join("kiln/mods").join(id).join("kiln.mod.json").is_file(), "{id}: {listed:?}");
        }
        assert_eq!(hash::mod_identity(&server.join("kiln/mods/shields")).unwrap(), identity2);
        assert_eq!(hash::mod_identity(&server.join("kiln/mods/blades")).unwrap(), identity);
        assert!(!server.join("kiln/mods/shields/assets/cooked").exists(), "a server's copy carries no cooked file: the server's cook makes them");
        assert!(!legacy2.exists());
        // and again, later, by the old hashes: still the same entries, nothing copied again
        let again = control::sync(&dirs, &inst, &want, &mut NoProgress).unwrap();
        assert_eq!(again.len(), listed.len());
    }
}

/// A Kiln entry at the identity a legacy entry moves to is used only when its files are that identity. One whose files
/// were changed on disk is made again from the legacy entry, verified first; the legacy entry goes only after that, so the
/// verified copy is never the one lost.
#[test]
fn a_damaged_entry_at_the_identity_is_replaced_by_the_verified_one_before_the_old_goes() {
    let t = tmp("legacy-damaged");
    let dirs = DataDirs::at(t.0.join("data"));
    let k = kiln_mod(&t.0, "blades", "1.0.0", "");
    put(&k, "assets/cooked/clip.bin", b"cooked by the importer, with dev.26");
    std::fs::remove_file(k.join(".kiln-source.json")).unwrap();
    let (old, identity) = (hash::dirhash(&k).unwrap(), hash::mod_identity(&k).unwrap());
    let record = |hash: &str| serde_json::json!({ "format": 1, "kind": "kiln", "id": "blades", "version": "1.0.0", "hash": hash, "imported": "2026-11-12T10:00:00Z", "size": 64 });
    let legacy = dirs.library_entry(ModKind::Kiln, "blades", "1.0.0", &old).unwrap();
    kiln_manage::util::copy_tree(&k, &legacy).unwrap();
    kiln_manage::util::write_json_atomic(&legacy.with_file_name(format!("1.0.0+{}.json", &old[5..13])), &record(&old)).unwrap();
    // the entry at the identity: its record says the identity, its payload was edited on disk since
    let at = dirs.library_entry(ModKind::Kiln, "blades", "1.0.0", &identity).unwrap();
    kiln_manage::util::copy_tree(&k, &at).unwrap();
    std::fs::remove_dir_all(at.join("assets/cooked")).unwrap();
    kiln_manage::util::write_json_atomic(&at.with_file_name(format!("1.0.0+{}.json", &identity[5..13])), &record(&identity)).unwrap();
    put(&at, "M.dll", b"not the mod's payload");
    assert_ne!(hash::mod_identity(&at).unwrap(), identity);
    let old_ref = LibraryRef { kind: ModKind::Kiln, id: "blades".into(), version: "1.0.0".into(), hash: old.clone() };
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln.push(pm(&old_ref, true));
    let p = profile::save(&dirs, &p).unwrap();

    let moved = library::migrate_identities(&dirs).unwrap();
    assert_eq!(moved.iter().map(|m| (m.from.as_str(), m.to.as_str())).collect::<Vec<_>>(), [(old.as_str(), identity.as_str())]);
    assert_eq!(hash::mod_identity(&at).unwrap(), identity, "the damaged entry was made again from the verified one");
    assert_ne!(std::fs::read(at.join("M.dll")).unwrap(), b"not the mod's payload");
    assert_eq!(profile::get(&dirs, &p.id).unwrap().mods.kiln[0].hash, identity);
    assert!(!legacy.exists(), "the old entry went after the new one was right");
    let new_ref = LibraryRef { hash: identity.clone(), ..old_ref };
    assert_eq!(library::path_of(&dirs, &new_ref).unwrap(), at);
}

/// The damaged entry at the identity is not replaced while a game that may read it runs (a game in Z mode reads the
/// Library entry itself, and its cook writes there): both entries and the profiles stay as they are, and the move is
/// made at a later run, once nothing runs.
#[test]
fn a_damaged_entry_at_the_identity_is_not_replaced_under_a_running_game() {
    let t = tmp("legacy-running");
    let dirs = DataDirs::at(t.0.join("data"));
    let k = kiln_mod(&t.0, "blades", "1.0.0", "");
    put(&k, "assets/cooked/clip.bin", b"cooked by the importer, with dev.26");
    std::fs::remove_file(k.join(".kiln-source.json")).unwrap();
    let (old, identity) = (hash::dirhash(&k).unwrap(), hash::mod_identity(&k).unwrap());
    let record = |hash: &str| serde_json::json!({ "format": 1, "kind": "kiln", "id": "blades", "version": "1.0.0", "hash": hash, "imported": "2026-11-12T10:00:00Z", "size": 64 });
    let legacy = dirs.library_entry(ModKind::Kiln, "blades", "1.0.0", &old).unwrap();
    kiln_manage::util::copy_tree(&k, &legacy).unwrap();
    kiln_manage::util::write_json_atomic(&legacy.with_file_name(format!("1.0.0+{}.json", &old[5..13])), &record(&old)).unwrap();
    let at = dirs.library_entry(ModKind::Kiln, "blades", "1.0.0", &identity).unwrap();
    kiln_manage::util::copy_tree(&k, &at).unwrap();
    std::fs::remove_dir_all(at.join("assets/cooked")).unwrap();
    kiln_manage::util::write_json_atomic(&at.with_file_name(format!("1.0.0+{}.json", &identity[5..13])), &record(&identity)).unwrap();
    put(&at, "assets/cook.json", br#"{ "format": 1, "steps": [], "blockSounds": ["written by a cook in Z mode"] }"#);
    put(&at, "assets/cooked/a.bin", b"what the running game loads");
    let old_ref = LibraryRef { kind: ModKind::Kiln, id: "blades".into(), version: "1.0.0".into(), hash: old.clone() };
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln.push(pm(&old_ref, true));
    let p = profile::save(&dirs, &p).unwrap();
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    kiln_manage::game::write_record(&dirs, &install_at(&game, None), None).unwrap();
    let running_in = |dir: &Path| {
        let dir = dir.to_path_buf();
        move |d: &Path, e: &str| Ok((d == dir && e == "enshrouded.exe").then(|| kiln_manage::proc::ProcessInfo { pid: 4242, name: e.into(), exe: None, cmdline: vec![] }))
    };

    assert!(library::migrate_identities_with(&dirs, &mut running_in(&game)).unwrap().is_empty());
    assert_eq!(std::fs::read(at.join("assets/cooked/a.bin")).unwrap(), b"what the running game loads", "nothing was removed under the game");
    assert!(legacy.is_dir());
    assert_eq!(profile::get(&dirs, &p.id).unwrap().mods.kiln[0].hash, old, "the profile still lists the entry that is there");
    // nor under a cook of it, whatever runs: the cook holds the lock of the entry's folder, has its last good files set
    // aside in it and is why the entry reads as changed
    let cook = kiln_manage::state::lock_cook_folder(&at, std::time::Duration::ZERO, &|| false, "x").unwrap();
    assert!(library::migrate_identities_with(&dirs, &mut running_in(&t.0.join("elsewhere"))).unwrap().is_empty());
    assert_eq!(std::fs::read(at.join("assets/cooked/a.bin")).unwrap(), b"what the running game loads", "nothing was removed under the cook");
    assert!(legacy.is_dir());
    drop(cook);
    // the game ended: the next run moves it
    let moved = library::migrate_identities_with(&dirs, &mut running_in(&t.0.join("elsewhere"))).unwrap();
    assert_eq!(moved.len(), 1);
    assert_eq!(hash::mod_identity(&at).unwrap(), identity);
    assert_eq!(profile::get(&dirs, &p.id).unwrap().mods.kiln[0].hash, identity);
}

/// Copy mode: a Kiln mod's copy in the game is the folder its cook writes and sets aside. While a cook of it runs (its
/// folder's lock is held), an activation that would replace the copy (another version) is refused and the copy, with
/// its cooked files and its set-aside, stays; one that no longer lists the mod keeps the copy and says why. Once the
/// cook ended, the same activation goes through.
#[test]
fn a_copy_that_is_being_cooked_is_neither_replaced_nor_removed() {
    let t = tmp("copy-cooking");
    let dirs = DataDirs::at(t.0.join("data"));
    let v1 = kiln_mod(&t.0, "blades", "1.0.0", "");
    let r1 = refs(&library::import(&dirs, &[v1], &mut NoProgress).unwrap(), ModKind::Kiln, "blades");
    std::fs::remove_dir_all(t.0.join("src/blades")).unwrap();
    let v2 = kiln_mod(&t.0, "blades", "2.0.0", "");
    let r2 = refs(&library::import(&dirs, &[v2], &mut NoProgress).unwrap(), ModKind::Kiln, "blades");
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let inst = install_at(&game, None);
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln = vec![pm(&r1, true)];
    let mut p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    let copy = game.join("kiln").join(&profile::read_game_profile(&game).unwrap().unwrap().mods.kiln[0].path);
    assert!(copy.join("kiln.mod.json").is_file(), "{}", copy.display());
    // a cook of the copy runs: its folder's lock, the cooked files it set aside
    put(&copy, "assets/.kiln-cooked-prev-0123456789ab/cooked/a.bin", b"the last good cook");
    let cooking = kiln_manage::state::lock_cook_folder(&copy, std::time::Duration::ZERO, &|| false, "busy").unwrap();
    p.mods.kiln = vec![pm(&r2, true)];
    let mut p = profile::save(&dirs, &p).unwrap();
    let e = profile::activate(&dirs, &p.id, &inst).unwrap_err();
    assert_eq!(e.code, ErrorCode::Busy, "{e}");
    assert!(e.message.contains("cooking blades"), "{}", e.message);
    assert!(std::fs::read_to_string(copy.join("kiln.mod.json")).unwrap().contains("1.0.0"), "the copy is as the cook found it");
    assert!(copy.join("assets/.kiln-cooked-prev-0123456789ab/cooked/a.bin").is_file(), "its set-aside is there");
    // a profile without the mod keeps the copy while it is cooked, and says so
    p.mods.kiln.clear();
    let p0 = profile::save(&dirs, &p).unwrap();
    let a = profile::activate(&dirs, &p0.id, &inst).unwrap();
    assert!(a.warnings.iter().any(|w| w.contains("kept the unused profile copy") && w.contains("Kiln is cooking blades")), "{:?}", a.warnings);
    assert!(copy.join("assets/.kiln-cooked-prev-0123456789ab/cooked/a.bin").is_file());
    // the cook ended: the other version replaces the copy
    drop(cooking);
    let mut p = p0;
    p.mods.kiln = vec![pm(&r2, true)];
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    assert!(std::fs::read_to_string(copy.join("kiln.mod.json")).unwrap().contains("2.0.0"));
}

/// A cook receipt in `game` for `folder`, as the cook tools write one (tools/modelcook/cook/cookpaths.py `receipt`).
#[cfg(feature = "cooktools")]
fn receipt(game: &Path, folder: &Path, files: &[(&str, &[u8])]) {
    use sha2::Digest;
    let listed: serde_json::Map<String, serde_json::Value> = files.iter().map(|(rel, data)| (rel.to_string(), hash::hex(&sha2::Sha256::digest(data)).into())).collect();
    let doc = serde_json::json!({ "format": 1, "tool": "modelcook", "mod": folder, "recipe": "assets/cook.json", "at": "2026-11-12T10:00:00Z", "files": listed });
    let key = hash::hex(&sha2::Sha256::digest(folder.to_string_lossy().as_bytes())[..12]);
    kiln_manage::util::write_json_atomic(&kiln_manage::cook::receipts_dir(game).join(format!("{key}.json")), &doc).unwrap();
}

/// The launcher's cook (kiln_manage::cook): which mods of the game's profile need a cook, one after the other, a
/// failure of one stops nothing, and the record that says when a mod is cooked again.
#[cfg(feature = "cooktools")]
#[test]
fn the_mods_that_need_a_cook_are_cooked_one_by_one_and_a_failure_stops_nothing() {
    use kiln_manage::cook::{self, CookReason};
    let t = tmp("cook-plan");
    let dirs = DataDirs::at(t.0.join("data"));
    let blades = kiln_mod(&t.0, "blades", "1.0.0", r#", "name": "Blades""#);
    put(&blades, "assets/cook.json", br#"{ "format": 1, "out": "cooked", "steps": [] }"#);
    let shields = kiln_mod(&t.0, "shields", "1.0.0", "");
    put(&shields, "blocks/looks.json", b"{}");
    let plain = kiln_mod(&t.0, "plain", "1.0.0", "");
    let r = library::import(&dirs, &[blades.clone(), shields, plain], &mut NoProgress).unwrap();
    let game = t.0.join("game");
    put(&game, "enshrouded.exe", b"MZ");
    put(&game, "enshrouded.kfc", b"game data, build one");
    std::fs::create_dir_all(game.join("kiln")).unwrap();
    let mut inst = install_at(&game, None);
    inst.build_id = Some("100".into());
    assert!(cook::plan(&inst).unwrap().is_empty(), "no profile in the game yet: nothing to cook");
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln = ["blades", "shields", "plain"].iter().map(|id| pm(&refs(&r, ModKind::Kiln, id), true)).collect();
    p.mods.kiln[2].enabled = true;
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();

    // installed and switched on: both mods with something to cook are due; the one without is not listed
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs.iter().map(|j| (j.id.as_str(), j.name.as_str(), j.reason)).collect::<Vec<_>>(),
        [("blades", "Blades", Some(CookReason::NotCooked)), ("shields", "shields", Some(CookReason::NotCooked))]);
    assert!(jobs[0].folder.starts_with(game.join("kiln/profiles")), "the folder the game loads: {}", jobs[0].folder.display());
    let identity = jobs[0].identity.clone();

    // one cooks, one fails: the failure is reported with the tool's words, the other is cooked, both are recorded
    let mut events = Vec::new();
    let mut cooker = |job: &cook::CookJob, line: &mut dyn FnMut(&str)| {
        line(&format!("cooking {}", job.id));
        if job.id == "shields" {
            return (false, "kiln: cooking the looks\nmodelcook: models/hat.gltf: no such file\n".to_string());
        }
        put(&job.folder, "assets/cooked/blade.bin", b"made from this game");
        put(&job.folder, "assets/cooked/cook-report.json", b"{}");
        receipt(&game, &job.folder, &[("cooked/blade.bin", b"made from this game"), ("cooked/cook-report.json", b"{}")]);
        (true, "ok: 1 file(s)\n".to_string())
    };
    let run = cook::cook_mods(&inst, &jobs, Ok(()), &mut cooker, &mut |i, n, job, line| events.push(format!("{}/{n} {} {}", i + 1, job.id, line.unwrap_or("start"))), &|| false).unwrap();
    assert_eq!(run.mods.iter().map(|m| (m.id.as_str(), m.ok, m.reason)).collect::<Vec<_>>(), [("blades", true, CookReason::NotCooked), ("shields", false, CookReason::NotCooked)]);
    assert_eq!(run.mods[1].error.as_deref(), Some("kiln: cooking the looks\nmodelcook: models/hat.gltf: no such file"));
    assert_eq!(run.failed().count(), 1);
    assert_eq!(events, ["1/2 blades start", "1/2 blades cooking blades", "2/2 shields start", "2/2 shields cooking shields"]);
    let state = cook::read_state(&game);
    assert_eq!((state.mods["blades"].ok, state.mods["blades"].identity.as_str(), state.mods["blades"].game_build.as_str()), (true, identity.as_str(), "steam:100"));
    assert!(!state.mods["shields"].ok && state.mods["shields"].error.is_some());

    // the cooked mod kept its identity (a cook writes only into assets/cooked): activation keeps its copy, and it is not due
    assert_eq!(profile::activate(&dirs, &p.id, &inst).unwrap().copied, 0);
    let jobs = cook::plan(&inst).unwrap();
    assert_eq!(jobs.iter().map(|j| (j.id.as_str(), j.reason)).collect::<Vec<_>>(), [("blades", None), ("shields", Some(CookReason::LastFailed))]);
    assert!(jobs[0].last.as_ref().is_some_and(|l| l.ok));
    // nothing due but the failed one: only that is tried again
    let mut seen = Vec::new();
    cook::cook_mods(&inst, &jobs, Ok(()), &mut |job, _| { seen.push(job.id.clone()); (true, String::new()) }, &mut |_, _, _, _| {}, &|| false).unwrap();
    assert_eq!(seen, ["shields"]);
    assert!(cook::plan(&inst).unwrap().iter().all(|j| j.reason.is_none()));
    // shields' cook made nothing (its record says files: false). A receipt that does list a file is checked all the same
    // (the file gone: due), and a cooked file no receipt lists makes it due too (it would not load where the rule is on)
    let shields_dir = cook::plan(&inst).unwrap()[1].folder.clone();
    assert!(!cook::read_state(&game).mods["shields"].files);
    put(&shields_dir, "assets/cooked/hat.bin", b"made from this game");
    receipt(&game, &shields_dir, &[("cooked/hat.bin", b"made from this game")]);
    assert_eq!(cook::plan(&inst).unwrap()[1].reason, None);
    std::fs::remove_file(shields_dir.join("assets/cooked/hat.bin")).unwrap();
    assert_eq!(cook::plan(&inst).unwrap()[1].reason, Some(CookReason::FilesGone), "a listed file gone, whatever the record says");
    for f in std::fs::read_dir(cook::receipts_dir(&game)).unwrap().flatten() {
        if cook::receipts_of(&game, &shields_dir).iter().any(|(r, _)| *r == f.path()) { std::fs::remove_file(f.path()).unwrap(); }
    }
    assert_eq!(cook::plan(&inst).unwrap()[1].reason, None, "no receipt, no cooked file: as its cook left it");
    put(&shields_dir, "assets/cooked/hat.bin", b"copied in from elsewhere");
    assert_eq!(cook::plan(&inst).unwrap()[1].reason, Some(CookReason::FilesGone), "a cooked file no receipt lists");
    std::fs::remove_dir_all(shields_dir.join("assets/cooked")).unwrap();

    // the game was updated: every cooked mod is due again
    inst.build_id = Some("101".into());
    assert!(cook::plan(&inst).unwrap().iter().all(|j| j.reason == Some(CookReason::GameChanged)));
    // (an install without Steam's build id: the game's data file tells the builds apart)
    inst.build_id = None;
    let by_file = cook::game_build(&inst);
    assert!(by_file.starts_with("file:enshrouded.kfc:20:"), "{by_file}");
    put(&game, "enshrouded.kfc", b"game data, build two (longer)");
    assert_ne!(cook::game_build(&inst), by_file);
    inst.build_id = Some("100".into());
    assert!(cook::plan(&inst).unwrap().iter().all(|j| j.reason.is_none()));

    // no tool can run (no Python): every due mod is reported as not cooked with that sentence, nothing is started
    inst.build_id = Some("102".into());
    let jobs = cook::plan(&inst).unwrap();
    let mut started = 0;
    let run = cook::cook_mods(&inst, &jobs, Err("Kiln needs Python 3.10 or newer to cook mods: install python3.".into()), &mut |_, _| { started += 1; (true, String::new()) }, &mut |_, _, _, _| {}, &|| false).unwrap();
    assert_eq!((started, run.mods.len(), run.failed().count()), (0, 2, 2));
    assert_eq!(run.mods[0].error.as_deref(), Some("Kiln needs Python 3.10 or newer to cook mods: install python3."));
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::LastFailed), "tried again at the next start");
    cook::cook_mods(&inst, &cook::plan(&inst).unwrap(), Ok(()), &mut |_, _| (true, String::new()), &mut |_, _, _, _| {}, &|| false).unwrap();

    // its cooked files are gone: due again; "Cook again" cooks a mod that is not due
    let jobs = cook::plan(&inst).unwrap();
    assert!(jobs.iter().all(|j| j.reason.is_none()));
    let again = cook::cook_mods(&inst, &[cook::asked(jobs[0].clone())], Ok(()), &mut |_, _| (true, String::new()), &mut |_, _, _, _| {}, &|| false).unwrap();
    assert_eq!(again.mods[0].reason, CookReason::Asked);
    std::fs::remove_dir_all(jobs[0].folder.join("assets/cooked")).unwrap();
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::FilesGone));
    // one file of those its cook made changed, or a receipt that says it is gone while the record says files were made
    put(&jobs[0].folder, "assets/cooked/blade.bin", b"made from this game");
    put(&jobs[0].folder, "assets/cooked/cook-report.json", b"{}");
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, None, "the files the receipt lists, as they were made");
    put(&jobs[0].folder, "assets/cooked/blade.bin", b"made from another game");
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::FilesGone), "one file's bytes changed");
    put(&jobs[0].folder, "assets/cooked/blade.bin", b"made from this game");
    for f in std::fs::read_dir(cook::receipts_dir(&game)).unwrap().flatten() {
        std::fs::remove_file(f.path()).unwrap();
    }
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::FilesGone), "the record says files were made, no receipt lists them");

    // the mod was updated: another identity, due again
    std::fs::write(blades.join("M.dll"), b"blades 1.1").unwrap();
    put(&blades, "kiln.mod.json", br#"{ "id": "blades", "name": "Blades", "version": "1.1.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both" }"#);
    let r2 = library::import(&dirs, &[blades], &mut NoProgress).unwrap();
    let mut p = profile::get(&dirs, &p.id).unwrap();
    p.mods.kiln[0] = pm(&refs(&r2, ModKind::Kiln, "blades"), true);
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    assert_eq!(cook::plan(&inst).unwrap()[0].reason, Some(CookReason::ModChanged));
    // a mod that is off is not cooked
    let mut p = profile::get(&dirs, &p.id).unwrap();
    p.mods.kiln[0].enabled = false;
    let p = profile::save(&dirs, &p).unwrap();
    profile::activate(&dirs, &p.id, &inst).unwrap();
    assert!(cook::plan(&inst).unwrap().iter().all(|j| j.id != "blades"));
}

/// Which folder the launcher cooks: the one the game loads the mod from, by the game's own profile file. Z mode (the
/// game reads the Library through Z:): the Library entry itself; copy mode: Kiln's copy in the game. What the cook
/// makes there is what that game loads (its receipts are that game's), the next activation keeps it, and a server's
/// copy made from the cooked Library entry carries no cooked file (the server's cook makes its own). A mod a modpack
/// brought is a Library entry like any other (an import, and a pack that carries cooked files is refused:
/// modpack::verify), so it is cooked where the game loads it too.
#[cfg(all(unix, feature = "cooktools"))]
#[test]
fn the_folder_cooked_is_the_one_the_game_loads_in_each_path_mode() {
    use kiln_manage::cook;
    let t = tmp("cook-where");
    let dirs = DataDirs::at(t.0.join("data"));
    let blades = kiln_mod(&t.0, "blades", "1.0.0", "");
    put(&blades, "assets/cook.json", br#"{ "format": 1, "out": "cooked", "steps": [] }"#);
    let r = library::import(&dirs, &[blades], &mut NoProgress).unwrap();
    let e = refs(&r, ModKind::Kiln, "blades");
    let entry = library::path_of(&dirs, &e).unwrap();
    let mut p = profile::create(&dirs, "p", None).unwrap();
    p.mods.kiln.push(pm(&e, true));
    let p = profile::save(&dirs, &p).unwrap();
    let cooker = |game: PathBuf| move |job: &cook::CookJob, _: &mut dyn FnMut(&str)| {
        put(&job.folder, "assets/cooked/blade.bin", b"made from this game");
        receipt(&game, &job.folder, &[("cooked/blade.bin", b"made from this game")]);
        (true, String::new())
    };
    for (name, z) in [("game-z", true), ("game-copy", false)] {
        let game = t.0.join(name);
        put(&game, "enshrouded.exe", b"MZ");
        std::fs::create_dir_all(game.join("kiln")).unwrap();
        let pfx = t.0.join(format!("pfx-{name}"));
        if z {
            std::fs::create_dir_all(pfx.join("dosdevices")).unwrap();
            std::os::unix::fs::symlink("/", pfx.join("dosdevices/z:")).unwrap();
        }
        let mut inst = install_at(&game, z.then(|| pfx.clone()));
        inst.build_id = Some("7".into());
        let a = profile::activate(&dirs, &p.id, &inst).unwrap();
        assert_eq!(a.path_mode, if z { PathMode::Z } else { PathMode::Copy });
        let jobs = cook::plan(&inst).unwrap();
        assert_eq!(jobs.len(), 1);
        let f = profile::read_game_profile(&game).unwrap().unwrap();
        let loads = if z { kiln_manage::winpath::to_host(&f.mods.kiln[0].path, &inst).unwrap() } else { game.join("kiln").join(&f.mods.kiln[0].path) };
        assert_eq!(jobs[0].folder, loads, "{name}: the folder the game's profile file names");
        assert_eq!(jobs[0].folder == entry, z, "{name}: the Library entry in Z mode, Kiln's copy in the game otherwise");
        let mut cooked = cooker(game.clone());
        let run = cook::cook_mods(&inst, &jobs, Ok(()), &mut cooked, &mut |_, _, _, _| {}, &|| false).unwrap();
        assert!(run.mods[0].ok);
        assert_eq!(std::fs::read(loads.join("assets/cooked/blade.bin")).unwrap(), b"made from this game");
        assert_eq!(cook::check_receipts(&game, &loads), (1, true), "{name}: this game's receipt lists what its game loads");
        assert_eq!(cook::plan(&inst).unwrap()[0].reason, None);
        // the next activation keeps the cooked folder where the game loads it
        profile::activate(&dirs, &p.id, &inst).unwrap();
        assert_eq!(cook::plan(&inst).unwrap()[0].reason, None, "{name}");
        assert!(loads.join("assets/cooked/blade.bin").is_file());
    }
    // the Library entry was cooked in place for the Z-mode game; the copy-mode game's receipts do not cover it
    assert_eq!(cook::check_receipts(&t.0.join("game-copy"), &entry), (0, true));
    // a server's copy of that entry carries no cooked file: the server's own cook makes them
    #[cfg(feature = "server")]
    {
        use kiln_manage::server::{control, instance::ServerInstance};
        let server = t.0.join("server");
        std::fs::create_dir_all(server.join("kiln")).unwrap();
        let inst: ServerInstance = serde_json::from_value(serde_json::json!({
            "id": "s", "name": "s", "kind": "local", "dir": server, "port": 27142, "queryPort": 27142, "wine": null,
            "policy": "any", "source": "launcher", "remote": null })).unwrap();
        control::sync(&dirs, &inst, std::slice::from_ref(&e), &mut NoProgress).unwrap();
        assert!(server.join("kiln/mods/blades/kiln.mod.json").is_file());
        assert!(!server.join("kiln/mods/blades/assets/cooked").exists());
        assert_eq!(hash::mod_identity(&server.join("kiln/mods/blades")).unwrap(), e.hash);
    }
}

/// Only synthetic Library mods and game receipts: no discovery, game process, or installed runtime is needed.
fn native_preview_fixture(root: &Path) -> (DataDirs, profile::Profile) {
    let dirs = DataDirs::at(root.join("data"));
    let mut sources = Vec::new();
    for (id, extra) in [
        ("matching", r#", "kiln": ">=0.2.0-dev.31.1""#),
        ("dependent", r#", "requires": ["matching"]"#),
        ("future", r#", "kiln": ">=0.2.0-dev.32""#),
        ("plain", r#", "kiln": ">=0.2.0""#),
    ] {
        let src = native_mod(root, id, "early", "");
        let path = src.join("native.json");
        let text = std::fs::read_to_string(&path).unwrap();
        std::fs::write(path, format!("{}, \"side\": \"both\"{extra}}}", text.trim_end().trim_end_matches('}'))).unwrap();
        sources.push(src);
    }
    // Managed kiln dependencies deliberately keep their existing launcher-scoped environment.
    sources.push(kiln_mod(root, "managed", "1.0.0", r#", "dependencies": [{"id":"kiln", "version":">=0.2.0-dev.31.1"}]"#));
    let imported = library::import(&dirs, &sources, &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Runtime preview", None).unwrap();
    p.mods.native = ["matching", "dependent", "future", "plain"].into_iter()
        .map(|id| pm(&refs(&imported, ModKind::Native, id), true)).collect();
    p.mods.kiln = vec![pm(&refs(&imported, ModKind::Kiln, "managed"), true)];
    (dirs, p)
}

fn preview_receipt(game: &Path, version: &str) {
    put(game, "kiln/.install.json", serde_json::to_string(&serde_json::json!({
        "format": 1, "installId": "synthetic-preview", "installed": "2020-01-01T00:00:00Z",
        "runtime": { "version": version }, "side": "client", "files": []
    })).unwrap().as_bytes());
}

#[test]
fn native_preview_uses_selected_installed_runtime_and_preserves_resolver_rules() {
    let t = tmp("native-runtime");
    let (dirs, p) = native_preview_fixture(&t.0);
    let game = t.0.join("game");
    let unbound = profile::resolve_preview(&dirs, &p, RunSide::Client).unwrap();
    for version in ["0.2.0-dev.31.1", "0.2.0-dev.31.1+synthetic"] {
        preview_receipt(&game, version);
        for side in [RunSide::Client, RunSide::Server] {
            let pre = profile::resolve_preview_in(&dirs, &p, side, Some(&game)).unwrap();
            assert!(pre.warnings.is_empty(), "{:?}", pre.warnings);
            for id in ["matching", "dependent", "plain"] {
                assert!(pre.native.iter().find(|n| n.id == id).unwrap().enabled, "{id} with {version}");
            }
            let future = pre.native.iter().find(|n| n.id == "future").unwrap();
            assert!(!future.enabled);
            assert!(future.reason.as_ref().unwrap().contains(version), "{:?}", future.reason);
            assert!(future.reason.as_ref().unwrap().contains(">=0.2.0-dev.32"));
            assert_eq!(pre.kiln, unbound.kiln, "not an installed managed API/runtime compatibility preview");
        }
    }
    // A legacy bare dev stamp must not be promoted past an explicit numbered-dev floor.
    for version in ["0.2.0-dev.30.9", "0.2.0-dev+synthetic"] {
        preview_receipt(&game, version);
        let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&game)).unwrap();
        let matching = pre.native.iter().find(|n| n.id == "matching").unwrap();
        assert!(!matching.enabled);
        assert!(matching.reason.as_ref().unwrap().contains(version), "{:?}", matching.reason);
        assert!(!pre.native.iter().find(|n| n.id == "dependent").unwrap().enabled, "dependency failure propagates");
        assert!(pre.native.iter().find(|n| n.id == "plain").unwrap().enabled, "plain floor still accepts dev as release");
    }
}

#[test]
fn native_preview_switches_game_and_rereads_receipts_without_borrowing_versions() {
    let t = tmp("native-switch");
    let (dirs, p) = native_preview_fixture(&t.0);
    let a = t.0.join("game-a");
    let b = t.0.join("game-b");
    preview_receipt(&a, "0.2.0-dev.31.1");
    preview_receipt(&b, "0.2.0-dev.30.9");
    let enabled = |game: &Path| profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(game)).unwrap()
        .native.into_iter().find(|n| n.id == "matching").unwrap().enabled;
    assert!(enabled(&a));
    assert!(!enabled(&b));
    assert!(enabled(&a));
    preview_receipt(&b, "0.2.0-dev.31.1");
    assert!(enabled(&b), "an upgrade at the same path is read again");
}

#[test]
fn native_preview_receipt_fallback_is_explicit_and_unbound_preview_stays_launcher_scoped() {
    let t = tmp("native-fallback");
    let (dirs, p) = native_preview_fixture(&t.0);
    // Even a matching installed game elsewhere must not become an implicit CLI/default target.
    preview_receipt(&t.0.join("other-game"), "0.2.0-dev.31.1");
    let unbound = profile::resolve_preview(&dirs, &p, RunSide::Client).unwrap();
    assert!(unbound.warnings.is_empty());
    assert_eq!(profile::resolve_preview_in(&dirs, &p, RunSide::Client, None).unwrap(), unbound);
    assert_eq!(profile::resolve_preview_for(&dirs, &p, RunSide::Client, true).unwrap(), unbound);
    let game = t.0.join("game");
    for bad in [None, Some("{broken"), Some(r#"{"format":1}"#)] {
        if let Some(text) = bad { put(&game, "kiln/.install.json", text.as_bytes()); }
        let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&game)).unwrap();
        assert_eq!(pre.native, unbound.native);
        assert_eq!(pre.kiln, unbound.kiln);
        assert_eq!(pre.warnings.len(), 1);
        assert!(pre.warnings[0].contains(kiln_manage::VERSION));
        assert!(pre.warnings[0].contains("installed runtime compatibility is unknown"));
    }
    // Invalid versions, unsupported receipt formats and unsafe receipt paths are all fallback, not admission.
    for (version, format, files) in [
        ("not-a-version", 1, serde_json::json!([])),
        ("0.2.0-dev.31.1", 2, serde_json::json!([])),
        ("0.2.0-dev.31.1", 1, serde_json::json!([{"path":"../escape", "sha256":"00", "size":0}])),
    ] {
        preview_receipt(&game, version);
        let path = game.join("kiln/.install.json");
        let mut r: serde_json::Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
        r["format"] = format.into();
        r["files"] = files;
        put(&game, "kiln/.install.json", serde_json::to_string(&r).unwrap().as_bytes());
        let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&game)).unwrap();
        assert_eq!(pre.native, unbound.native);
        assert_eq!(pre.warnings.len(), 1);
        assert!(pre.warnings[0].contains("installed runtime compatibility is unknown"));
    }
    std::fs::remove_file(game.join("kiln/.install.json")).unwrap();
    std::fs::create_dir(game.join("kiln/.install.json")).unwrap(); // unreadable as a file even when tests run as root
    let pre = profile::resolve_preview_in(&dirs, &p, RunSide::Client, Some(&game)).unwrap();
    assert_eq!(pre.native, unbound.native);
    assert_eq!(pre.warnings.len(), 1);
    // A profile with no resolver-planned native candidates still has its ordinary managed/EMF flow: no receipt
    // warning (or receipt read) is needed to judge native mods that are all off.
    let mut off = p.clone();
    for m in &mut off.mods.native { m.enabled = false; }
    let pre = profile::resolve_preview_in(&dirs, &off, RunSide::Client, Some(&game)).unwrap();
    assert!(pre.warnings.is_empty());
    assert!(pre.native.iter().all(|n| !n.enabled && n.reason.as_deref() == Some("disabled in the profile")));
    assert_eq!(pre.kiln, unbound.kiln);
}
