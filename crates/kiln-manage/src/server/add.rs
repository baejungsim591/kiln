//! Drag and drop onto a server's Mods page (Genshi, 0.2.0-dev.31.31): the files a player drops (archives, folders,
//! DLLs) go through the Library's import and kind detection as a drop on the window does, then into this server's
//! folder where its loaders read them: `kiln/mods`, `kiln/native`, and each engine's server folder
//! (engine_mods::server_root). Two steps, so the player sees what goes where before anything in the server changes:
//! [`plan_paths`] imports and says, per mod, where it goes (new, an update, already there, or refused with the reason)
//! and how a running server takes it; [`add`] installs the entries the player confirmed, with the same copy, checks and
//! markers as the Mods page's "Sync from the library" ([`super::control::sync_add`]: an addition, nothing else in the
//! folder is touched). Mods made for the game client only are refused, with the copy a profile can take
//! (`profileEntry`), as are mods for players too (`clients: "mod"`).
//!
//! A modpack file in the drop (0.2.0-dev.32.3, Genshi; owner: "modpack onto a server = server-side mods only"): a
//! Crucible pack (.kilnpack, format 2) brings the mods its index does not mark unsupported on servers (optional ones as
//! the pack has them), a server's modpack for players (format 1) the mods it carries; they go through the same plan, so
//! every refusal applies, and the install is the same addition (never removes the server's other mods). What stays off
//! the server is listed in `packSkipped`; the pack's layer, config overrides and game settings are not applied
//! ([`pack_extras`]).

use super::control;
use super::instance::ServerInstance;
use super::ServerMod;
use crate::library::{self, ImportReport, LibraryRef, Skipped};
use crate::manifest::{Clients, ModKind, RunSide, Side};
use crate::paths::DataDirs;
use crate::task::Progress;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// What happens to one mod of the drop.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum AddAction {
    /// Not on the server yet.
    New,
    /// The launcher put another version there: this one replaces it.
    Update,
    /// This exact copy is there already.
    Same,
    /// Can't go on this server (`reason`).
    Refused,
}

/// How a running server takes a mod that goes in.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum LiveApply {
    /// A Kiln mod: Kiln.Admin loads it (`mod_load`) or loads it again (`mod_reload`) now.
    Hot,
    /// Placed now, loaded at the next start (a new native mod).
    Restart,
    /// Can't be changed while the server runs (engine mods, a native mod's loaded DLL): stop it first.
    Stop,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerAddItem {
    /// The Library entry that goes in.
    pub entry: LibraryRef,
    pub name: String,
    pub action: AddAction,
    /// Where it goes in the server folder, `/`-separated (`kiln/mods/night-owl`); None when refused before a place.
    pub to: Option<String>,
    /// The version on the server it replaces (an update).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub replaces: Option<String>,
    /// Why it can't go on this server (refused).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    /// Refused because only the game client runs it.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub client_only: bool,
    pub side: Option<Side>,
    /// What joining players need (the mod's manifest; engine mods: their kind's default).
    pub clients: Option<Clients>,
    /// The server's copy is switched off: the new one stays off.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub stays_off: bool,
    /// While the server runs: how it takes the mod (None: stopped, or nothing goes in).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub live: Option<LiveApply>,
    /// The copy of this drop a game profile takes (the game's copy when the drop holds a game and a server copy): set
    /// for client-only mods and for mods players need (`clients: "mod"`). Never for a modpack's mods: players get
    /// those with the pack.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub profile_entry: Option<LibraryRef>,
    /// The name of the modpack of the drop this mod comes from (0.2.0-dev.32.3).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub pack: Option<String>,
    /// (0.2.0-dev.32.26) What it replaces was put on the server by hand (no launcher marker or receipt): an `update`
    /// that needs the player's yes ([`AddOptions::replace_by_hand`]); the old copy goes into the launcher's backups.
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub by_hand: bool,
    /// (0.2.0-dev.32.26) Other copies of the same Kiln mod that go with the install, relative to the server folder (a
    /// folder beside a `.kiln` package of the same id: Kiln loads only the folder): after it the id is on the server
    /// once. They go into the launcher's backups.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub also_replaces: Vec<String>,
    /// (0.2.0-dev.32.26) What it does to players' characters (super::effects): one that changes characters when players
    /// join goes in only on the player's yes ([`AddOptions::changes_characters`]).
    #[serde(default, skip_serializing_if = "super::effects::ModEffects::is_empty")]
    pub effects: super::effects::ModEffects,
}

