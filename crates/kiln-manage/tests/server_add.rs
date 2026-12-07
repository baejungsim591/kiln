//! Drag and drop onto a server's Mods page (kiln_manage::server::add, Genshi's request, Nexus 301): a drop is imported
//! and planned (what goes where, before anything in the server changes), then the confirmed entries go into the
//! server folder where each loader reads them: kiln/mods, kiln/native, kiln/eml/mods, ShroudForge's mods folder,
//! shrouded_engine_tweaks/mods, Enshwick's mods. Client-only mods, other tools' packages and folders put there by hand
//! are refused with the reason; a running server takes Kiln mods at once and refuses what must not change while it runs.
use kiln_manage::ErrorCode;
use kiln_manage::library::{self, LibraryRef};
use kiln_manage::manifest::{Clients, ModKind, RunSide};
use kiln_manage::paths::DataDirs;
use kiln_manage::pe::build_test_dll;
use kiln_manage::server::add::{self, AddAction, LiveApply, ServerAddItem, ServerAddPlan};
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
    let p = std::env::temp_dir().join(format!("km-server-add-{tag}-{}", std::process::id()));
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
fn kiln_mod(root: &Path, id: &str, version: &str, side: &str) -> PathBuf {
    let d = root.join(format!("src/{id}-{version}"));
    put(&d, "kiln.mod.json", format!(r#"{{ "id": "{id}", "version": "{version}", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "{side}", "clients": "mod" }}"#).as_bytes());
    put(&d, "M.dll", format!("{id} {version}").as_bytes());
    d
}
fn native_mod(root: &Path, id: &str, version: &str) -> PathBuf {
    let d = root.join(format!("src/{id}-{version}"));
    put(&d, "native.json", format!(r#"{{ "format": 1, "id": "{id}", "version": "{version}", "side": "both", "dlls": ["{id}.dll"], "phase": "early", "init": "kiln_native_init" }}"#).as_bytes());
    put(&d, &format!("{id}.dll"), &build_test_dll(&["kiln_native_init"], version.as_bytes()));
    d
}
/// One mod of each kind a server folder takes, as their authors ship them.
fn every_kind(root: &Path) -> Vec<PathBuf> {
    // an EML data mod (kiln-eml runs it from kiln/eml/mods)
    put(root, "src/stacks/mod.json", br#"{"id":"stacks","name":"Stacks x10","version":"1.0.0"}"#);
    put(root, "src/stacks/src/mod.lua", b"return {}");
    // a ShroudForge package
    put(root, "src/settings/mod.json", br#"{"id":"settings","name":"Settings","version":"1.0.0"}"#);
    put(root, "src/settings/extended.mod.json", br#"{"schemaVersion":1,"launcher":"SF","enabled":false,"targets":["client","server"],"settings":{}}"#);
    put(root, "src/settings/src/mod.lua", b"return {}");
    // a Shrouded Engine Tweaks mod
    put(root, "src/tweaks/init.lua", b"return {}");
    // an Enshwick Luau mod for servers
    put(root, "src/greeter/pack.toml", b"id = \"you.greeter\"\nversion = \"0.2.0\"\nside = \"server\"\n");
    put(root, "src/greeter/main.luau", b"print('hi')");
    vec![
        kiln_mod(root, "night-owl", "1.0.0", "both"),
        native_mod(root, "fps-unlock", "2.0.0"),
        root.join("src/stacks"), root.join("src/settings"), root.join("src/tweaks"), root.join("src/greeter"),
    ]
}
fn item<'a>(plan: &'a [ServerAddItem], kind: ModKind, id: &str) -> &'a ServerAddItem {
    plan.iter().find(|i| i.entry.kind == kind && i.entry.id == id).unwrap_or_else(|| panic!("{kind:?} {id} not in the plan: {plan:#?}"))
}
fn entries(plan: &ServerAddPlan) -> Vec<LibraryRef> {
    plan.items.iter().filter(|i| i.action != AddAction::Refused).map(|i| i.entry.clone()).collect()
}

#[test]
fn every_kind_goes_where_its_loader_reads_it_on_a_server_after_a_plan_that_changes_nothing() {
    let t = tmp("kinds");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    let plan = add::plan_paths(&dirs, &inst, &every_kind(&t.0), &mut NoProgress).unwrap();
    assert!(!plan.running && plan.skipped.is_empty(), "{plan:#?}");
    let want = [
        (ModKind::Kiln, "night-owl", "kiln/mods/night-owl"),
        (ModKind::Native, "fps-unlock", "kiln/native/fps-unlock"),
        (ModKind::Eml, "stacks", "kiln/eml/mods/stacks"),
        (ModKind::ShroudForge, "settings", "mods/settings"),
        (ModKind::Set, "tweaks", "shrouded_engine_tweaks/mods/tweaks"),
        (ModKind::Enshwick, "you.greeter", "mods/you.greeter"),
    ];
    assert_eq!(plan.items.len(), want.len(), "{plan:#?}");
    for (kind, id, to) in want {
        let i = item(&plan.items, kind, id);
        assert_eq!((i.action, i.to.as_deref(), i.live), (AddAction::New, Some(to), None), "{i:#?}");
        // the plan is only words: nothing in the server folder yet
        assert!(!server.join(to).exists(), "{to}");
    }
    // what players need comes with the plan: a Kiln mod for both sides offers the profile its copy
    let owl = item(&plan.items, ModKind::Kiln, "night-owl");
    assert_eq!((owl.clients, owl.profile_entry.as_ref()), (Some(Clients::Mod), Some(&owl.entry)));
    assert_eq!(item(&plan.items, ModKind::Enshwick, "you.greeter").profile_entry, None, "a server-side Enshwick mod is the server's only");

    let r = add::add(&dirs, &inst, &entries(&plan), &mut NoProgress).unwrap();
    assert!(!r.live);
    for (kind, id, to) in want {
        let marker: serde_json::Value = serde_json::from_slice(&std::fs::read(server.join(to).join(".kiln-source.json")).unwrap()).unwrap();
        assert_eq!(marker["library"]["id"], id, "{to}");
        assert!(r.mods.iter().any(|m| m.kind == Some(kind) && m.source.is_some() && m.enabled), "{kind:?} {id} listed: {:#?}", r.mods);
    }
    assert!(server.join("kiln/mods/night-owl/kiln.mod.json").is_file() && server.join("kiln/native/fps-unlock/fps-unlock.dll").is_file());

    // the same drop again: every mod is there already, and adding it changes nothing
    let again = add::plan_paths(&dirs, &inst, &every_kind(&t.0), &mut NoProgress).unwrap();
    assert!(again.items.iter().all(|i| i.action == AddAction::Same), "{again:#?}");
    add::add(&dirs, &inst, &entries(&again), &mut NoProgress).unwrap();

    // a newer version replaces the launcher's copy; a switched-off mod stays off
    control::set_enabled(&inst, "night-owl", false).unwrap();
    let newer = add::plan_paths(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.1.0", "both")], &mut NoProgress).unwrap();
    let owl = item(&newer.items, ModKind::Kiln, "night-owl");
    assert_eq!((owl.action, owl.replaces.as_deref(), owl.stays_off), (AddAction::Update, Some("1.0.0"), true), "{owl:#?}");
    add::add(&dirs, &inst, &entries(&newer), &mut NoProgress).unwrap();
    let listed = control::mods(&inst).unwrap();
    let owl = listed.iter().find(|m| m.folder == "night-owl").unwrap();
    assert_eq!((owl.version.as_deref(), owl.enabled), (Some("1.1.0"), false));
    // an addition never removes what it was not given (Sync from the library would)
    for (_, _, to) in want {
        assert!(server.join(to).is_dir(), "{to} stays");
    }
}

#[test]
fn client_only_mods_and_other_tools_packages_are_refused_with_the_reason_and_a_copy_put_there_by_hand_waits_for_a_yes() {
    let t = tmp("refused");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    // a HUD mod for the game client, a Kiln plugin DLL, an Enshrouded ModLoader package, and a mod whose folder the
    // owner put on the server by hand
    let hud = kiln_mod(&t.0, "hud", "1.0.0", "client");
    put(&t.0, "src/plugin/fancy_plugin.dll", &build_test_dll(&["kiln_plugin_main"], b"p"));
    put(&t.0, "src/carryon/carryon.dll", &build_test_dll(&["EnshroudedModConfigure", "EnshroudedModInitialize"], b"c"));
    put(&t.0, "src/carryon/carryon.dll.mod", b"ENSHROUDED_PACKAGE_V1\nkind=mod\nversion=0.1.50-dev\nabi=1\n");
    let own = kiln_mod(&t.0, "owners-mod", "1.0.0", "server");
    put(&server, "kiln/mods/owners-mod/kiln.mod.json", br#"{ "id": "owners-mod", "version": "0.9.0", "apiVersion": "0.2", "entryAssembly": "M.dll" }"#);
    put(&server, "kiln/mods/owners-mod/M.dll", b"the owner's own build");
    let plan = add::plan_paths(&dirs, &inst, &[hud, t.0.join("src/plugin/fancy_plugin.dll"), t.0.join("src/carryon"), own], &mut NoProgress).unwrap();

    let hud = item(&plan.items, ModKind::Kiln, "hud");
    assert_eq!((hud.action, hud.client_only), (AddAction::Refused, true), "{hud:#?}");
    assert!(hud.reason.as_deref().unwrap().contains("game client only"), "{hud:#?}");
    assert_eq!(hud.profile_entry.as_ref(), Some(&hud.entry), "a client-only mod can go into the player's profile instead");
    let plugin = plan.items.iter().find(|i| i.entry.kind == ModKind::Plugin).unwrap_or_else(|| panic!("{plan:#?}"));
    assert_eq!((plugin.action, plugin.client_only), (AddAction::Refused, false));
    assert!(plugin.reason.as_deref().unwrap().contains("plugin"), "{plugin:#?}");
    let carry = plan.items.iter().find(|i| i.entry.kind == ModKind::Dllmod).unwrap_or_else(|| panic!("{plan:#?}"));
    assert_eq!((carry.action, carry.client_only), (AddAction::Refused, true));
    assert!(carry.reason.as_deref().unwrap().contains("Enshrouded ModLoader"), "{carry:#?}");
    // (0.2.0-dev.32.25) every mod in kiln/mods is the Mods page's to manage: a copy of this very mod put there by hand is
    // an update that waits for the player's yes (tests/server_mods_manage.rs)
    let own = item(&plan.items, ModKind::Kiln, "owners-mod");
    assert_eq!((own.action, own.to.as_deref(), own.by_hand, own.replaces.as_deref()),
        (AddAction::Update, Some("kiln/mods/owners-mod"), true, Some("0.9.0")), "{own:#?}");

    // installing a refused entry is refused as a whole, and nothing is written
    let all: Vec<LibraryRef> = plan.items.iter().map(|i| i.entry.clone()).collect();
    let e = add::add(&dirs, &inst, &all, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Refused, "{e:?}");
    assert!(e.message.contains("3 mod(s)"), "{}", e.message);
    assert!(!server.join("kiln/mods/hud").exists());
    assert_eq!(std::fs::read(server.join("kiln/mods/owners-mod/M.dll")).unwrap(), b"the owner's own build");
    assert!(!server.join("kiln/mods/owners-mod/.kiln-source.json").exists());
    // the same entry twice is a mistake of the caller
    let owl = add::plan_paths(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.0.0", "both")], &mut NoProgress).unwrap();
    let twice = [entries(&owl), entries(&owl)].concat();
    assert_eq!(add::add(&dirs, &inst, &twice, &mut NoProgress).unwrap_err().code, ErrorCode::InvalidArgument);
}

#[test]
fn a_running_server_takes_kiln_mods_at_once_and_refuses_what_must_not_change_while_it_runs() {
    let t = tmp("running");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    // fps-unlock 2.0.0 is on the server already (synced, stopped)
    let first = add::plan_paths(&dirs, &inst, &[native_mod(&t.0, "fps-unlock", "2.0.0")], &mut NoProgress).unwrap();
    add::add(&dirs, &inst, &entries(&first), &mut NoProgress).unwrap();

    let drop = [
        kiln_mod(&t.0, "night-owl", "1.0.0", "both"),
        native_mod(&t.0, "lamp", "1.0.0"),
        native_mod(&t.0, "fps-unlock", "2.1.0"),
    ];
    let mut paths = drop.to_vec();
    paths.push({ put(&t.0, "src/tweaks/init.lua", b"return {}"); t.0.join("src/tweaks") });
    let plan = add::plan_paths_with(&dirs, &server, &paths, true, &mut NoProgress).unwrap();
    assert!(plan.running);
    assert_eq!(item(&plan.items, ModKind::Kiln, "night-owl").live, Some(LiveApply::Hot), "Kiln.Admin loads a Kiln mod now");
    assert_eq!(item(&plan.items, ModKind::Native, "lamp").live, Some(LiveApply::Restart), "a new native mod loads at the next start");
    assert_eq!(item(&plan.items, ModKind::Native, "fps-unlock").live, Some(LiveApply::Stop), "a loaded DLL is not replaced under the server");
    assert_eq!(item(&plan.items, ModKind::Set, "tweaks").live, Some(LiveApply::Stop), "engine plugins read their files directly");

    // the install's check: what must not change while the server runs refuses the whole list
    let e = add::checked(&dirs, &server, &entries(&plan), true).unwrap_err();
    assert_eq!(e.code, ErrorCode::GameRunning);
    assert!(e.message.contains("Stop the server first") && e.message.contains("tweaks"), "{}", e.message);
    // Kiln mods and new native mods alone go in while it runs
    let hot: Vec<LibraryRef> = plan.items.iter().filter(|i| matches!(i.live, Some(LiveApply::Hot | LiveApply::Restart))).map(|i| i.entry.clone()).collect();
    assert_eq!(add::checked(&dirs, &server, &hot, true).unwrap().len(), 2);
    // stopped, the same plan has nothing to wait for
    let stopped = add::plan_paths_with(&dirs, &server, &paths, false, &mut NoProgress).unwrap();
    assert!(stopped.items.iter().all(|i| i.live.is_none()), "{stopped:#?}");
}

#[test]
fn a_download_with_a_game_copy_and_a_server_copy_gives_the_server_its_copy_and_the_profile_the_other() {
    let t = tmp("two-copies");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    // Town Portals 2.0.3: client/ and server/ hold one mod with the same id and version, different files
    let pkg = t.0.join("town-portals");
    for (side, bytes) in [("client", "client build"), ("server", "server build")] {
        put(&pkg, &format!("{side}/town-portals/kiln.mod.json"), br#"{ "id": "town-portals", "version": "2.0.3", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "both", "clients": "mod" }"#);
        put(&pkg, &format!("{side}/town-portals/M.dll"), bytes.as_bytes());
    }
    let plan = add::plan_paths(&dirs, &inst, &[pkg], &mut NoProgress).unwrap();
    assert_eq!(plan.items.len(), 1, "{plan:#?}");
    let tp = &plan.items[0];
    let packaged = |r: &LibraryRef| library::record(&dirs, r).unwrap().source.unwrap().packaged_for;
    assert_eq!(packaged(&tp.entry), Some(RunSide::Server));
    assert_eq!(packaged(tp.profile_entry.as_ref().unwrap()), Some(RunSide::Client), "players get the game copy");
    assert!(plan.notes.iter().any(|n| n.contains("two copies") && n.contains("dedicated server copy")), "{:?}", plan.notes);
    add::add(&dirs, &inst, &entries(&plan), &mut NoProgress).unwrap();
    assert_eq!(std::fs::read(server.join("kiln/mods/town-portals/M.dll")).unwrap(), b"server build");
}

#[test]
fn an_unpacked_modpack_folder_is_left_out_and_a_remote_server_is_refused_before_anything_is_imported() {
    let t = tmp("modpack-remote");
    let dirs = DataDirs::at(t.0.join("data"));
    let server = t.0.join("server");
    let inst = instance(&server);
    put(&t.0, "src/pack/kiln-modpack.json", b"{}");
    let owl = kiln_mod(&t.0, "night-owl", "1.0.0", "both");
    let plan = add::plan_paths(&dirs, &inst, &[t.0.join("src/pack"), owl.clone()], &mut NoProgress).unwrap();
    assert_eq!(plan.items.len(), 1);
    // why, and what to do instead: the pack's file itself
    assert!(plan.skipped.iter().any(|s| s.path.ends_with("pack") && s.reason.contains("unpacked modpack folder") && s.reason.contains(".kilnpack")),
        "{:?}", plan.skipped);
    assert!(plan.packs.is_empty() && plan.pack_skipped.is_empty());

    let remote: ServerInstance = serde_json::from_value(serde_json::json!({"id":"far","name":"far","kind":"remote","dir":null,"port":27140,
        "queryPort":27140,"wine":null,"policy":"any","source":"remote","remote":{"host":"vps-01","dir":"/srv/far"},"runner":"remote"})).unwrap();
    let fresh = DataDirs::at(t.0.join("data-remote"));
    let e = add::plan_paths(&fresh, &remote, &[owl], &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Unsupported);
    assert!(!fresh.library().exists(), "nothing imported for a server with no folder here");
}

/// A whole modpack dropped on the server's Mods page (Genshi, Nexus 301; 0.2.0-dev.32.3): its server-side mods only.
#[cfg(feature = "zip")]
mod packs {
    use super::*;
    use kiln_manage::modpack::pack::{self, BuildRequest, Env, Need, OverrideSpec, PartSide};
    use kiln_manage::profile::{self, ProfileMod};
    use kiln_manage::server::add::{PackExtra, PackSkip, PackSkipped};
    use std::collections::BTreeMap;

    /// The creator's profile, made into a .kilnpack: keeper (both sides), warden (server only), hud (client only), extra
    /// (optional, off), an EMF Lua mod and an XHL plugin; a layer, a server config override and game settings.
    fn creator_pack(t: &Path) -> (DataDirs, pack::BuiltPack) {
        let dirs = DataDirs::at(t.join("creator"));
        put(t, "src/beastmaster/mod.json", br#"{"id":"beastmaster","name":"Beastmaster","version":"1.17.1","emf":14,"side":"server","main":"main.lua"}"#);
        put(t, "src/beastmaster/main.lua", b"return {}\n");
        put(t, "src/xhl/mods/XHL-Vein-Mining/XHL-Vein-Mining.dll", &build_test_dll(&["XhlPluginEntry"], b"XHL plugin"));
        put(t, "src/xhl/mods/XHL-Vein-Mining/native-plugin.ini", b"[Plugin]\nDll=XHL-Vein-Mining.dll\n");
        let paths = vec![
            kiln_mod(t, "keeper", "1.0.0", "both"), kiln_mod(t, "warden", "1.0.0", "server"), kiln_mod(t, "hud", "1.0.0", "client"),
            kiln_mod(t, "extra", "1.0.0", "both"), t.join("src/beastmaster"), t.join("src/xhl"),
        ];
        let r = library::import(&dirs, &paths, &mut NoProgress).unwrap();
        let refs: Vec<LibraryRef> = r.imported.iter().chain(&r.existing).cloned().collect();
        let mut p = profile::create(&dirs, "Ember Isle", None).unwrap();
        for id in ["keeper", "warden", "hud", "extra", "beastmaster", "xhl-vein-mining"] {
            let e = refs.iter().find(|x| x.id == id).unwrap_or_else(|| panic!("{id} imported: {refs:?} {:?}", r.skipped));
            p.mods.list_mut(e.kind).push(ProfileMod { id: e.id.clone(), version: e.version.clone(), hash: e.hash.clone(), enabled: id != "extra" });
        }
        profile::save(&dirs, &p).unwrap();
        put(&dirs.profile(&p.id).join("config"), "keeper.json", br#"{ "range": 20 }"#);
        put(t, "layer/content/recipes.json", br#"{ "format": 1, "recipes": [] }"#);
        let req = BuildRequest {
            profile: p.id.clone(),
            version: "1.2.0".into(),
            layer: Some(t.join("layer")),
            env: BTreeMap::from([("warden".to_string(), Env { client: Need::Unsupported, server: Need::Required })]),
            overrides: vec![OverrideSpec { path: "keeper.json".into(), side: PartSide::Server, keys: vec![] }],
            server_settings: Some(serde_json::json!({ "gameSettings": { "playerHealthFactor": 1.5 } })),
            ..Default::default()
        };
        let built = pack::build(&dirs, &req, &t.join("out"), &mut NoProgress).unwrap();
        (dirs, built)
    }

    fn skipped<'a>(plan: &'a ServerAddPlan, id: &str) -> &'a PackSkipped {
        plan.pack_skipped.iter().find(|s| s.entry.id == id).unwrap_or_else(|| panic!("{id} not in packSkipped: {:#?}", plan.pack_skipped))
    }

    #[test]
    fn a_kilnpack_puts_its_server_mods_on_the_server_and_lists_what_stays_off_with_the_reason() {
        let t = tmp("pack-drop");
        let (_, built) = creator_pack(&t.0);
        // the server owner's PC: an empty Library, a server with a mod of its own
        let dirs = DataDirs::at(t.0.join("owner"));
        let server = t.0.join("server");
        let inst = instance(&server);
        let owl = add::plan_paths(&dirs, &inst, &[kiln_mod(&t.0, "night-owl", "1.0.0", "both")], &mut NoProgress).unwrap();
        add::add(&dirs, &inst, &entries(&owl), &mut NoProgress).unwrap();

        let plan = add::plan_paths(&dirs, &inst, std::slice::from_ref(&built.file), &mut NoProgress).unwrap();
        assert!(plan.skipped.is_empty(), "{:#?}", plan.skipped);
        // what goes in: the mods servers run, from the pack, each where its loader reads it
        let ids: Vec<&str> = plan.items.iter().map(|i| i.entry.id.as_str()).collect();
        assert_eq!(ids, ["keeper", "warden"], "{plan:#?}");
        for i in &plan.items {
            assert_eq!((i.action, i.pack.as_deref(), i.to.clone()), (AddAction::New, Some("Ember Isle"), Some(format!("kiln/mods/{}", i.entry.id))), "{i:#?}");
            assert_eq!(i.profile_entry, None, "players get the pack's mods with the pack, not one by one");
        }
        // what stays off the server, and why
        assert_eq!(skipped(&plan, "hud").why, PackSkip::Client);
        assert_eq!(skipped(&plan, "extra").why, PackSkip::Off);
        let emf = skipped(&plan, "beastmaster");
        assert_eq!((emf.why, emf.name.as_str()), (PackSkip::Refused, "Beastmaster"));
        assert!(emf.reason.as_deref().unwrap().contains("EMF"), "{emf:#?}");
        let xhl = skipped(&plan, "xhl-vein-mining");
        assert_eq!(xhl.why, PackSkip::Refused);
        assert!(xhl.reason.as_deref().is_some_and(|r| !r.is_empty()), "{xhl:#?}");
        assert_eq!(plan.pack_skipped.len(), 4, "{:#?}", plan.pack_skipped);
        assert!(plan.pack_skipped.iter().all(|s| s.pack == "Ember Isle"));
        // the pack as a whole: complete for servers; its settings, config files and layer are not applied
        assert_eq!(plan.packs.len(), 1);
        let p = &plan.packs[0];
        assert_eq!((p.name.as_str(), p.version.as_str(), p.format, p.for_players), ("Ember Isle", "1.2.0", 2, false));
        assert_eq!(p.not_applied, [PackExtra::Settings, PackExtra::Overrides, PackExtra::Layer]);
        // only the server's mods went into the Library: no client mod, no layer
        let lib: Vec<String> = library::list(&dirs, None).unwrap().into_iter().map(|e| e.id).collect();
        assert!(!lib.iter().any(|id| id == "hud" || id == "extra" || id.starts_with("pack.")), "{lib:?}");
        // the plan changed nothing on the server
        assert!(!server.join("kiln/mods/keeper").exists());

        // installing is an addition: the server's own mod stays, nothing of the pack's layer, overrides or settings
        let r = add::add(&dirs, &inst, &entries(&plan), &mut NoProgress).unwrap();
        assert_eq!(r.items.len(), 2);
        for to in ["kiln/mods/keeper", "kiln/mods/warden", "kiln/mods/night-owl"] {
            assert!(server.join(to).join("kiln.mod.json").is_file(), "{to}");
        }
        assert!(!server.join("kiln/mods/pack.ember-isle").exists());
        assert!(!server.join("kiln/config/keeper.json").exists());
        assert!(!server.join("enshrouded_server.json").exists());
        // the same pack again: there already
        let again = add::plan_paths(&dirs, &inst, std::slice::from_ref(&built.file), &mut NoProgress).unwrap();
        assert!(again.items.iter().all(|i| i.action == AddAction::Same), "{again:#?}");
    }

    #[test]
    fn a_pack_made_for_players_warns_that_its_server_only_mods_are_not_in_it() {
        let t = tmp("pack-client");
        let (creator, built) = creator_pack(&t.0);
        // what Crucible's download assembles for a game client: no server-only mod
        // (the creator's Library has the layer once the pack is unpacked and imported, as Crucible's own copy does)
        let read = pack::read(&built.file, None, Some(&t.0.join("unpacked"))).unwrap();
        library::import(&creator, &[t.0.join("unpacked/layer")], &mut NoProgress).unwrap();
        let blobs: BTreeMap<String, Vec<u8>> = read.overrides.values().map(|b| (kiln_manage::hash::sha256_hex(b), b.clone())).collect();
        let client = t.0.join("v1.client.kilnpack");
        let done = pack::assemble_for(&creator, &built.index, &pack::client_skips, &BTreeMap::new(), &blobs, &client).unwrap();
        assert_eq!(done.left_out, ["warden"]);

        let dirs = DataDirs::at(t.0.join("owner"));
        let inst = instance(&t.0.join("server"));
        let plan = add::plan_paths(&dirs, &inst, &[client], &mut NoProgress).unwrap();
        assert!(plan.packs[0].for_players, "{:#?}", plan.packs);
        assert_eq!(skipped(&plan, "warden").why, PackSkip::Absent);
        let ids: Vec<&str> = plan.items.iter().map(|i| i.entry.id.as_str()).collect();
        assert_eq!(ids, ["keeper"], "what the file has still goes in");
    }

    #[test]
    fn a_servers_modpack_for_players_brings_its_mods_and_says_it_was_made_for_players() {
        let t = tmp("pack-format1");
        let dirs = DataDirs::at(t.0.join("data"));
        // server A runs keeper (players need it) and a server-only mod; its modpack for players holds keeper only
        let a = t.0.join("server-a");
        let ia = instance(&a);
        let warden = t.0.join("src/warden");
        put(&warden, "kiln.mod.json", br#"{ "id": "warden", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "M.dll", "side": "server", "clients": "none" }"#);
        put(&warden, "M.dll", b"warden");
        let first = add::plan_paths(&dirs, &ia, &[kiln_mod(&t.0, "keeper", "1.0.0", "both"), warden], &mut NoProgress).unwrap();
        add::add(&dirs, &ia, &entries(&first), &mut NoProgress).unwrap();
        let built = kiln_manage::modpack::build(&a, &t.0.join("out"), "Server A", "1.0.0", &mut NoProgress).unwrap();
        assert!(built.file.to_string_lossy().ends_with(".zip"));

        let b = t.0.join("server-b");
        let ib = instance(&b);
        let plan = add::plan_paths(&DataDirs::at(t.0.join("owner")), &ib, std::slice::from_ref(&built.file), &mut NoProgress).unwrap();
        assert!(plan.skipped.is_empty(), "{:#?}", plan.skipped);
        let ids: Vec<&str> = plan.items.iter().map(|i| i.entry.id.as_str()).collect();
        assert_eq!(ids, ["keeper"], "{plan:#?}");
        assert_eq!((plan.packs[0].format, plan.packs[0].for_players), (1, true));
        assert_eq!(plan.items[0].pack.as_deref(), Some(plan.packs[0].name.as_str()));
    }

    #[test]
    fn a_broken_pack_is_left_out_with_the_reason_and_the_rest_of_the_drop_goes_on() {
        let t = tmp("pack-broken");
        let dirs = DataDirs::at(t.0.join("data"));
        let inst = instance(&t.0.join("server"));
        put(&t.0, "broken.kilnpack", b"not a zip");
        let plan = add::plan_paths(&dirs, &inst, &[t.0.join("broken.kilnpack"), kiln_mod(&t.0, "night-owl", "1.0.0", "both")], &mut NoProgress).unwrap();
        assert_eq!(plan.items.len(), 1);
        assert!(plan.skipped.iter().any(|s| s.path.ends_with("broken.kilnpack") && !s.reason.is_empty()), "{:?}", plan.skipped);
    }

    /// A copy of a zip with one entry's bytes changed and the entries under `drop` left out.
    fn rezip(file: &Path, to: &Path, change: Option<(&str, &[u8])>, drop: Option<&str>) {
        use std::io::{Read, Write};
        let mut src = zip::ZipArchive::new(std::fs::File::open(file).unwrap()).unwrap();
        let mut w = zip::ZipWriter::new(std::fs::File::create(to).unwrap());
        for i in 0..src.len() {
            let mut e = src.by_index(i).unwrap();
            let name = e.name().unwrap().to_string();
            if drop.is_some_and(|d| name.starts_with(d)) {
                continue;
            }
            let mut data = Vec::new();
            e.read_to_end(&mut data).unwrap();
            if let Some((n, b)) = change && n == name {
                data = b.to_vec();
            }
            w.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
            w.write_all(&data).unwrap();
        }
        w.finish().unwrap();
    }

    #[test]
    fn a_pack_that_fails_its_checks_after_the_index_leaves_nothing_of_it_in_the_plan_or_the_library() {
        let t = tmp("pack-tampered");
        let (_, built) = creator_pack(&t.0);
        // a client-only mod's file changed: the index reads fine, the whole pack's check fails
        let bad = t.0.join("tampered.kilnpack");
        rezip(&built.file, &bad, Some(("mods/kiln/hud/M.dll", b"changed")), None);
        let dirs = DataDirs::at(t.0.join("owner"));
        let inst = instance(&t.0.join("server"));
        let plan = add::plan_paths(&dirs, &inst, &[bad, kiln_mod(&t.0, "night-owl", "1.0.0", "both")], &mut NoProgress).unwrap();
        let ids: Vec<&str> = plan.items.iter().map(|i| i.entry.id.as_str()).collect();
        assert_eq!(ids, ["night-owl"], "the rest of the drop goes on: {plan:#?}");
        assert!(plan.skipped.iter().any(|s| s.path.ends_with("tampered.kilnpack") && s.reason.contains("hud")), "{:?}", plan.skipped);
        assert!(plan.packs.is_empty() && plan.pack_skipped.is_empty(), "no half of a failed pack: {plan:#?}");
        let lib: Vec<String> = library::list(&dirs, None).unwrap().into_iter().map(|e| e.id).collect();
        assert!(!lib.iter().any(|id| id == "keeper" || id == "warden"), "{lib:?}");
    }

    #[test]
    fn a_mod_missing_from_the_file_is_told_apart_from_another_kinds_mod_with_its_id() {
        let t = tmp("pack-same-id");
        let dirs = DataDirs::at(t.0.join("creator"));
        // a Kiln mod and a native mod both called lamp
        let r = library::import(&dirs, &[kiln_mod(&t.0.join("k"), "lamp", "1.0.0", "both"), native_mod(&t.0.join("n"), "lamp", "1.0.0")], &mut NoProgress).unwrap();
        let refs: Vec<LibraryRef> = r.imported.iter().chain(&r.existing).cloned().collect();
        assert_eq!(refs.len(), 2, "{refs:?} {:?}", r.skipped);
        let mut p = profile::create(&dirs, "Lamps", None).unwrap();
        for e in &refs {
            p.mods.list_mut(e.kind).push(ProfileMod { id: e.id.clone(), version: e.version.clone(), hash: e.hash.clone(), enabled: true });
        }
        profile::save(&dirs, &p).unwrap();
        let built = pack::build(&dirs, &BuildRequest { profile: p.id.clone(), version: "1.0.0".into(), ..Default::default() }, &t.0.join("out"), &mut NoProgress).unwrap();
        // the file lacks the native lamp only
        let part = t.0.join("lamps.kilnpack");
        rezip(&built.file, &part, None, Some("mods/native/lamp/"));

        let owner = DataDirs::at(t.0.join("owner"));
        let plan = add::plan_paths(&owner, &instance(&t.0.join("server")), &[part], &mut NoProgress).unwrap();
        assert!(plan.skipped.is_empty(), "{:#?}", plan.skipped);
        let items: Vec<(ModKind, &str)> = plan.items.iter().map(|i| (i.entry.kind, i.entry.id.as_str())).collect();
        assert_eq!(items, [(ModKind::Kiln, "lamp")], "{plan:#?}");
        let absent: Vec<(ModKind, &str, PackSkip)> = plan.pack_skipped.iter().map(|s| (s.entry.kind, s.entry.id.as_str(), s.why)).collect();
        assert_eq!(absent, [(ModKind::Native, "lamp", PackSkip::Absent)]);
        assert!(plan.packs[0].for_players);
    }
}
