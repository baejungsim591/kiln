//! The server Mods page's own changes (owner 12-06: "a simple 'add from library' where you can drag mods in and out and
//! manage them"; kiln_manage::server::manage): a removal is never a plain delete (the mod goes into the launcher's
//! backups, and Undo puts it back), its settings and data stay, Kiln's own admin mod and files stay, Kiln's staged
//! updates of a removed mod end with it, a copy put there by hand is replaced only on the player's yes, and "Match a
//! profile" plans what makes the server's mods the profile's.
use kiln_manage::ErrorCode;
use kiln_manage::library::LibraryRef;
use kiln_manage::manifest::ModKind;
use kiln_manage::paths::DataDirs;
use kiln_manage::profile::{self, ProfileMod};
use kiln_manage::server::add::{self, AddAction, AddOptions};
use kiln_manage::server::manage::{self, ModTarget, RemoveOptions, SwitchOptions};
use kiln_manage::server::{control, instance::ServerInstance};
use kiln_manage::task::NoProgress;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}
fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-server-manage-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p.canonicalize().unwrap())
}
fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}
fn instance(path: &Path) -> ServerInstance {
    std::fs::create_dir_all(path.join("kiln")).unwrap();
    serde_json::from_value(serde_json::json!({"id":"t","name":"t","kind":"local","dir":path,"port":27140,"queryPort":27140,
        "wine":null,"policy":"any","source":"launcher","remote":null})).unwrap()
}
fn manifest(id: &str, version: &str, side: &str) -> Vec<u8> {
    format!(r#"{{ "id": "{id}", "name": "{id} mod", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "{side}", "clients": "mod" }}"#).into_bytes()
}
fn kiln_mod(root: &Path, id: &str, version: &str, side: &str) -> PathBuf {
    let d = root.join(format!("src/{id}-{version}"));
    put(&d, "kiln.mod.json", &manifest(id, version, side));
    put(&d, "M.dll", format!("{id} {version}").as_bytes());
    d
}
/// Imports `paths` into the Library: their entries.
fn import(dirs: &DataDirs, inst: &ServerInstance, paths: &[PathBuf]) -> Vec<LibraryRef> {
    add::plan_paths(dirs, inst, paths, &mut NoProgress).unwrap().items.into_iter().map(|i| i.entry).collect()
}
/// The player said yes to every ask.
const YES: RemoveOptions = RemoveOptions { by_hand: true, skill_costs: true };
fn kiln(folder: &str) -> ModTarget {
    ModTarget { kind: Some(ModKind::Kiln), folder: folder.into() }
}
fn ids(server: &ServerInstance) -> Vec<String> {
    let mut v: Vec<String> = control::mods(server).unwrap().into_iter().map(|m| format!("{}:{}", m.folder, m.enabled)).collect();
    v.sort();
    v
}

#[test]
fn a_removed_mod_goes_into_the_launchers_backups_its_settings_stay_and_undo_puts_it_back() {
    let t = tmp("remove");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    let owl = import(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.0.0", "both")]);
    add::add(&dirs, &inst, &owl, &mut NoProgress).unwrap();
    // a mod the owner put there by hand (switched off), and both mods' settings and data
    put(&server, "kiln/mods/Stray/kiln.mod.json", &manifest("stray", "0.1.0", "server"));
    put(&server, "kiln/mods/Stray/M.dll", b"by hand");
    put(&server, "kiln/mods/Stray/.disabled", b"");
    put(&server, "kiln/config/night-owl.json", b"{\"dark\":true}");
    put(&server, "kiln/data/night-owl/state.bin", b"data");
    assert_eq!(ids(&inst), ["Stray:false", "night-owl:true"]);

    // a copy put there by hand goes only on the player's yes
    let e = manage::remove(&dirs, &inst, &[kiln("night-owl"), kiln("Stray")], RemoveOptions::default(), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["byHand"], serde_json::json!(["stray mod"]), "{e:?}");
    assert!(server.join("kiln/mods/night-owl").is_dir() && server.join("kiln/mods/Stray").is_dir(), "nothing changes before the yes");
    let r = manage::remove(&dirs, &inst, &[kiln("night-owl"), kiln("Stray")], YES, &mut NoProgress).unwrap();
    let name = r.backup.clone().expect("a backup");
    assert!(name.starts_with("t-"), "{name}");
    let dir = dirs.backups().join("server-mods").join(&name);
    assert_eq!(r.backup_dir.as_deref(), Some(dir.as_path()));
    assert_eq!(r.removed.iter().map(|m| (m.path.as_str(), m.id.as_str(), m.by_hand, m.enabled)).collect::<Vec<_>>(),
        [("kiln/mods/night-owl", "night-owl", false, true), ("kiln/mods/Stray", "stray", true, false)]);
    assert!(r.mods.is_empty(), "{:#?}", r.mods);
    assert!(!server.join("kiln/mods/night-owl").exists() && !server.join("kiln/mods/Stray").exists());
    // never a plain delete: both are whole in the backup, the launcher's marker too
    assert_eq!(std::fs::read(dir.join("files/kiln/mods/Stray/M.dll")).unwrap(), b"by hand");
    assert!(dir.join("files/kiln/mods/night-owl/.kiln-source.json").is_file());
    assert!(dir.join("backup.json").is_file());
    // the mod's settings and data stay on the server
    assert_eq!(std::fs::read(server.join("kiln/config/night-owl.json")).unwrap(), b"{\"dark\":true}");
    assert!(server.join("kiln/data/night-owl/state.bin").is_file());
    let listed = manage::backups(&dirs, "t").unwrap();
    assert_eq!(listed.iter().map(|b| (b.name.as_str(), b.what.as_str(), b.mods.len())).collect::<Vec<_>>(), [(name.as_str(), "remove", 2)]);

    // Undo: both back as they were (the one that was off stays off), the backup gone
    let u = manage::undo(&dirs, &inst, &name, &mut NoProgress).unwrap();
    assert_eq!(u.restored.len(), 2, "{u:#?}");
    assert_eq!(ids(&inst), ["Stray:false", "night-owl:true"]);
    assert_eq!(control::mods(&inst).unwrap().iter().find(|m| m.id == "night-owl").unwrap().source.as_ref(), Some(&owl[0]),
        "the launcher's copy is the launcher's again");
    assert!(!dir.exists());
    assert_eq!(manage::undo(&dirs, &inst, &name, &mut NoProgress).unwrap_err().code, ErrorCode::NotFound);
    // a name that is not this server's backup is refused
    assert_eq!(manage::undo(&dirs, &inst, "other-20261206", &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument);
    assert_eq!(manage::undo(&dirs, &inst, "t-../../x", &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument);

    // a mod put back on the server since stays, and the backup keeps its copy
    let r = manage::remove(&dirs, &inst, &[kiln("Stray")], YES, &mut NoProgress).unwrap();
    put(&server, "kiln/mods/Stray/kiln.mod.json", &manifest("stray", "0.2.0", "server"));
    let u = manage::undo(&dirs, &inst, r.backup.as_deref().unwrap(), &mut NoProgress).unwrap();
    assert!(u.restored.is_empty() && u.notes.iter().any(|n| n.contains("on the server again")), "{u:#?}");
    assert!(dirs.backups().join("server-mods").join(r.backup.unwrap()).join("files/kiln/mods/Stray/M.dll").is_file());
    // nothing to remove, or a mod that is not there: nothing changes
    assert_eq!(manage::remove(&dirs, &inst, &[], YES, &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument);
    assert_eq!(manage::remove(&dirs, &inst, &[kiln("night-owl"), kiln("gone")], YES, &mut NoProgress).unwrap_err().code, ErrorCode::NotFound);
    assert!(server.join("kiln/mods/night-owl").is_dir());
    assert_eq!(manage::remove(&dirs, &inst, &[kiln("../night-owl")], YES, &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument);
}

#[test]
fn kiln_admin_and_the_files_kilns_receipt_lists_are_never_removed_or_switched_off() {
    let t = tmp("admin");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    put(&server, "kiln/mods/Kiln.Admin/kiln.mod.json", &manifest("kiln-admin", "0.2.0", "server"));
    put(&server, "kiln/mods/kiln-network/kiln.mod.json", &manifest("kiln-network", "0.2.0", "both"));
    put(&server, "kiln/.install.json", br#"{"format":1,"installId":"t","installed":"2026-12-06T00:00:00Z","runtime":{"version":"0.2.0-dev.32.25","components":["runtime"]},"side":"server","files":[{"path":"kiln/mods/kiln-network/kiln.mod.json","sha256":"00","size":1}]}"#);
    put(&server, "kiln/mods/night-owl/kiln.mod.json", &manifest("night-owl", "1.0.0", "both"));

    let e = manage::remove(&dirs, &inst, &[kiln("night-owl"), kiln("Kiln.Admin")], YES, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert!(e.message.contains("Kiln.Admin can't be removed") && e.message.contains("part of Kiln"), "{}", e.message);
    assert!(server.join("kiln/mods/night-owl").is_dir(), "a refused list changes nothing");
    let e = control::set_enabled(&inst, "Kiln.Admin", false).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert!(e.message.contains("can't be switched off"), "{}", e.message);
    assert!(!server.join("kiln/mods/Kiln.Admin/.disabled").exists());
    let e = control::remove_folder(&dirs, &inst, "Kiln.Admin", &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    let e = manage::remove(&dirs, &inst, &[kiln("kiln-network")], YES, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused);
    assert!(e.message.contains("part of Kiln"), "{}", e.message);
    assert!(server.join("kiln/mods/kiln-network").is_dir() && server.join("kiln/mods/Kiln.Admin").is_dir());
    assert!(!dirs.backups().join("server-mods").exists() || std::fs::read_dir(dirs.backups().join("server-mods")).unwrap().next().is_none());

    // nor replaced from the Library (a copy of Kiln.Admin or of a file Kiln's receipt lists imported there): an add
    // that would put Kiln's own copy into the backups is refused, whatever the yes (dev.32.25 review)
    let refs = import(&dirs, &inst, &[kiln_mod(&t.0, "kiln-admin", "9.9.9", "server"), kiln_mod(&t.0, "kiln-network", "9.9.9", "both")]);
    for item in add::plan_refs(&dirs, &server, &refs, false).unwrap() {
        assert_eq!(item.action, AddAction::Refused, "{item:#?}");
        assert!(item.reason.as_deref().unwrap_or("").contains("part of Kiln"), "{item:#?}");
    }
    let opts = AddOptions { replace_by_hand: true, changes_characters: true };
    assert_eq!(add::add_with(&dirs, &inst, &refs, opts, &mut NoProgress).unwrap_err().code, ErrorCode::Refused);
    assert!(server.join("kiln/mods/Kiln.Admin/kiln.mod.json").is_file() && server.join("kiln/mods/kiln-network/kiln.mod.json").is_file());
    assert!(!server.join("kiln/mods/kiln-admin").exists());
    assert!(!dirs.backups().join("server-mods").exists() || std::fs::read_dir(dirs.backups().join("server-mods")).unwrap().next().is_none());
}

#[test]
fn a_removed_mods_staged_update_rollback_and_kept_version_end_with_it_so_the_next_start_does_not_bring_it_back() {
    let t = tmp("staged");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    put(&server, "kiln/mods/night-owl/kiln.mod.json", &manifest("night-owl", "1.0.0", "both"));
    let staged = server.join("kiln/staged");
    put(&staged, "mods/night-owl/staged.json", br#"{"format":1,"kind":"mod","folder":"night-owl","id":"night-owl","version":"1.1.0","from":"1.0.0"}"#);
    put(&staged, "mods/night-owl/files/M.dll", b"1.1.0");
    put(&staged, "previous/mods/night-owl/kept.json", br#"{"format":1,"version":"0.9.0"}"#);
    put(&staged, "rollback/mod.night-owl.json", b"{}");
    put(&staged, "probation/mod.night-owl.json", br#"{"state":"pending"}"#);
    put(&staged, "attempts/mod.night-owl", b"1");
    // a staged switch to a .kiln package of the same id (admin-staged-kiln: unit mod.night-owl.kiln) would install it
    // again; another mod's staged update stays
    put(&staged, "mods/night-owl.kiln/staged.json", br#"{"format":1,"kind":"mod","package":true,"folder":"night-owl.kiln","id":"night-owl","version":"1.2.0"}"#);
    put(&staged, "mods/lamp/staged.json", br#"{"format":1,"kind":"mod","folder":"lamp","id":"lamp","version":"2.0.0"}"#);

    let r = manage::remove(&dirs, &inst, &[kiln("night-owl")], YES, &mut NoProgress).unwrap();
    for gone in ["mods/night-owl", "previous/mods/night-owl", "rollback/mod.night-owl.json", "probation/mod.night-owl.json",
                 "attempts/mod.night-owl", "mods/night-owl.kiln"] {
        assert!(!staged.join(gone).exists(), "{gone} is still staged");
    }
    assert!(staged.join("mods/lamp/staged.json").is_file(), "another mod's staged update stays");
    assert!(r.notes.iter().any(|n| n.contains("staged update") && n.contains("1.1.0")), "{:#?}", r.notes);
    assert!(r.notes.iter().any(|n| n.contains("rollback")), "{:#?}", r.notes);
    let dir = r.backup_dir.clone().unwrap();
    assert!(dir.join("files/kiln/staged/mods/night-owl/files/M.dll").is_file(), "the staged state is in the backup");
    // Undo puts the mod and its staged state back
    manage::undo(&dirs, &inst, r.backup.as_deref().unwrap(), &mut NoProgress).unwrap();
    for back in ["mods/night-owl/staged.json", "previous/mods/night-owl/kept.json", "rollback/mod.night-owl.json", "mods/night-owl.kiln/staged.json"] {
        assert!(staged.join(back).is_file(), "{back} is not back");
    }
    assert!(server.join("kiln/mods/night-owl/kiln.mod.json").is_file());

    // a staged change the last start left open: Kiln finishes it at the next start first
    put(&staged, "tx/mod.night-owl/journal.json", b"{}");
    let e = manage::remove(&dirs, &inst, &[kiln("night-owl")], YES, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Conflict);
    assert!(e.message.contains("interrupted"), "{}", e.message);
    assert!(server.join("kiln/mods/night-owl").is_dir() && staged.join("mods/night-owl/staged.json").is_file());
}

#[test]
fn a_copy_put_there_by_hand_is_replaced_only_on_the_players_yes_and_goes_into_the_backups() {
    let t = tmp("by-hand");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    // night-owl in its own folder name, switched off, put there by hand; and a copy in the place itself
    put(&server, "kiln/mods/NightOwl/kiln.mod.json", &manifest("night-owl", "0.8.0", "both"));
    put(&server, "kiln/mods/NightOwl/.disabled", b"");
    put(&server, "kiln/mods/lamp/kiln.mod.json", &manifest("lamp", "0.5.0", "both"));
    put(&server, "kiln/mods/lamp/M.dll", b"lamp by hand");
    let refs = import(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.0.0", "both"), kiln_mod(&t.0, "lamp", "1.0.0", "both")]);

    let plan = add::plan_refs(&dirs, &server, &refs, false).unwrap();
    let owl = plan.iter().find(|i| i.entry.id == "night-owl").unwrap();
    assert_eq!((owl.action, owl.by_hand, owl.stays_off, owl.also_replaces.as_slice(), owl.replaces.as_deref()),
        (AddAction::Update, true, true, ["kiln/mods/NightOwl".to_string()].as_slice(), Some("0.8.0")), "{owl:#?}");
    let lamp = plan.iter().find(|i| i.entry.id == "lamp").unwrap();
    assert_eq!((lamp.action, lamp.by_hand, lamp.replaces.as_deref(), lamp.to.as_deref()),
        (AddAction::Update, true, Some("0.5.0"), Some("kiln/mods/lamp")), "{lamp:#?}");
    // without the yes: refused as a whole, with the names, and nothing changes
    let e = add::add(&dirs, &inst, &refs, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired);
    assert!(e.message.contains("by hand"), "{}", e.message);
    assert_eq!(e.detail.as_ref().and_then(|d| d.get("byHand")).and_then(|b| b.as_array()).map(Vec::len), Some(2), "{e:?}");
    assert_eq!(std::fs::read(server.join("kiln/mods/lamp/M.dll")).unwrap(), b"lamp by hand");
    // with it: the old copies go into one backup, the new ones are the launcher's, and night-owl stays off
    let done = add::add_with(&dirs, &inst, &refs, AddOptions { replace_by_hand: true, ..Default::default() }, &mut NoProgress).unwrap();
    let backup = dirs.backups().join("server-mods").join(done.backup.as_deref().expect("a backup"));
    assert_eq!(std::fs::read(backup.join("files/kiln/mods/lamp/M.dll")).unwrap(), b"lamp by hand");
    assert!(backup.join("files/kiln/mods/NightOwl/kiln.mod.json").is_file());
    assert_eq!(ids(&inst), ["lamp:true", "night-owl:false"]);
    assert!(control::mods(&inst).unwrap().iter().all(|m| m.source.is_some()), "both are the launcher's now");
    assert_eq!(manage::backups(&dirs, "t").unwrap()[0].what, "replace");

    // a folder of another mod with the same name is still not the launcher's to replace
    put(&server, "kiln/mods/glow/kiln.mod.json", &manifest("not-glow", "1.0.0", "both"));
    let glow = import(&dirs, &inst, &[kiln_mod(&t.0, "glow", "1.0.0", "both")]);
    let p = add::plan_refs(&dirs, &server, &glow, false).unwrap();
    assert_eq!(p[0].action, AddAction::Refused, "{p:#?}");
    assert!(p[0].reason.as_deref().unwrap().contains("by hand"), "{p:#?}");
}

#[test]
fn match_a_profile_plans_adds_updates_and_removals_of_the_servers_mods_only() {
    let t = tmp("match");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    let old = import(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "0.9.0", "both"), kiln_mod(&t.0, "stray", "1.0.0", "both")]);
    add::add(&dirs, &inst, &old, &mut NoProgress).unwrap();
    put(&server, "kiln/mods/Warden/kiln.mod.json", &manifest("warden", "1.0.0", "server"));
    put(&server, "kiln/mods/kiln-admin/kiln.mod.json", &manifest("kiln-admin", "0.2.0", "server"));
    put(&server, "kiln/mods/lamp/kiln.mod.json", &manifest("lamp", "1.0.0", "both"));
    let new = import(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.0.0", "both"), kiln_mod(&t.0, "glow", "1.0.0", "both"),
        kiln_mod(&t.0, "hud", "1.0.0", "client"), kiln_mod(&t.0, "lamp", "1.0.0", "both")]);
    let mut p = profile::create(&dirs, "Friday night", None).unwrap();
    let pm = |r: &LibraryRef, enabled: bool| ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled };
    let by = |id: &str| new.iter().find(|r| r.id == id).unwrap();
    p.mods.kiln = vec![pm(by("night-owl"), true), pm(by("glow"), true), pm(by("hud"), true), pm(by("lamp"), false)];
    let p = profile::save(&dirs, &p).unwrap();

    let plan = manage::match_plan(&dirs, &inst, &p.id).unwrap();
    assert_eq!(plan.profile, "Friday night");
    let adds: Vec<(&str, AddAction)> = plan.add.iter().map(|i| (i.entry.id.as_str(), i.action)).collect();
    assert_eq!(adds, [("night-owl", AddAction::Update), ("glow", AddAction::New)], "{plan:#?}");
    assert_eq!(plan.not_needed.iter().map(|i| i.entry.id.as_str()).collect::<Vec<_>>(), ["hud"], "client-only: not needed on a server");
    let mut removals: Vec<(&str, bool, bool, bool)> = plan.remove.iter().map(|m| (m.id.as_str(), m.by_hand, m.server_only, m.off_in_profile)).collect();
    removals.sort();
    // Kiln.Admin is never a removal; a server-only mod is marked (players' profiles rarely have it)
    assert_eq!(removals, [("lamp", true, false, true), ("stray", false, false, false), ("warden", true, true, false)], "{plan:#?}");
    // nothing changed yet
    assert_eq!(ids(&inst).len(), 5);

    // the page applies it: the removals (one backup), then the install
    let targets: Vec<ModTarget> = plan.remove.iter().map(|m| ModTarget { kind: Some(m.kind), folder: m.folder.clone() }).collect();
    manage::remove(&dirs, &inst, &targets, YES, &mut NoProgress).unwrap();
    let refs: Vec<LibraryRef> = plan.add.iter().map(|i| i.entry.clone()).collect();
    add::add(&dirs, &inst, &refs, &mut NoProgress).unwrap();
    assert_eq!(ids(&inst), ["glow:true", "kiln-admin:true", "night-owl:true"]);
    let again = manage::match_plan(&dirs, &inst, &p.id).unwrap();
    assert!(again.add.is_empty() && again.remove.is_empty(), "{again:#?}");
    assert_eq!(again.same.len(), 2);
}

#[cfg(feature = "zip")]
mod packages {
    use super::*;
    use std::io::Write;

    fn package(path: &Path, id: &str, version: &str) {
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        let mut z = zip::ZipWriter::new(std::fs::File::create(path).unwrap());
        for (name, data) in [("kiln.mod.json", manifest(id, version, "both")), ("M.dll".into(), format!("{id} {version}").into_bytes())]
            .iter().map(|(n, d)| (n.to_string(), d.clone()))
        {
            z.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
            z.write_all(&data).unwrap();
        }
        z.finish().unwrap();
    }

    #[test]
    fn kiln_packages_are_listed_removed_put_back_and_replace_a_folder_of_their_id_so_the_id_is_there_once() {
        let t = tmp("packages");
        let dirs = DataDirs::at(t.0.join("data"));
        let server = t.0.join("server");
        let inst = instance(&server);
        // night-owl as a folder put there by hand (switched off) and a .kiln the owner added too: the folder wins in Kiln
        put(&server, "kiln/mods/night-owl/kiln.mod.json", &manifest("night-owl", "0.9.0", "both"));
        put(&server, "kiln/mods/night-owl/.disabled", b"");
        package(&server.join("kiln/mods/night-owl.kiln"), "night-owl", "0.9.5");
        // a switched-off package
        std::fs::create_dir_all(server.join("kiln/disabled/kiln")).unwrap();
        package(&server.join("kiln/disabled/kiln/lamp.kiln"), "lamp", "1.0.0");
        let rows = control::mods(&inst).unwrap();
        let pkg = rows.iter().find(|m| m.folder == "night-owl.kiln").unwrap();
        assert!(pkg.folder_conflict && pkg.enabled, "{pkg:#?}");
        assert_eq!(pkg.name.as_deref(), Some("night-owl mod"));
        assert!(rows.iter().any(|m| m.folder == "lamp.kiln" && !m.enabled), "{rows:#?}");

        // a switched-off package: removed from kiln/disabled/kiln and put back there
        let r = manage::remove(&dirs, &inst, &[kiln("lamp.kiln")], YES, &mut NoProgress).unwrap();
        assert_eq!(r.removed[0].path, "kiln/disabled/kiln/lamp.kiln");
        assert!(!server.join("kiln/disabled/kiln/lamp.kiln").exists());
        manage::undo(&dirs, &inst, r.backup.as_deref().unwrap(), &mut NoProgress).unwrap();
        assert!(server.join("kiln/disabled/kiln/lamp.kiln").is_file());

        // the Library's package of night-owl replaces both copies (on the player's yes: the folder was put there by
        // hand), off as Kiln has it now (the folder decides)
        let src = t.0.join("src/night-owl.kiln");
        package(&src, "night-owl", "1.0.0");
        let refs = import(&dirs, &inst, &[src]);
        let plan = add::plan_refs(&dirs, &server, &refs, false).unwrap();
        assert_eq!((plan[0].action, plan[0].by_hand, plan[0].stays_off), (AddAction::Update, true, true), "{plan:#?}");
        assert_eq!(plan[0].also_replaces, ["kiln/mods/night-owl"], "{plan:#?}");
        let done = add::add_with(&dirs, &inst, &refs, AddOptions { replace_by_hand: true, ..Default::default() }, &mut NoProgress).unwrap();
        assert!(done.backup.is_some());
        assert!(!server.join("kiln/mods/night-owl").exists() && !server.join("kiln/mods/night-owl.kiln").exists());
        assert!(server.join("kiln/disabled/kiln/night-owl.kiln").is_file(), "the id is there once, off");
        let rows = control::mods(&inst).unwrap();
        assert_eq!(rows.iter().filter(|m| m.id == "night-owl").count(), 1, "{rows:#?}");
        assert!(rows.iter().all(|m| !m.folder_conflict));
    }

    /// free-airborne-architect as a `.kiln` (its content/skills.json inside, never extracted): listed with its skill
    /// costs, and removing or switching it off asks first, on or off.
    #[test]
    fn a_kiln_package_that_changes_skill_costs_asks_before_it_comes_off_or_goes_out() {
        let t = tmp("package-costs");
        let dirs = DataDirs::at(t.0.join("data"));
        let server = t.0.join("server");
        let inst = instance(&server);
        let path = server.join("kiln/mods/free-airborne-architect.kiln");
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        let mut z = zip::ZipWriter::new(std::fs::File::create(&path).unwrap());
        for (name, data) in [
            ("kiln.mod.json", &br#"{ "id": "free-airborne-architect", "name": "Free Airborne Architect", "version": "1.0.0", "apiVersion": "0.2", "side": "server", "clients": "none" }"#[..]),
            ("content/skills.json", &br#"{ "format": 1,
  "skills": { "0x4475e8dd": { "costs": 0 } } }"#[..]),
        ] {
            z.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
            z.write_all(data).unwrap();
        }
        z.finish().unwrap();
        let row = control::mods(&inst).unwrap().into_iter().find(|m| m.folder == "free-airborne-architect.kiln").unwrap();
        assert_eq!(row.effects.skill_costs, ["content/skills.json"], "{row:#?}");

        let e = manage::switch(&inst, "free-airborne-architect.kiln", false, SwitchOptions::default()).unwrap_err();
        assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
        assert!(path.is_file(), "nothing changed before the yes");
        manage::switch(&inst, "free-airborne-architect.kiln", false, SwitchOptions { skill_costs: true, ..Default::default() }).unwrap();
        let off = server.join("kiln/disabled/kiln/free-airborne-architect.kiln");
        assert!(off.is_file() && !path.exists());
        // switched off, it still asks before it comes off
        let e = manage::remove(&dirs, &inst, &[kiln("free-airborne-architect.kiln")], RemoveOptions { by_hand: true, skill_costs: false }, &mut NoProgress).unwrap_err();
        assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
        assert_eq!(e.detail.as_ref().unwrap()["skillCosts"][0]["where"], serde_json::json!(["content/skills.json"]));
        assert!(off.is_file());
    }
}

/// Switching a mod off is removing it for the game at the next join (owner's server, 12-06): the switch asks on the
/// files themselves, so a page whose list is older than them still asks. Switching on a mod that changes characters
/// when players join asks too; a switch the other way, or one that changes nothing, does not.
#[test]
fn the_switch_asks_on_the_files_before_a_mod_that_changes_skill_costs_goes_out_or_one_that_changes_characters_comes_on() {
    let t = tmp("switch");
    let server = t.0.join("server");
    let inst = instance(&server);
    let faa = server.join("kiln/mods/free-airborne-architect");
    put(&faa, "kiln.mod.json", br#"{ "id": "free-airborne-architect", "name": "Free Airborne Architect", "version": "1.0.0", "apiVersion": "0.2", "side": "server", "clients": "none" }"#);
    put(&faa, "content/skills.json", br#"{ "format": 1, "skills": { "0x4475e8dd": { "costs": 0 } } }"#);
    let kf = server.join("kiln/mods/kiln-kindred-flame");
    put(&kf, "kiln.mod.json", &manifest("kiln-kindred-flame", "0.4.0", "server"));
    put(&kf, ".disabled", b"");

    let e = manage::switch(&inst, "free-airborne-architect", false, SwitchOptions::default()).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert!(e.message.contains("whole tree reset by the game when they next join"), "{}", e.message);
    let d = e.detail.as_ref().unwrap();
    assert_eq!(d["skillCosts"][0]["id"], "free-airborne-architect");
    assert_eq!(d["skillCosts"][0]["where"], serde_json::json!(["content/skills.json"]));
    assert!(!faa.join(".disabled").exists(), "nothing changed before the yes");
    // a yes to the other ask is not a yes to this one
    assert!(manage::switch(&inst, "free-airborne-architect", false, SwitchOptions { changes_characters: true, ..Default::default() }).is_err());
    manage::switch(&inst, "free-airborne-architect", false, SwitchOptions { skill_costs: true, ..Default::default() }).unwrap();
    assert!(faa.join(".disabled").exists());
    // on again, or off when it is off already: nothing to ask
    manage::switch(&inst, "free-airborne-architect", true, SwitchOptions::default()).unwrap();
    assert!(!faa.join(".disabled").exists());

    let e = manage::switch(&inst, "kiln-kindred-flame", true, SwitchOptions::default()).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["changesCharacters"][0]["id"], "kiln-kindred-flame");
    assert!(kf.join(".disabled").exists(), "nothing changed before the yes");
    manage::switch(&inst, "kiln-kindred-flame", false, SwitchOptions::default()).unwrap();
    manage::switch(&inst, "kiln-kindred-flame", true, SwitchOptions { changes_characters: true, ..Default::default() }).unwrap();
    assert!(!kf.join(".disabled").exists());
    // Kiln.Admin is still refused, whatever the yes
    put(&server, "kiln/mods/kiln-admin/kiln.mod.json", &manifest("kiln-admin", "0.2.0", "server"));
    assert_eq!(manage::switch(&inst, "kiln-admin", false, SwitchOptions { skill_costs: true, changes_characters: true }).unwrap_err().code, ErrorCode::Refused);
}

/// A mod says itself that it changes characters or the world when players join (manifest `"joinEffects"`, 0.2.0-dev.32.27):
/// the asks carry its own words, its other languages and whether it is only the world, whatever its id; the built-in list
/// (Kindred Flame) stays for mods whose manifest has no such field.
#[test]
fn a_mod_that_declares_join_effects_asks_in_its_own_words_before_it_goes_in_or_comes_on() {
    let t = tmp("join-effects");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    let song = kiln_mod(&t.0, "ward-song", "1.0.0", "server");
    put(&song, "kiln.mod.json", br#"{ "id": "ward-song", "name": "Ward Song", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "server", "clients": "none",
        "joinEffects": { "changes": ["characters", "world"], "description": { "en": "Sings a ward onto every joining character.", "de": "Singt jedem Charakter einen Schutz zu." } } }"#);
    let tide = kiln_mod(&t.0, "tide-clock", "1.0.0", "server");
    put(&tide, "kiln.mod.json", br#"{ "id": "tide-clock", "name": "Tide Clock", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "server", "clients": "none",
        "joinEffects": { "changes": ["world"], "description": "Sets the tide for each player who joins." } }"#);
    let plain = kiln_mod(&t.0, "night-owl", "1.0.0", "server");
    let refs = import(&dirs, &inst, &[song, tide, plain]);

    // the plan says it before anything is added
    let plan = add::plan_refs(&dirs, &server, &refs, false).unwrap();
    let fx = |id: &str| plan.iter().find(|i| i.entry.id == id).unwrap().effects.clone();
    assert_eq!(fx("ward-song").changes_characters.as_deref(), Some("Sings a ward onto every joining character."));
    assert_eq!(fx("ward-song").changes_characters_in.get("de").map(String::as_str), Some("Singt jedem Charakter einen Schutz zu."));
    assert!(!fx("ward-song").changes_world_only && fx("tide-clock").changes_world_only);
    assert!(fx("night-owl").is_empty());

    // adding all three asks about the two that declare it, with their words; nothing goes in before the yes
    let e = add::add(&dirs, &inst, &refs, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    let asked = e.detail.as_ref().unwrap()["changesCharacters"].as_array().unwrap().clone();
    let item = |id: &str| asked.iter().find(|c| c["id"] == id).unwrap_or_else(|| panic!("{id} not asked: {asked:#?}")).clone();
    assert_eq!(asked.len(), 2, "{asked:#?}");
    assert_eq!(item("ward-song")["what"], "Sings a ward onto every joining character.");
    assert_eq!(item("ward-song")["whatIn"]["de"], "Singt jedem Charakter einen Schutz zu.");
    assert!(item("ward-song").get("world").is_none());
    assert_eq!(item("tide-clock")["world"], true);
    assert!(e.message.contains("Tide Clock changes the world when players join: Sets the tide for each player who joins."), "{}", e.message);
    assert!(e.message.contains("Ward Song changes characters when players join: Sings a ward"), "{}", e.message);
    assert!(!server.join("kiln/mods/ward-song").exists());
    add::add_with(&dirs, &inst, &refs, AddOptions { changes_characters: true, ..Default::default() }, &mut NoProgress).unwrap();

    // the Mods page lists them with it, and a switch off and on asks again on the files
    let rows = control::mods(&inst).unwrap();
    assert!(rows.iter().find(|m| m.id == "tide-clock").unwrap().effects.changes_world_only);
    assert!(rows.iter().find(|m| m.id == "night-owl").unwrap().effects.is_empty());
    manage::switch(&inst, "tide-clock", false, SwitchOptions::default()).unwrap();
    let e = manage::switch(&inst, "tide-clock", true, SwitchOptions::default()).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    let d = &e.detail.as_ref().unwrap()["changesCharacters"][0];
    assert_eq!((d["id"].as_str(), d["what"].as_str(), d["world"].as_bool()), (Some("tide-clock"), Some("Sets the tide for each player who joins."), Some(true)), "{d}");
    manage::switch(&inst, "tide-clock", true, SwitchOptions { changes_characters: true, ..Default::default() }).unwrap();
    // a mod without the field asks nothing
    manage::switch(&inst, "night-owl", false, SwitchOptions::default()).unwrap();
    manage::switch(&inst, "night-owl", true, SwitchOptions::default()).unwrap();
}

/// A removal that stops part way (a mod folder that can't move) keeps the record of what went into its backup, so Undo
/// puts back the staged update it took off the server.
#[cfg(unix)]
#[test]
fn a_removal_that_stops_part_way_keeps_its_record_and_undo_puts_kilns_staged_state_back() {
    use std::os::unix::fs::PermissionsExt;
    let t = tmp("partway");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    put(&server, "kiln/mods/night-owl/kiln.mod.json", &manifest("night-owl", "1.0.0", "both"));
    let staged = server.join("kiln/staged");
    put(&staged, "mods/night-owl/staged.json", br#"{"format":1,"kind":"mod","folder":"night-owl","id":"night-owl","version":"1.1.0","from":"1.0.0"}"#);
    let mods = server.join("kiln/mods");
    std::fs::set_permissions(&mods, std::fs::Permissions::from_mode(0o555)).unwrap();
    let e = manage::remove(&dirs, &inst, &[kiln("night-owl")], YES, &mut NoProgress);
    std::fs::set_permissions(&mods, std::fs::Permissions::from_mode(0o755)).unwrap();
    let e = e.unwrap_err();
    assert!(server.join("kiln/mods/night-owl").is_dir(), "the mod stayed");
    let backup = e.detail.as_ref().and_then(|d| d["backup"].as_str()).expect("the error names the backup").to_string();
    manage::undo(&dirs, &inst, &backup, &mut NoProgress).unwrap();
    assert!(staged.join("mods/night-owl/staged.json").is_file(), "the staged update is back");
}

/// Undo puts Kiln's staged state of a mod back only where nothing took its place since; what it can't put back stays in
/// the backup (a kept earlier version is a whole copy of the mod), never deleted with it.
#[test]
fn undo_keeps_kilns_staged_state_in_the_backup_when_its_place_is_taken_again() {
    let t = tmp("taken");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    put(&server, "kiln/mods/night-owl/kiln.mod.json", &manifest("night-owl", "1.0.0", "both"));
    let staged = server.join("kiln/staged");
    put(&staged, "previous/mods/night-owl/kept.json", br#"{"format":1,"version":"0.9.0"}"#);
    put(&staged, "previous/mods/night-owl/files/M.dll", b"0.9.0");
    let r = manage::remove(&dirs, &inst, &[kiln("night-owl")], YES, &mut NoProgress).unwrap();
    let dir = r.backup_dir.clone().unwrap();
    // since then Kiln kept another version of it
    put(&staged, "previous/mods/night-owl/kept.json", br#"{"format":1,"version":"1.0.0"}"#);
    let u = manage::undo(&dirs, &inst, r.backup.as_deref().unwrap(), &mut NoProgress).unwrap();
    assert!(server.join("kiln/mods/night-owl/kiln.mod.json").is_file(), "the mod is back");
    assert!(dir.join("files/kiln/staged/previous/mods/night-owl/files/M.dll").is_file(), "the earlier version stays in the backup");
    assert!(!u.notes.is_empty(), "the player is told: {u:#?}");
    assert_eq!(manage::backups(&dirs, "t").unwrap().len(), 1);
}

/// The owner's server, 12-06: free-airborne-architect (a data pack making Airborne Architect free) was removed, and both
/// players' talent trees were reset by the game at their next join. And Kindred Flame writes into every character that
/// joins. Both ask first, wherever the change comes from (a drag, Remove, Match a profile).
#[test]
fn removing_a_mod_that_changes_skill_costs_and_adding_one_that_changes_characters_ask_first() {
    let t = tmp("effects");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    // free-airborne-architect as it ships; a skills registry edit of cost; code that sets PlayerRules.SkillCost; and a
    // mod that changes nothing of the kind
    let faa = t.0.join("src/free-airborne-architect");
    put(&faa, "kiln.mod.json", br#"{ "id": "free-airborne-architect", "name": "Free Airborne Architect", "version": "1.0.0", "apiVersion": "0.2", "side": "both", "clients": "kiln" }"#);
    put(&faa, "content/airborne-architect.json", br#"{ "format": 1, "skills": { "0x4475e8dd": { "costs": 0 } } }"#);
    let cheap = kiln_mod(&t.0, "cheap-actives", "1.0.0", "both");
    put(&cheap, "content/costs.jsonc", b"{\n  // every active node one point less\n  \"registry\": { \"alter\": [ { \"registry\": \"skills\", \"select\": { \"id\": \"*\", \"has\": [\"active\"] }, \"field\": \"cost\", \"op\": { \"add\": -1, \"min\": 0 } } ] }\n}");
    let rules = kiln_mod(&t.0, "half-price", "1.0.0", "both");
    put(&rules, "M.dll", b"MZ\0\0 metadata: PlayerRules set_SkillCost get_SkillCost");
    let plain = kiln_mod(&t.0, "night-owl", "1.0.0", "both");
    put(&plain, "content/items.json", br#"{ "items": { "Torch": { "costs": 1 } } }"#);
    let refs = import(&dirs, &inst, &[faa, cheap, rules, plain]);
    add::add(&dirs, &inst, &refs, &mut NoProgress).unwrap();
    let rows = control::mods(&inst).unwrap();
    let costs = |id: &str| rows.iter().find(|m| m.id == id).unwrap().effects.skill_costs.clone();
    assert_eq!(costs("free-airborne-architect"), ["content/airborne-architect.json"]);
    assert_eq!(costs("cheap-actives"), ["content/costs.jsonc"]);
    assert_eq!(costs("half-price"), ["M.dll (PlayerRules.SkillCost)"]);
    assert!(costs("night-owl").is_empty());

    // removing them warns first, with the reason; nothing changes before the yes, and the yes to copies put there by
    // hand is not a yes to this
    let all = [kiln("free-airborne-architect"), kiln("cheap-actives"), kiln("half-price"), kiln("night-owl")];
    for opts in [RemoveOptions::default(), RemoveOptions { by_hand: true, skill_costs: false }] {
        let e = manage::remove(&dirs, &inst, &all, opts, &mut NoProgress).unwrap_err();
        assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
        assert!(e.message.contains("whole tree reset by the game when they next join"), "{}", e.message);
        let asked: Vec<&str> = e.detail.as_ref().unwrap()["skillCosts"].as_array().unwrap().iter().map(|c| c["id"].as_str().unwrap()).collect();
        assert_eq!(asked, ["free-airborne-architect", "cheap-actives", "half-price"]);
        assert_eq!(e.detail.as_ref().unwrap()["skillCosts"][0]["where"], serde_json::json!(["content/airborne-architect.json"]));
    }
    assert_eq!(control::mods(&inst).unwrap().len(), 4);
    // a mod without them goes without an ask
    manage::remove(&dirs, &inst, &[kiln("night-owl")], RemoveOptions::default(), &mut NoProgress).unwrap();
    manage::remove(&dirs, &inst, &all[..1], RemoveOptions { by_hand: false, skill_costs: true }, &mut NoProgress).unwrap();
    assert!(!server.join("kiln/mods/free-airborne-architect").exists());

    // Kindred Flame changes characters when players join: the plan says what it does, and it goes in on the yes only
    let flame = kiln_mod(&t.0, "kiln-kindred-flame", "0.2.0", "server");
    let kf = import(&dirs, &inst, &[flame]);
    let plan = add::plan_refs(&dirs, &server, &kf, false).unwrap();
    let what = plan[0].effects.changes_characters.clone().expect("Kindred Flame changes characters");
    assert!(what.contains("every character that joins"), "{what}");
    let e = add::add(&dirs, &inst, &kf, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
    assert_eq!(e.detail.as_ref().unwrap()["changesCharacters"][0]["id"], "kiln-kindred-flame");
    assert!(!server.join("kiln/mods/kiln-kindred-flame").exists());
    add::add_with(&dirs, &inst, &kf, AddOptions { changes_characters: true, ..Default::default() }, &mut NoProgress).unwrap();
    assert!(control::mods(&inst).unwrap().iter().any(|m| m.id == "kiln-kindred-flame" && m.effects.changes_characters.is_some()));

    // Match a profile: both show in its preview (an add that changes characters, a removal that changes skill costs)
    manage::remove(&dirs, &inst, &[kiln("kiln-kindred-flame")], RemoveOptions::default(), &mut NoProgress).unwrap();
    let mut p = profile::create(&dirs, "Co-op", None).unwrap();
    let r = &kf[0];
    p.mods.kiln = vec![ProfileMod { id: r.id.clone(), version: r.version.clone(), hash: r.hash.clone(), enabled: true }];
    let p = profile::save(&dirs, &p).unwrap();
    let plan = manage::match_plan(&dirs, &inst, &p.id).unwrap();
    assert!(plan.add.iter().any(|i| i.entry.id == "kiln-kindred-flame" && i.effects.changes_characters.is_some()), "{plan:#?}");
    let warned: Vec<&str> = plan.remove.iter().filter(|m| !m.effects.skill_costs.is_empty()).map(|m| m.id.as_str()).collect();
    assert_eq!(warned, ["cheap-actives", "half-price"], "{plan:#?}");
}