/// (0.2.0-dev.32.26) What an install may do besides adding and updating the launcher's own copies.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AddOptions {
    /// Replace copies put on the server by hand (`by_hand` items; the player said yes once): they go into the
    /// launcher's backups first (a rented server's mirror: its change's own backup keeps them).
    #[serde(default)]
    pub replace_by_hand: bool,
    /// Add mods that change characters when players join (`effects.changesCharacters`; the player said yes).
    #[serde(default)]
    pub changes_characters: bool,
}

/// Why a mod of a dropped modpack is not among the plan's items (0.2.0-dev.32.3).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum PackSkip {
    /// The pack says servers do not run it (its `env.server` is unsupported): players install it with the pack.
    Client,
    /// An optional mod the pack has switched off.
    Off,
    /// Not in this pack file: a pack put together for players' launchers leaves out the mods only a server runs.
    Absent,
    /// It went through the plan and can't go on this server (`reason`: client side, EMF, XHL, another tool's package).
    Refused,
}

/// A mod of a dropped modpack that does not go on the server, and why.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PackSkipped {
    /// The mod as the pack pins it (in the Library only when it went through the plan: `why` refused).
    pub entry: LibraryRef,
    /// Its display name (the pack's or the Library's; the id only when neither has one).
    pub name: String,
    /// The pack's name.
    pub pack: String,
    pub why: PackSkip,
    /// The refusal's words (`why` refused).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
}

/// What a drop does not apply of a pack: only its mods go on the server (owner, 2026-11-30).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub enum PackExtra {
    /// The server's game settings (`server.settings`).
    Settings,
    /// Config files for the server (`overrides` of both sides and the server's).
    Overrides,
    /// The pack layer (`pack.<id>`: its data changes).
    Layer,
}

/// A modpack of the drop (0.2.0-dev.32.3): its server-side mods go into the plan, the rest is in `packSkipped`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DroppedPack {
    pub name: String,
    pub version: String,
    /// The file's name.
    pub file: String,
    /// 2: a Crucible pack (.kilnpack); 1: a server's modpack for its players.
    pub format: u32,
    /// Made for players' launchers: server-only mods are not in it (a pack downloaded from Crucible, which leaves them
    /// out; every format-1 modpack, which holds only what players need). The player gets the server pack from its author.
    pub for_players: bool,
    /// What the pack has that a drop does not apply.
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub not_applied: Vec<PackExtra>,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerAddPlan {
    pub items: Vec<ServerAddItem>,
    /// What the import left out, with the reason (as a window drop's).
    pub skipped: Vec<Skipped>,
    /// Lines for the player: what the import did not need, which copy of a two-copy download the server gets.
    pub notes: Vec<String>,
    /// The server runs (a process in its folder).
    pub running: bool,
    /// The modpacks of the drop (0.2.0-dev.32.3).
    #[serde(default)]
    pub packs: Vec<DroppedPack>,
    /// The mods of those modpacks that do not go on the server, with the reason (0.2.0-dev.32.3).
    #[serde(default)]
    pub pack_skipped: Vec<PackSkipped>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerAddResult {
    /// The confirmed entries as they went in.
    pub items: Vec<ServerAddItem>,
    /// The server's mods afterwards (as `server_mods`).
    pub mods: Vec<ServerMod>,
    /// Kiln.Admin answered: the Kiln mods marked `hot` are loaded now.
    pub live: bool,
    /// (0.2.0-dev.32.26) The backup (`<data>/backups/server-mods/<name>`) holding the copies put there by hand and the
    /// other copies the install replaced; None when it replaced none.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub backup: Option<String>,
}

/// Imports `paths` into the Library and says where each mod would go on this server. Nothing in the server folder
/// changes. A remote server is refused before anything is imported (no folder here).
pub fn plan_paths(dirs: &DataDirs, instance: &ServerInstance, paths: &[PathBuf], progress: &mut dyn Progress) -> Result<ServerAddPlan> {
    let server = instance.local_dir()?.to_path_buf();
    plan_paths_with(dirs, &server, paths, super::run::pid(instance).is_some(), progress)
}

/// [`plan_paths`] for a server folder, its running state given (tests).
pub fn plan_paths_with(dirs: &DataDirs, server: &Path, paths: &[PathBuf], running: bool, progress: &mut dyn Progress) -> Result<ServerAddPlan> {
    if paths.is_empty() {
        return Err(Error::invalid("Nothing to add."));
    }
    // a file a browser still writes, or an antivirus still scans: waited for, as a window drop does
    crate::quick::wait_until_ready(paths, progress)?;
    let mut files = Vec::new();
    let mut skipped = Vec::new();
    let mut packs = Vec::new();
    for p in paths {
        crate::quick::validate_import_path(p)?;
        if p.is_dir() && crate::quick::is_modpack(p) {
            skipped.push(Skipped { path: p.display().to_string(), reason: "An unpacked modpack folder: drop the modpack's file itself (.kilnpack or \
                .zip) to put its server-side mods on this server, or add its mods one by one.".into() });
        } else if let Some(format) = pack_format(p) {
            packs.push((p.clone(), format));
        } else {
            files.push(p.clone());
        }
    }
    let report = if files.is_empty() { ImportReport::default() } else { library::import(dirs, &files, progress)? };
    let mut plan = plan_report(dirs, server, &report, running)?;
    plan.skipped.splice(0..0, skipped);
    for (p, format) in packs {
        match format.and_then(|f| plan_pack(dirs, server, &p, f, running, &mut plan, progress)) {
            Ok(()) => {}
            // the player stopped the task: the drop as a whole, not this pack
            Err(e) if e.code == ErrorCode::Canceled => return Err(e),
            Err(e) => plan.skipped.push(Skipped { path: p.display().to_string(), reason: e.message }),
        }
    }
    fold_pack_refusals(&mut plan);
    Ok(plan)
}

/// The format of a modpack file (`kiln-modpack.json` at the root of a .kilnpack, or of a .zip): 2 a Crucible pack, 1 a
/// server's modpack for its players, an error when it can't be read; None for anything else (a mod archive goes to the
/// Library's import).
fn pack_format(p: &Path) -> Option<Result<u32>> {
    let name = p.file_name()?.to_string_lossy().to_ascii_lowercase();
    let kilnpack = name.ends_with(&format!(".{}", crate::modpack::pack::EXTENSION));
    if !p.is_file() || !(kilnpack || (name.ends_with(".zip") && crate::quick::is_modpack(p))) {
        return None;
    }
    Some(peek(p))
}

#[cfg(feature = "zip")]
fn peek(p: &Path) -> Result<u32> {
    crate::modpack::pack::peek_format(p)
}

#[cfg(not(feature = "zip"))]
fn peek(_: &Path) -> Result<u32> {
    Err(Error::new(ErrorCode::Unsupported, "kiln-manage was built without the zip feature"))
}

/// What a drop leaves out of a pack: everything but its mods (the owner's call for 0.2.0-dev.32.3: a modpack onto a
/// server is its server-side mods only). The one place a later "also apply its server settings" choice changes.
#[cfg(feature = "zip")]
fn pack_extras(ix: &crate::modpack::pack::PackIndex) -> Vec<PackExtra> {
    let mut out = Vec::new();
    if ix.server.as_ref().and_then(|s| s.settings.as_ref()).is_some() {
        out.push(PackExtra::Settings);
    }
    if ix.overrides.iter().any(|o| o.side != crate::modpack::pack::PartSide::Client) {
        out.push(PackExtra::Overrides);
    }
    if ix.layer.is_some() {
        out.push(PackExtra::Layer);
    }
    out
}

/// A modpack file of the drop: its server-side mods into the Library and the plan (every rule of [`plan_one`] applies),
/// the others into `pack_skipped` with the reason. The server folder does not change. The plan gets nothing of a pack
/// that fails part way (it is one line of `skipped`).
#[cfg(feature = "zip")]
fn plan_pack(dirs: &DataDirs, server: &Path, zip: &Path, format: u32, running: bool, plan: &mut ServerAddPlan, progress: &mut dyn Progress) -> Result<()> {
    use crate::modpack::pack::{self, PackMod};
    let file = zip.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let mut pack_skipped: Vec<PackSkipped> = Vec::new();
    let (dropped, refs) = match format {
        2 => {
            let (ix, present) = pack::peek_parts(zip)?;
            let named = |m: &PackMod| m.name.clone().filter(|n| !n.trim().is_empty()).unwrap_or_else(|| m.id.clone());
            let mut wanted: Vec<(ModKind, String)> = Vec::new();
            let mut absent = false;
            for m in &ix.mods {
                let why = if pack::server_skips(m) {
                    Some(PackSkip::Client)
                } else if !m.on(&Default::default()) {
                    Some(PackSkip::Off)
                } else if !present.contains(&(m.kind, m.id.clone())) {
                    absent = true;
                    Some(PackSkip::Absent)
                } else {
                    None
                };
                match why {
                    Some(why) => pack_skipped.push(PackSkipped { entry: m.library_ref(), name: named(m), pack: ix.name.clone(), why, reason: None }),
                    None => wanted.push((m.kind, m.id.clone())),
                }
            }
            let refs: Vec<LibraryRef> = ix.mods.iter().filter(|m| wanted.contains(&(m.kind, m.id.clone()))).map(PackMod::library_ref).collect();
            if !refs.is_empty() {
                pack::import_pack_mods(dirs, zip, None, &|m| wanted.contains(&(m.kind, m.id.clone())), progress)?;
            }
            (DroppedPack { name: ix.name.clone(), version: ix.version.clone(), file, format, for_players: absent, not_applied: pack_extras(&ix) }, refs)
        }
        1 => {
            // a server's modpack for its players: the mods players need of that server (each with its side), never the
            // ones only that server runs
            let manifest = crate::modpack::verify(zip, None)?;
            let staging = dirs.root.join("modpacks").join("staging").join(crate::hash::hex(&crate::util::random_bytes::<6>()?));
            let imported = crate::modpack::extract(zip, &manifest, &staging).and_then(|paths| library::import_exact(dirs, &paths, progress));
            let _ = std::fs::remove_dir_all(&staging);
            imported?;
            let refs = manifest.mods.iter().map(|m| LibraryRef { kind: m.kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() }).collect();
            (DroppedPack { name: manifest.name.clone(), version: manifest.version.clone(), file, format, for_players: true, not_applied: Vec::new() }, refs)
        }
        n => return Err(Error::new(ErrorCode::Unsupported, format!("This modpack's format ({n}) is newer than this launcher: update Kiln."))),
    };
    let mut items = Vec::new();
    for mut item in plan_refs(dirs, server, &refs, running)? {
        // the same mod dropped on its own as well: the loose copy is the one planned
        if plan.items.iter().any(|i| i.entry.kind == item.entry.kind && i.entry.id == item.entry.id) {
            continue;
        }
        item.pack = Some(dropped.name.clone());
        items.push(item);
    }
    plan.items.extend(items);
    plan.pack_skipped.extend(pack_skipped);
    plan.packs.push(dropped);
    Ok(())
}

#[cfg(not(feature = "zip"))]
fn plan_pack(_: &DataDirs, _: &Path, _: &Path, _: u32, _: bool, _: &mut ServerAddPlan, _: &mut dyn Progress) -> Result<()> {
    Err(Error::new(ErrorCode::Unsupported, "kiln-manage was built without the zip feature"))
}

/// Moves the refused mods of dropped modpacks from the plan's items into `pack_skipped` (the player sees one list of
/// what of the pack stays off the server). [`crate::rented`] calls it again after its own refusals.
pub fn fold_pack_refusals(plan: &mut ServerAddPlan) {
    let (refused, keep): (Vec<ServerAddItem>, Vec<ServerAddItem>) =
        std::mem::take(&mut plan.items).into_iter().partition(|i| i.pack.is_some() && i.action == AddAction::Refused);
    plan.items = keep;
    for i in refused {
        plan.pack_skipped.push(PackSkipped { entry: i.entry, name: i.name, pack: i.pack.unwrap_or_default(), why: PackSkip::Refused, reason: i.reason });
    }
}

/// The plan for what an import took: one item per mod (kind and id), the copy that fits a server best when the drop
/// holds more than one (a game copy and a dedicated-server copy of one download).
pub fn plan_report(dirs: &DataDirs, server: &Path, report: &ImportReport, running: bool) -> Result<ServerAddPlan> {
    let order: Vec<LibraryRef> = if report.order.is_empty() {
        report.imported.iter().chain(&report.existing).cloned().collect()
    } else {
        report.order.clone()
    };
    let mut groups: Vec<Vec<(LibraryRef, library::ImportRecord)>> = Vec::new();
    for r in order {
        if groups.iter().flatten().any(|(x, _)| *x == r) { continue; }
        let rec = library::record(dirs, &r)?;
        match groups.iter_mut().find(|g| g[0].0.kind == r.kind && g[0].0.id == r.id) {
            Some(g) => g.push((r, rec)),
            None => groups.push(vec![(r, rec)]),
        }
    }
    let copies = control::engine_copies(server)?;
    let mut plan = ServerAddPlan { running, skipped: report.skipped.clone(), notes: report.notes.iter().map(|n| n.text.clone()).collect(), ..Default::default() };
    for g in &groups {
        // the best fit for the side, the later one on a tie (max_by keeps the last of equals)
        let best = |side: RunSide| g.iter().max_by_key(|(_, rec)| library::side_fit(side, rec)).expect("a group has an entry");
        let (chosen, rec) = best(RunSide::Server);
        let mut item = plan_one(server, &copies, chosen, rec, running)?;
        item.effects = super::effects::of_entry(dirs, chosen);
        if item.client_only || item.clients == Some(Clients::Mod) {
            let (game, game_rec) = best(RunSide::Client);
            if game_rec.side != Some(Side::Server) {
                item.profile_entry = Some(game.clone());
            }
        }
        if g.len() > 1 && g.iter().any(|(_, rec)| rec.source.as_ref().and_then(|s| s.packaged_for) == Some(RunSide::Client)) {
            plan.notes.push(format!("This drop holds two copies of {} {}: one for the game and one for a dedicated server. \
                The server gets the dedicated server copy; the game copy stays in your Library.", item.name, chosen.version));
        }
        plan.items.push(item);
    }
    Ok(plan)
}

/// The plan for Library entries (what [`add`] checks again before it installs).
pub fn plan_refs(dirs: &DataDirs, server: &Path, refs: &[LibraryRef], running: bool) -> Result<Vec<ServerAddItem>> {
    let copies = control::engine_copies(server)?;
    refs.iter().map(|r| {
        let mut item = plan_one(server, &copies, r, &library::record(dirs, r)?, running)?;
        item.effects = super::effects::of_entry(dirs, r);
        Ok(item)
    }).collect()
}

/// `kiln/mods/night-owl` for a place in the server folder.
fn rel(server: &Path, p: &Path) -> String {
    p.strip_prefix(server).unwrap_or(p).components().map(|c| c.as_os_str().to_string_lossy()).collect::<Vec<_>>().join("/")
}

/// (0.2.0-dev.32.26) A profile's entry the Library no longer has: refused with the reason ([`super::manage::match_plan`]).
pub(super) fn missing_item(r: &LibraryRef) -> ServerAddItem {
    ServerAddItem {
        entry: r.clone(), name: r.id.clone(), action: AddAction::Refused, to: None, replaces: None,
        reason: Some(format!("{} {} is not in your Library any more.", r.id, r.version)), client_only: false, side: None, clients: None,
        stays_off: false, live: None, profile_entry: None, pack: None, by_hand: false, also_replaces: Vec::new(),
        effects: super::effects::ModEffects { skill_costs: Vec::new(), changes_characters: super::effects::known(&r.id) },
    }
}

pub(super) fn plan_one(server: &Path, copies: &control::EngineCopies, r: &LibraryRef, rec: &library::ImportRecord, running: bool)
            -> Result<ServerAddItem> {
    let name = rec.name.clone().unwrap_or_else(|| r.id.clone());
    let mut item = ServerAddItem {
        entry: r.clone(), name, action: AddAction::Refused, to: None, replaces: None, reason: None, client_only: false,
        side: rec.side, clients: rec.clients, stays_off: false, live: None, profile_entry: None, pack: None,
        by_hand: false, also_replaces: Vec::new(), effects: Default::default(),
    };
    let refuse = |mut item: ServerAddItem, why: String| { item.reason = Some(why); Ok(item) };
    if !control::server_kinds().any(|k| k == r.kind) {
        let why = match r.kind {
            ModKind::Dllmod => {
                item.client_only = true;
                "A package for Enshrouded ModLoader, which runs in the game client only: a dedicated server does not load it.".to_string()
            }
            ModKind::Xhl => control::root(server, r.kind).err().map(|e| e.message).unwrap_or_default(),
            ModKind::Plugin => "Kiln plugin DLLs are not placed on servers from here.".to_string(),
            ModKind::Emf => "EMF mods are not placed on servers from here.".to_string(),
            k => format!("{} mods are not placed on servers.", k.as_str()),
        };
        return refuse(item, why);
    }
    if rec.side == Some(Side::Client) {
        item.client_only = true;
        let why = if r.kind == ModKind::Native {
            "Made for the game client only (its native.json says side \"client\"; a DLL dropped without a native.json counts as one): a dedicated server does not run it."
        } else {
            "Made for the game client only: a dedicated server does not run it."
        };
        return refuse(item, why.into());
    }
    if !control::folder_ok(&r.id) {
        return refuse(item, format!("Its id {:?} cannot be a folder name.", r.id));
    }
    let root = control::root(server, r.kind)?;
    let mut target = root.join(&r.id);
    if control::loader_folder(server, &target) {
        return refuse(item, format!("{} is the Enshwick loader's own folder.", rel(server, &target)));
    }
    let package = crate::mod_package::payload(rec);
    if let Some(name) = package {
        let (dst, enabled) = control::package_target(server, name)?;
        target = dst;
        item.stays_off = !enabled;
    }
    let engine = r.kind.is_engine();
    if engine {
        // a switched-off engine mod stays off: its new version goes where the off copy is
        let off = crate::engine_mods::server_disabled_root(r.kind, server).join(&r.id);
        if off.exists() {
            item.to = Some(rel(server, &off));
            if !control::owned_engine(server, &off, r.kind, copies)? {
                return refuse(item, format!("{} has changes made on the server: it is left as it is.", rel(server, &off)));
            }
            target = off;
            item.stays_off = true;
        }
    }
    item.to = Some(rel(server, &target));
    // (0.2.0-dev.32.26 review) Kiln.Admin and the places Kiln's receipt lists are never replaced from the Library (a copy
    // of one imported there): their copy put there "by hand" is Kiln's own
    if let Some(why) = super::manage::kiln_owned(server, r.kind, &r.id, &target)? {
        return refuse(item, why);
    }
    if target.exists() {
        let marked = if package.is_some() { control::package_owner(copies, &target).cloned() }
            else { control::read_marker(&target).map(|m| m.library) };
        match marked {
            // (0.2.0-dev.32.26) a copy of this very mod put there by hand (its manifest says this id): every mod in
            // kiln/mods and kiln/native is the Mods page's to manage, so it is replaced once the player says yes
            None if !engine && super::manage::hand_copy_of(r.kind, &target).is_some_and(|(id, _)| id == r.id) => {
                item.action = AddAction::Update;
                item.by_hand = true;
                item.replaces = super::manage::hand_copy_of(r.kind, &target).and_then(|(_, v)| v);
            }
            None => return refuse(item, format!("A folder put there by hand has this name ({}): remove or rename it first.", rel(server, &target))),
            Some(m) if m.kind != r.kind || m.id != r.id =>
                return refuse(item, format!("Another mod has the folder {}.", rel(server, &target))),
            Some(_) if engine && !control::owned_engine(server, &target, r.kind, copies)? =>
                return refuse(item, format!("{} has changes made on the server: it is left as it is.", rel(server, &target))),
            Some(m) if m == *r => item.action = AddAction::Same,
            Some(m) => {
                item.action = AddAction::Update;
                item.replaces = Some(m.version);
            }
        }
        if !engine && target.join(control::DISABLED).exists() {
            item.stays_off = true;
        }
    } else {
        item.action = AddAction::New;
    }
    // (0.2.0-dev.32.26) a Kiln mod's other copies (a folder and a .kiln package of one id; Kiln loads the folder): the
    // install replaces them too, so the id is on the server once, switched on or off as Kiln has it now
    if r.kind == ModKind::Kiln {
        let all = super::manage::kiln_copies(server, &r.id, copies)?;
        let others: Vec<&super::manage::KilnCopy> = all.iter().filter(|c| c.path != target).collect();
        for c in &others {
            if let Some(why) = super::manage::kiln_owned(server, r.kind, &r.id, &c.path)? {
                return refuse(item, why);
            }
        }
        if !others.is_empty() {
            // on or off as Kiln loads the id now (a folder decides); a package at the target is put aside with the
            // others (super::manage::set_aside), so the new copy goes where that says
            item.stays_off = !super::manage::copies_on(&all);
            item.by_hand |= others.iter().any(|c| !c.owned);
            item.also_replaces = others.iter().map(|c| rel(server, &c.path)).collect();
            if item.action == AddAction::Same {
                item.action = AddAction::Update;
                item.replaces = item.replaces.take().or_else(|| others.iter().find_map(|c| c.version.clone()));
            } else if item.action == AddAction::New {
                item.action = AddAction::Update;
                item.replaces = others.iter().find_map(|c| c.version.clone());
            }
        }
    }
    if running && matches!(item.action, AddAction::New | AddAction::Update) {
        item.live = if engine {
            Some(LiveApply::Stop)
        } else if item.stays_off {
            None
        } else if r.kind == ModKind::Kiln {
            Some(LiveApply::Hot)
        } else if item.action == AddAction::New {
            Some(LiveApply::Restart)
        } else {
            Some(LiveApply::Stop)
        };
    }
    Ok(item)
}

/// Installs the confirmed entries into the server folder (what [`plan_paths`] said, checked again now): refused as a
/// whole when one of them can't go on this server, or must not change while it runs. Entries already there are left
/// as they are; nothing else in the folder changes. Kiln mods go into a running server at once (Kiln.Admin).
pub fn add(dirs: &DataDirs, instance: &ServerInstance, refs: &[LibraryRef], progress: &mut dyn Progress) -> Result<ServerAddResult> {
    add_with(dirs, instance, refs, AddOptions::default(), progress)
}

/// [`add`], and (0.2.0-dev.32.26) with `opts.replace_by_hand` the copies put there by hand that the plan replaces
/// (`by_hand`) and other copies of a Kiln mod's id (`also_replaces`) go into the launcher's backups first
/// ([`super::manage::set_aside`]; the result names the backup). A copy that was off leaves the new one off.
pub fn add_with(dirs: &DataDirs, instance: &ServerInstance, refs: &[LibraryRef], opts: AddOptions, progress: &mut dyn Progress) -> Result<ServerAddResult> {
    let server = instance.local_dir()?.to_path_buf();
    let running = super::run::pid(instance).is_some();
    let items = checked_with(dirs, &server, refs, running, opts)?;
    let todo: Vec<LibraryRef> = items.iter().filter(|i| matches!(i.action, AddAction::New | AddAction::Update)).map(|i| i.entry.clone()).collect();
    if todo.is_empty() {
        progress.report(Some(1.0), "every mod is on the server already");
        return Ok(ServerAddResult { items, mods: control::mods(instance)?, live: false, backup: None });
    }
    let aside = super::manage::set_aside(dirs, instance, &items, progress)?;
    match control::sync_add_with(dirs, instance, &todo, &aside.keep_off, progress) {
        Ok((mods, live)) => Ok(ServerAddResult { items, mods, live: live && running, backup: aside.backup }),
        Err(e) => {
            // what was put aside goes back where it was: the server is as it was before the install
            if let Some(b) = &aside.backup
                && let Err(back) = super::manage::undo(dirs, instance, b, progress)
            {
                progress.report(None, &format!("putting back {b}: {}", back.message));
            }
            Err(e)
        }
    }
}

/// The plan of `refs` as it is now, refused when it can't be installed as a whole.
pub fn checked(dirs: &DataDirs, server: &Path, refs: &[LibraryRef], running: bool) -> Result<Vec<ServerAddItem>> {
    checked_with(dirs, server, refs, running, AddOptions::default())
}

/// [`checked`], with what the player said yes to (`opts`): replacing copies put there by hand, adding mods that change
/// characters when players join. What the list needs and `opts` lacks refuses it with `consent_required`, its detail
/// naming them (`byHand`: names; `changesCharacters`: `{id, name, what}`).
pub fn checked_with(dirs: &DataDirs, server: &Path, refs: &[LibraryRef], running: bool, opts: AddOptions) -> Result<Vec<ServerAddItem>> {
    if refs.is_empty() {
        return Err(Error::invalid("Nothing to add."));
    }
    for (i, r) in refs.iter().enumerate() {
        if refs[..i].iter().any(|x| x.kind == r.kind && x.id == r.id) {
            return Err(Error::invalid(format!("{} {} is in the list twice.", r.kind.as_str(), r.id)));
        }
    }
    let items = plan_refs(dirs, server, refs, running)?;
    let refused: Vec<String> = items.iter().filter(|i| i.action == AddAction::Refused)
        .map(|i| format!("{}: {}", i.name, i.reason.as_deref().unwrap_or("refused"))).collect();
    if !refused.is_empty() {
        return Err(Error::new(ErrorCode::Refused, format!("{} mod(s) can't go on this server: {}", refused.len(), refused.join("; "))));
    }
    let stop: Vec<&str> = items.iter().filter(|i| i.live == Some(LiveApply::Stop)).map(|i| i.name.as_str()).collect();
    if !stop.is_empty() {
        return Err(Error::new(ErrorCode::GameRunning, format!("Stop the server first: {} can't change while it runs.", stop.join(", "))));
    }
    let goes_in = |i: &&ServerAddItem| matches!(i.action, AddAction::New | AddAction::Update);
    let by_hand: Vec<&str> = if opts.replace_by_hand { Vec::new() } else {
        items.iter().filter(goes_in).filter(|i| i.by_hand).map(|i| i.name.as_str()).collect()
    };
    let characters: Vec<serde_json::Value> = if opts.changes_characters { Vec::new() } else {
        items.iter().filter(goes_in).filter_map(|i| i.effects.changes_characters.as_ref().map(|what|
            serde_json::json!({ "id": i.entry.id, "name": i.name, "what": what }))).collect()
    };
    if !by_hand.is_empty() || !characters.is_empty() {
        let mut said = Vec::new();
        if !by_hand.is_empty() {
            said.push(format!("{} mod(s) replace a copy put on the server by hand: {} (the old copy goes to the launcher's backups)",
                by_hand.len(), by_hand.join(", ")));
        }
        for c in &characters {
            said.push(format!("{} changes characters when players join: {}", c["name"].as_str().unwrap_or(""), c["what"].as_str().unwrap_or("")));
        }
        return Err(Error::new(ErrorCode::ConsentRequired, format!("Confirm first. {}.", said.join(". ")))
            .with_detail(serde_json::json!({ "byHand": by_hand, "changesCharacters": characters })));
    }
    Ok(items)
}
