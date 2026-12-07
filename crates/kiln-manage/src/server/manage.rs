//! (0.2.0-dev.32.26) The server Mods page's own changes (owner, 12-06: "a simple 'add from library' where you can drag
//! mods in and out and manage them"):
//! - [`remove`]: mods off the server, any kind the page lists (folders, `.kiln` packages on or off, native and engine
//!   mods), put there by the launcher or by hand. Never a plain delete: each goes into the launcher's backups,
//!   `<data>/backups/server-mods/<server>-<time>/` (`backup.json` + `files/<its path in the server folder>`), and
//!   [`undo`] puts it back. The mod's settings and data (kiln/config, kiln/data) stay on the server. A running server
//!   unloads a Kiln mod first (`mod_unload`); when it can't let go of one, Kiln.Admin stages the removal for the next
//!   start (`update_remove`, undone with `update_cancel`). Native and engine mods need a stopped server. Kiln.Admin and
//!   the files Kiln's receipt lists go with Kiln, never on their own.
//! - Kiln's staged updates stay consistent (docs/kiln/staged-updates.md, the admin-staged-kiln design for `.kiln`
//!   units): a removed Kiln entry's unit `mod.<name>` ends with it (its staged update or removal, rollback request, kept
//!   earlier version, probation and attempts go into the same backup), and a staged update that would install the same
//!   id again is canceled when no copy of it is left, so the next start does not bring it back.
//! - [`set_aside`]: what an install replaces besides the launcher's own copies (a copy put there by hand, the other copies
//!   of a Kiln mod's id), into a backup the same way ([`super::add::add_with`]).
//! - [`match_plan`]: what makes a server's mods match a profile (adds, updates, removals), the server's mods only.

use super::add::{AddAction, ServerAddItem};
use super::control::{self, EngineCopies, DISABLED};
use super::instance::{ServerInstance, ServerRunner};
use super::ServerMod;
use crate::library::LibraryRef;
use crate::manifest::{ModKind, Side};
use crate::paths::DataDirs;
use crate::task::Progress;
use crate::util::io_at;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// Kiln's own admin mod: it comes and goes with Kiln.
pub const ADMIN_ID: &str = "kiln-admin";
/// `<data>/backups/server-mods/`.
pub const BACKUP_DIR: &str = "server-mods";
const RECORD: &str = "backup.json";
const STAGED: &str = "kiln/staged";

/// One mod of the server, as the page names it: its kind (None reads as Kiln) and its folder or package file name.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModTarget {
    #[serde(default)]
    pub kind: Option<ModKind>,
    pub folder: String,
}

/// (0.2.0-dev.32.26) What the player said yes to for a [`remove`]: removing copies put there by hand, and mods that
/// change skill costs (super::effects). What the list needs and these lack refuses it with `consent_required`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RemoveOptions {
    #[serde(default)]
    pub by_hand: bool,
    #[serde(default)]
    pub skill_costs: bool,
}

/// What removing a mod that changes skill costs does (the ask's words; the launcher's own are in its locales).
pub const SKILL_COSTS_WARNING: &str = "Players whose talent trees rely on this mod's cheaper skills will have their whole tree reset by the game when they next join.";

/// (0.2.0-dev.32.26) What the player said yes to for a [`switch`]: switching off a mod that changes skill costs, switching
/// on one that changes characters when players join (super::effects).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SwitchOptions {
    #[serde(default)]
    pub skill_costs: bool,
    #[serde(default)]
    pub changes_characters: bool,
}

/// [`control::set_enabled`] with the Mods page's asks checked on the mod's files (the page's list may be older than
/// them): switching off a Kiln mod that changes skill costs (the game resets the talent trees bought at its prices at
/// the next join, as after a removal) or switching on one that changes characters when players join refuses with
/// `consent_required` until `opts` says yes; the detail is [`remove`]'s and [`super::add::checked_with`]'s
/// (`{byHand, skillCosts: [{id, name, where}], changesCharacters: [{id, name, what}]}`). A switch that changes nothing
/// asks nothing.
pub fn switch(instance: &ServerInstance, folder: &str, enabled: bool, opts: SwitchOptions) -> Result<()> {
    if let Some(e) = switched(instance.local_dir()?, folder)
        && e.enabled != enabled
    {
        let label = e.name.clone().unwrap_or_else(|| e.id.clone());
        let costs = !enabled && !opts.skill_costs && !e.effects.skill_costs.is_empty();
        let characters = if enabled && !opts.changes_characters { e.effects.changes_characters.clone() } else { None };
        if costs {
            return Err(Error::new(ErrorCode::ConsentRequired, format!("Confirm first. {label} changes skill costs: {SKILL_COSTS_WARNING}"))
                .with_detail(serde_json::json!({ "byHand": [], "changesCharacters": [],
                    "skillCosts": [{ "id": e.id, "name": label, "where": e.effects.skill_costs }] })));
        }
        if let Some(what) = characters {
            return Err(Error::new(ErrorCode::ConsentRequired, format!("Confirm first. {label} changes characters when players join: {what}"))
                .with_detail(serde_json::json!({ "byHand": [], "skillCosts": [],
                    "changesCharacters": [{ "id": e.id, "name": label, "what": what }] })));
        }
    }
    control::set_enabled(instance, folder, enabled)
}

/// The Kiln entry a switch of `folder` changes (a folder in kiln/mods, or a `.kiln` package on or off) and what it does
/// to players' characters; None for other kinds and names set_enabled refuses or does not find.
struct Switched {
    id: String,
    name: Option<String>,
    enabled: bool,
    effects: super::effects::ModEffects,
}
fn switched(server: &Path, folder: &str) -> Option<Switched> {
    if !control::folder_ok(folder) && !control::hand_placed_ok(folder) {
        return None;
    }
    let on = server.join("kiln/mods").join(folder);
    if crate::mod_package::is_package(Path::new(folder)) {
        let off = crate::engine_mods::server_disabled_root(ModKind::Kiln, server).join(folder);
        let (path, enabled) = if control::package_file(&on) { (on, true) } else if control::package_file(&off) { (off, false) } else { return None };
        let m = crate::mod_package::manifest(&path).ok();
        let id = m.as_ref().map_or_else(|| folder.trim_end_matches(".kiln").to_string(), |m| m.id.clone());
        let name = m.map(|m| m.name).filter(|n| !n.is_empty());
        return Some(Switched { effects: super::effects::of(ModKind::Kiln, &id, &path), id, name, enabled });
    }
    if !on.is_dir() || std::fs::symlink_metadata(&on).is_ok_and(|m| m.file_type().is_symlink()) {
        return None;
    }
    let m = crate::manifest::read_kiln(&on).ok();
    let id = m.as_ref().map_or_else(|| folder.to_string(), |m| m.id.clone());
    let name = m.map(|m| m.name).filter(|n| !n.is_empty());
    Some(Switched { effects: super::effects::of(ModKind::Kiln, &id, &on), id, name, enabled: !on.join(DISABLED).exists() })
}

/// A mod the launcher took off the server, as its backup holds it.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RemovedMod {
    /// Where it was, relative to the server folder (`kiln/mods/night-owl`, `kiln/disabled/kiln/night-owl.kiln`).
    pub path: String,
    pub kind: ModKind,
    pub folder: String,
    pub id: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<String>,
    pub enabled: bool,
    /// Put there by hand (no launcher marker or receipt).
    #[serde(default)]
    pub by_hand: bool,
}

/// A removal Kiln.Admin staged for the next start (the server could not let go of the mod while it ran).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StagedRemoval {
    pub unit: String,
    pub folder: String,
    pub id: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Kept {
    #[serde(flatten)]
    m: RemovedMod,
    /// The launcher's receipt entry for it (a `.kiln` package or an engine copy it placed), put back with it.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    receipt: Option<serde_json::Value>,
}

/// `backup.json` of a server-mods backup.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Record {
    format: u32,
    name: String,
    server: String,
    created: String,
    /// "remove", or "replace" (what an install replaced).
    what: String,
    entries: Vec<Kept>,
    /// Kiln's staged-update state that went with them (paths in the server folder, kept under `files/`).
    #[serde(default)]
    unit_state: Vec<String>,
    #[serde(default)]
    staged: Vec<StagedRemoval>,
}

/// What [`remove`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RemoveResult {
    /// The backup's name (`<data>/backups/server-mods/<name>`): what [`undo`] puts back. None when nothing moved.
    pub backup: Option<String>,
    /// Where the backups are (the folder to show).
    pub backup_dir: Option<PathBuf>,
    /// Off the server now (in the backup).
    pub removed: Vec<RemovedMod>,
    /// Kiln mods the running server unloaded first (with the ones that depend on them).
    pub unloaded: Vec<String>,
    /// Removals Kiln.Admin staged for the next start.
    pub next_start: Vec<StagedRemoval>,
    /// Sentences for the player: a staged update canceled, a kept earlier version that went with it.
    pub notes: Vec<String>,
    pub mods: Vec<ServerMod>,
}

/// What [`undo`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UndoResult {
    /// The mods back on the server.
    pub restored: Vec<RemovedMod>,
    /// Staged removals canceled.
    pub canceled: Vec<String>,
    /// Kiln mods the running server loaded again.
    pub loaded: Vec<String>,
    pub notes: Vec<String>,
    pub mods: Vec<ServerMod>,
}

/// What an install put aside ([`set_aside`]).
#[derive(Debug, Clone, Default)]
pub(super) struct Aside {
    pub backup: Option<String>,
    /// Entries that take the place of a copy that was off: placed off.
    pub keep_off: Vec<LibraryRef>,
}

// ---------------------------------------------------------------- copies

/// The id and version a copy put there by hand says it is (a Kiln folder, a `.kiln` package, a native mod).
pub(super) fn hand_copy_of(kind: ModKind, path: &Path) -> Option<(String, Option<String>)> {
    match kind {
        ModKind::Kiln if crate::mod_package::is_package(path) => crate::mod_package::manifest(path).ok().map(|m| (m.id, Some(m.version))),
        ModKind::Kiln => crate::manifest::read_kiln(path).ok().map(|m| (m.id, Some(m.version))),
        ModKind::Native => crate::manifest::read_native(path).ok().map(|m| (m.id, Some(m.version))),
        _ => None,
    }
}

/// One copy of a Kiln mod on the server: a folder in kiln/mods, or a `.kiln` package on (kiln/mods) or off
/// (kiln/disabled/kiln).
#[derive(Debug, Clone, PartialEq, Eq)]
pub(super) struct KilnCopy {
    pub path: PathBuf,
    pub package: bool,
    pub enabled: bool,
    /// The launcher's copy (a marker, or the receipt's entry for a package).
    pub owned: bool,
    pub version: Option<String>,
}

/// Every copy of Kiln mod `id` on the server (its manifest says the id; unreadable ones are copies of nothing).
pub(super) fn kiln_copies(server: &Path, id: &str, copies: &EngineCopies) -> Result<Vec<KilnCopy>> {
    let on = server.join("kiln/mods");
    let off = crate::engine_mods::server_disabled_root(ModKind::Kiln, server);
    let mut out = Vec::new();
    for d in control::kind_dirs(server, &on, ModKind::Kiln) {
        let Ok(m) = crate::manifest::read_kiln(&d) else { continue };
        if m.id != id { continue; }
        let owned = control::read_marker(&d).is_some_and(|mk| mk.library.kind == ModKind::Kiln && mk.library.id == id);
        out.push(KilnCopy { enabled: !d.join(DISABLED).exists(), path: d, package: false, owned, version: Some(m.version) });
    }
    for (dir, enabled) in [(&on, true), (&off, false)] {
        crate::engine_mods::refuse_symlink_path(server, dir)?;
        for p in std::fs::read_dir(dir).into_iter().flatten().flatten().map(|e| e.path()).filter(|p| control::package_file(p)) {
            let Ok(m) = crate::mod_package::manifest(&p) else { continue };
            if m.id != id { continue; }
            out.push(KilnCopy { owned: control::package_owner(copies, &p).is_some(), path: p, package: true, enabled, version: Some(m.version) });
        }
    }
    Ok(out)
}

/// Whether Kiln loads a mod whose copies are these (the folder-wins rule): a folder decides (on unless `.disabled`);
/// without one, a package in kiln/mods is on; only switched-off packages are off.
pub(super) fn copies_on(copies: &[KilnCopy]) -> bool {
    let folders: Vec<&KilnCopy> = copies.iter().filter(|c| !c.package).collect();
    if !folders.is_empty() {
        return folders.iter().any(|c| c.enabled);
    }
    copies.iter().any(|c| c.enabled)
}

/// `kiln/mods/night-owl` for a place in the server folder.
fn rel(server: &Path, p: &Path) -> String {
    p.strip_prefix(server).unwrap_or(p).components().map(|c| c.as_os_str().to_string_lossy()).collect::<Vec<_>>().join("/")
}

/// A place in the server folder that Kiln's own receipt lists (it is installed and updated with Kiln).
fn part_of_kiln(server: &Path, rel: &str) -> Result<bool> {
    let lower = rel.to_ascii_lowercase();
    Ok(crate::install::read_receipt(server)?.is_some_and(|r| r.files.iter().any(|f| {
        let p = f.path.to_ascii_lowercase();
        p == lower || p.starts_with(&format!("{lower}/"))
    })))
}

/// (0.2.0-dev.32.26 review) Why the copy at `path` of mod `id` is Kiln's own (Kiln.Admin, or a place Kiln's receipt
/// lists): it comes and goes with Kiln, so the Mods page never removes it nor replaces it with a Library copy.
pub(super) fn kiln_owned(server: &Path, kind: ModKind, id: &str, path: &Path) -> Result<Option<String>> {
    if control::refuse_admin_mod(kind, id, path, false).is_err() {
        return Ok(Some("Kiln.Admin is part of Kiln: it is installed and updated with Kiln, not from the Library.".into()));
    }
    let r = rel(server, path);
    Ok(part_of_kiln(server, &r)?.then(|| format!("{r} is part of Kiln: it is installed and updated with Kiln, not from the Library.")))
}

/// One mod the page named, found on the server.
#[derive(Debug, Clone)]
struct Located {
    path: PathBuf,
    rel: String,
    kind: ModKind,
    folder: String,
    id: String,
    name: Option<String>,
    version: Option<String>,
    enabled: bool,
    package: bool,
    owned: bool,
    effects: super::effects::ModEffects,
}

impl Located {
    fn removed(&self) -> RemovedMod {
        RemovedMod { path: self.rel.clone(), kind: self.kind, folder: self.folder.clone(), id: self.id.clone(), name: self.name.clone(),
            version: self.version.clone(), enabled: self.enabled, by_hand: !self.owned }
    }
    /// The unit Kiln's staged updates know it by (a Kiln entry: `mod.<folder or file>`).
    fn unit(&self) -> Option<String> {
        (self.kind == ModKind::Kiln).then(|| format!("mod.{}", self.folder))
    }
    /// A running Kiln would have it loaded: a Kiln entry in kiln/mods, on, and not a package a folder of its id beats.
    fn loadable(&self, server: &Path) -> bool {
        self.kind == ModKind::Kiln && self.enabled && self.path.parent() == Some(server.join("kiln/mods").as_path())
            && !(self.package && control::folder_wins(server, &self.id))
    }
}

fn locate(server: &Path, t: &ModTarget, copies: &EngineCopies) -> Result<Located> {
    let folder = t.folder.as_str();
    if !control::folder_ok(folder) && !control::hand_placed_ok(folder) {
        return Err(Error::invalid(format!("{folder:?} is not a mod folder name")));
    }
    let kind = t.kind.unwrap_or(ModKind::Kiln);
    let at = |path: PathBuf, id: String, name: Option<String>, version: Option<String>, enabled: bool, package: bool, owned: bool| Located {
        rel: rel(server, &path), effects: super::effects::of(kind, &id, &path), path, kind, folder: folder.to_string(), id, name, version,
        enabled, package, owned,
    };
    let not_found = || Error::not_found(format!("No mod {folder} on this server (it may have changed: read the list again)."));
    match kind {
        ModKind::Kiln if crate::mod_package::is_package(Path::new(folder)) => {
            let on = server.join("kiln/mods").join(folder);
            let off = crate::engine_mods::server_disabled_root(kind, server).join(folder);
            for p in [&on, &off] { crate::engine_mods::refuse_symlink_path(server, p)?; }
            let (path, enabled) = match (control::package_file(&on), control::package_file(&off)) {
                (true, true) => return Err(Error::new(ErrorCode::Conflict, format!("both on and off copies of {folder} exist"))),
                (true, false) => (on, true),
                (false, true) => (off, false),
                (false, false) => return Err(not_found()),
            };
            let m = crate::mod_package::manifest(&path).ok();
            let owned = control::package_owner(copies, &path).is_some();
            Ok(at(path, m.as_ref().map_or_else(|| folder.trim_end_matches(".kiln").to_string(), |m| m.id.clone()),
                m.as_ref().map(|m| m.name.clone()).filter(|n| !n.is_empty()), m.map(|m| m.version), enabled, true, owned))
        }
        ModKind::Kiln | ModKind::Native => {
            let d = control::root(server, kind)?.join(folder);
            crate::engine_mods::refuse_symlink_path(server, &d)?;
            if !d.is_dir() { return Err(not_found()); }
            let (id, name, version) = if kind == ModKind::Kiln {
                crate::manifest::read_kiln(&d).map(|m| (m.id, Some(m.name).filter(|n| !n.is_empty()), Some(m.version))).unwrap_or((folder.to_string(), None, None))
            } else {
                crate::manifest::read_native(&d).map(|m| (m.id, m.name, Some(m.version))).unwrap_or((folder.to_string(), None, None))
            };
            let owned = control::read_marker(&d).is_some_and(|m| m.library.kind == kind);
            Ok(at(d.clone(), id, name, version, !d.join(DISABLED).exists(), false, owned))
        }
        k if control::server_kinds().any(|s| s == k) => {
            let mut found = Vec::new();
            for (place, enabled) in [(control::root(server, k)?, true), (crate::engine_mods::server_disabled_root(k, server), false)] {
                let d = place.join(folder);
                crate::engine_mods::refuse_symlink_path(server, &d)?;
                if d.is_dir() && !control::loader_folder(server, &d)
                    && (control::read_marker(&d).is_some_and(|m| m.library.kind == k) || crate::engine_mods::folder_is(k, &d)) {
                    found.push((d, enabled));
                }
            }
            if found.len() > 1 {
                return Err(Error::new(ErrorCode::Conflict, format!("{folder} is both on and off for {}", k.as_str())));
            }
            let Some((d, enabled)) = found.pop() else { return Err(not_found()) };
            let (id, version, name) = crate::engine_mods::identity(&d);
            let owned = control::owned_engine(server, &d, k, copies)?;
            Ok(at(d, if id.is_empty() { folder.to_string() } else { id }, name, version, enabled, false, owned))
        }
        k => Err(Error::new(ErrorCode::Unsupported, format!("{} mods are not on servers", k.as_str()))),
    }
}

// ---------------------------------------------------------------- moving

/// Moves a mod folder or file to `dst` (a backup, or back from one). One rename on the same disk; to another disk it is
/// parked beside itself first (a file in use refuses before anything moved), copied, then the parked copy deleted.
fn move_into(src: &Path, dst: &Path) -> Result<()> {
    if let Some(p) = dst.parent() {
        std::fs::create_dir_all(p).map_err(io_at(p, "creating"))?;
    }
    match std::fs::rename(src, dst) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == std::io::ErrorKind::CrossesDevices => {
            let parked = src.with_file_name(format!(".kiln-remove-{}", crate::hash::hex(&crate::util::random_bytes::<6>()?)));
            std::fs::rename(src, &parked).map_err(io_at(src, "moving"))?;
            let copied = if parked.is_dir() {
                crate::util::copy_tree(&parked, dst).and_then(|_| crate::durable::flush_contents(dst))
            } else {
                std::fs::copy(&parked, dst).map(|_| ()).map_err(io_at(dst, "copying to"))
            };
            if let Err(e) = copied {
                let _ = if dst.is_dir() { std::fs::remove_dir_all(dst) } else { std::fs::remove_file(dst) };
                let _ = std::fs::rename(&parked, src);
                return Err(e);
            }
            // the copy is whole: a parked leftover the delete could not take is hidden (a dot name) and harmless
            let _ = if parked.is_dir() { std::fs::remove_dir_all(&parked) } else { std::fs::remove_file(&parked) };
            Ok(())
        }
        Err(e) => Err(io_at(src, "moving")(e)),
    }
}

fn copy_into(src: &Path, dst: &Path) -> Result<()> {
    if let Some(p) = dst.parent() {
        std::fs::create_dir_all(p).map_err(io_at(p, "creating"))?;
    }
    if src.is_dir() { crate::util::copy_tree(src, dst).map(|_| ()) } else { std::fs::copy(src, dst).map(|_| ()).map_err(io_at(dst, "copying to")) }
}

fn delete(p: &Path) -> Result<()> {
    if p.is_dir() { std::fs::remove_dir_all(p).map_err(io_at(p, "deleting")) } else { std::fs::remove_file(p).map_err(io_at(p, "deleting")) }
}

fn backups_root(dirs: &DataDirs) -> PathBuf {
    dirs.backups().join(BACKUP_DIR)
}

/// A new backup folder `<server>-<time>` (`-2`, `-3` when one was made in the same second).
fn new_backup(dirs: &DataDirs, server_id: &str) -> Result<(String, PathBuf)> {
    super::instance::validate_name(server_id)?;
    let root = backups_root(dirs);
    std::fs::create_dir_all(&root).map_err(io_at(&root, "creating"))?;
    crate::engine_mods::refuse_symlink_path(&dirs.root, &root)?;
    let base = format!("{server_id}-{}", crate::util::ts_compact(crate::util::now_unix()));
    for n in 1..1000 {
        let name = if n == 1 { base.clone() } else { format!("{base}-{n}") };
        let dir = root.join(&name);
        match std::fs::create_dir(&dir) {
            Ok(()) => return Ok((name, dir)),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(io_at(&dir, "creating")(e)),
        }
    }
    Err(Error::new(ErrorCode::Conflict, "too many backups in one second"))
}

fn save_record(dir: &Path, r: &Record) -> Result<()> {
    crate::util::write_json_atomic(&dir.join(RECORD), r)?;
    crate::durable::flush_file(&dir.join(RECORD))
}

/// A backup's folder, checked: a plain name of this server's.
fn backup_dir(dirs: &DataDirs, server_id: &str, name: &str) -> Result<PathBuf> {
    let plain = !name.is_empty() && name.len() <= 120 && !name.starts_with('.')
        && name.bytes().all(|b| b.is_ascii_alphanumeric() || b"-_.".contains(&b));
    if !plain || !name.starts_with(&format!("{server_id}-")) {
        return Err(Error::invalid(format!("{name:?} is not a backup of {server_id}'s mods")));
    }
    let dir = backups_root(dirs).join(name);
    crate::engine_mods::refuse_symlink_path(&dirs.root, &dir)?;
    if !dir.join(RECORD).is_file() {
        return Err(Error::not_found(format!("No backup {name} (it may have been put back already).")));
    }
    Ok(dir)
}

// ---------------------------------------------------------------- the running server

fn call(live: &crate::admin::client::AdminClient, op: &str, args: serde_json::Value) -> Result<serde_json::Value> {
    let serde_json::Value::Object(a) = args else { unreachable!("an object") };
    live.call(op, a)
}

/// `mod_unload`: the ids unloaded (the mod and those that depend on it).
fn unload(live: &crate::admin::client::AdminClient, id: &str) -> Result<Vec<String>> {
    let r = call(live, "mod_unload", serde_json::json!({ "id": id }))?;
    if r.get("ok").and_then(|v| v.as_bool()) == Some(false) {
        let why = r.get("message").and_then(|m| m.as_str()).unwrap_or("Kiln did not unload it");
        // not loaded in this run (added after the start, failed, skipped): nothing holds it
        if why.ends_with("is not loaded") {
            return Ok(Vec::new());
        }
        return Err(Error::new(ErrorCode::Conflict, why.to_string()));
    }
    let mut ids: Vec<String> = r.get("affected").and_then(|a| a.as_array()).map(|a| a.iter().filter_map(|x| x.as_str().map(String::from)).collect()).unwrap_or_default();
    if !ids.iter().any(|x| x == id) { ids.insert(0, id.to_string()); }
    Ok(ids)
}

fn by() -> String {
    format!("kiln-launcher {}", crate::VERSION)
}

/// A staged change's version, for the player's sentence.
fn staged_says(dir: &Path) -> (Option<String>, bool) {
    let v: Option<serde_json::Value> = crate::util::read_json(&dir.join("staged.json")).ok().flatten();
    let version = v.as_ref().and_then(|v| v.get("version")).and_then(|x| x.as_str()).filter(|s| !s.is_empty()).map(String::from);
    let remove = v.as_ref().and_then(|v| v.get("remove")).and_then(|x| x.as_bool()) == Some(true);
    (version, remove)
}

/// Ends unit `mod.<name>`'s staged state: its staged update (or removal) and rollback request (canceled through
/// Kiln.Admin while the server runs, after a copy into the backup), its kept earlier version, probation and attempts
/// (moved into the backup). Without this the next start could bring the mod back (a staged update, a rollback, an
/// automatic rollback of a failed update).
fn end_unit(server: &Path, name: &str, label: &str, files: &Path, live: Option<&crate::admin::client::AdminClient>,
            unit_state: &mut Vec<String>, notes: &mut Vec<String>) -> Result<()> {
    let unit = format!("mod.{name}");
    let staged = server.join(STAGED);
    let cancelable = [staged.join("mods").join(name), staged.join("rollback").join(format!("{unit}.json"))];
    let others = [staged.join("previous/mods").join(name), staged.join("probation").join(format!("{unit}.json")), staged.join("attempts").join(&unit)];
    let mut cancel = false;
    for (i, p) in cancelable.iter().chain(others.iter()).enumerate() {
        crate::engine_mods::refuse_symlink_path(server, p)?;
        if std::fs::symlink_metadata(p).is_err() { continue; }
        let r = rel(server, p);
        match i {
            0 => {
                let (version, remove) = staged_says(p);
                notes.push(if remove { format!("A removal of {label} staged for the next start was canceled.") }
                    else { format!("A staged update of {label}{} was canceled.", version.map(|v| format!(" to {v}")).unwrap_or_default()) });
            }
            1 => notes.push(format!("A rollback of {label} requested for the next start was canceled.")),
            2 => notes.push(format!("The earlier version of {label} kept for a rollback went with it.")),
            _ => {}
        }
        if i < 2 && live.is_some() {
            copy_into(p, &files.join(&r))?;
            cancel = true;
        } else {
            move_into(p, &files.join(&r))?;
        }
        unit_state.push(r);
    }
    if cancel {
        // Kiln.Admin's own cancel (its staging gate); an older one without the op: the copies are kept, the originals go
        let done = live.map(|l| call(l, "update_cancel", serde_json::json!({ "unit": unit })));
        if !matches!(done, Some(Ok(_))) {
            for p in &cancelable {
                if std::fs::symlink_metadata(p).is_ok() { delete(p)?; }
            }
        }
    }
    Ok(())
}

/// The staged updates (other units) that would install Kiln mod `id` again at the next start.
fn staged_installs_of(server: &Path, id: &str) -> Vec<String> {
    let dir = server.join(STAGED).join("mods");
    let mut out = Vec::new();
    for e in std::fs::read_dir(&dir).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if name.starts_with('.') || !e.path().is_dir() { continue; }
        let v: Option<serde_json::Value> = crate::util::read_json(&e.path().join("staged.json")).ok().flatten();
        let Some(v) = v else { continue };
        let same = v.get("id").and_then(|x| x.as_str()) == Some(id);
        let remove = v.get("remove").and_then(|x| x.as_bool()) == Some(true);
        if same && !remove { out.push(name); }
    }
    out.sort();
    out
}

// ---------------------------------------------------------------- remove

/// Takes `targets` off the server into one new backup (see the module's words). Checked first as a whole: Kiln.Admin
/// and Kiln's own files are refused, as are a running server's native and engine mods, and a running server's loaded
/// Kiln mod when Kiln.Admin does not answer; nothing changes then. A failure part way leaves the backup of what moved
/// (the error's detail names it).
pub fn remove(dirs: &DataDirs, instance: &ServerInstance, targets: &[ModTarget], opts: RemoveOptions, progress: &mut dyn Progress) -> Result<RemoveResult> {
    if targets.is_empty() {
        return Err(Error::invalid("Nothing to remove."));
    }
    // a rented server's mirror (rented::ops): the change's own backup keeps what goes, and nothing runs there
    let mirror = instance.runner == ServerRunner::Rented;
    let server = instance.local_dir()?.to_path_buf();
    let _lock = control::server_library_lock(&server)?;
    let mut copies = control::engine_copies(&server)?;
    let running = !mirror && super::run::pid(instance).is_some();
    // 1. every target found and checked before anything changes
    let mut found: Vec<Located> = Vec::new();
    for t in targets {
        let l = locate(&server, t, &copies)?;
        if found.iter().any(|f| f.path == l.path) { continue; }
        control::refuse_admin_mod(l.kind, &l.id, &l.path, false)?;
        if part_of_kiln(&server, &l.rel)? {
            return Err(Error::new(ErrorCode::Refused, format!("{} is part of Kiln: it is updated and removed with Kiln.", l.rel)));
        }
        let label = l.name.clone().unwrap_or_else(|| l.id.clone());
        if l.kind.is_engine() {
            control::refuse_running_engine(running || control::engine_running(&server)?)?;
        }
        if l.kind == ModKind::Native && running {
            return Err(Error::new(ErrorCode::GameRunning, format!("Stop the server first: {label} is a native mod, and its DLL stays loaded while the server runs.")));
        }
        if let Some(unit) = l.unit() && server.join(STAGED).join("tx").join(&unit).exists() {
            return Err(Error::new(ErrorCode::Conflict, format!("A staged change of {label} was interrupted: start the server once so Kiln finishes it, then remove it.")));
        }
        found.push(l);
    }
    // what the player says yes to first: copies put there by hand, mods that change skill costs
    let by_hand: Vec<String> = if opts.by_hand { Vec::new() } else {
        found.iter().filter(|l| !l.owned).map(|l| l.name.clone().unwrap_or_else(|| l.id.clone())).collect()
    };
    let costs: Vec<serde_json::Value> = if opts.skill_costs { Vec::new() } else {
        found.iter().filter(|l| !l.effects.skill_costs.is_empty()).map(|l| serde_json::json!({
            "id": l.id, "name": l.name.clone().unwrap_or_else(|| l.id.clone()), "where": l.effects.skill_costs })).collect()
    };
    if !by_hand.is_empty() || !costs.is_empty() {
        let mut said = Vec::new();
        if !by_hand.is_empty() {
            said.push(format!("{} was put on the server by hand (it goes to the launcher's backups)", by_hand.join(", ")));
        }
        for c in &costs {
            said.push(format!("{} changes skill costs: {SKILL_COSTS_WARNING}", c["name"].as_str().unwrap_or("")));
        }
        return Err(Error::new(ErrorCode::ConsentRequired, format!("Confirm first. {}", said.join(". ")))
            .with_detail(serde_json::json!({ "byHand": by_hand, "skillCosts": costs })));
    }
    let live = if running { control::admin(instance) } else { None };
    if running && live.is_none()
        && let Some(l) = found.iter().find(|l| l.loadable(&server))
    {
        return Err(Error::new(ErrorCode::GameRunning, format!(
            "Stop the server first: Kiln.Admin doesn't answer, so {} can't be unloaded while the server runs.", l.name.as_deref().unwrap_or(&l.id))));
    }
    if mirror {
        let mut out = RemoveResult { backup: None, backup_dir: None, removed: Vec::new(), unloaded: Vec::new(), next_start: Vec::new(), notes: Vec::new(), mods: Vec::new() };
        for l in &found {
            delete(&l.path)?;
            if copies.remove(&l.path).is_some() {
                control::save_engine_copies(&server, &copies)?;
            }
            out.removed.push(l.removed());
        }
        out.mods = control::mods(instance)?;
        return Ok(out);
    }
    // 2. the backup, then each mod into it
    let (name, dir) = new_backup(dirs, &instance.id)?;
    let files = dir.join("files");
    let mut record = Record { format: 1, name: name.clone(), server: instance.id.clone(), created: crate::util::now_rfc3339(), what: "remove".into(),
        entries: Vec::new(), unit_state: Vec::new(), staged: Vec::new() };
    let mut out = RemoveResult { backup: None, backup_dir: None, removed: Vec::new(), unloaded: Vec::new(), next_start: Vec::new(), notes: Vec::new(), mods: Vec::new() };
    let r = (|| -> Result<()> {
        for (i, l) in found.iter().enumerate() {
            if progress.canceled() { return Err(Error::new(ErrorCode::Canceled, "canceled")); }
            progress.report(Some(i as f32 / found.len() as f32), &format!("removing {}", l.rel));
            let label = l.name.clone().unwrap_or_else(|| l.id.clone());
            let mut unloaded_now = false;
            if let (true, Some(c)) = (l.loadable(&server), live.as_ref()) {
                match unload(c, &l.id) {
                    Ok(ids) => {
                        for x in ids {
                            if !out.unloaded.contains(&x) { out.unloaded.push(x); }
                        }
                        unloaded_now = true;
                    }
                    Err(e) => {
                        // the running server can't let go of it now: Kiln removes it at the next start
                        progress.report(None, &format!("mod_unload {}: {}", l.id, e.message));
                        stage_removal(&server, l, &label, c, &files, &mut record, &mut out)?;
                        save_record(&dir, &record)?;
                        continue;
                    }
                }
            }
            if l.unit().is_some() {
                end_unit(&server, &l.folder, &label, &files, live.as_ref(), &mut record.unit_state, &mut out.notes)?;
            }
            // a launcher engine copy: the files the mod wrote into it are kept for its next add, as sync's removal keeps them
            if l.kind.is_engine() && l.owned
                && let Some(player) = control::engine_player_files(&server, &l.path, l.kind, &copies, Some(dirs))?
                && let Some(said) = crate::engine_mods::keep_player_files(&server, &l.path, l.kind, &l.id, &player)?
            {
                progress.report(None, &said);
            }
            if let Err(e) = move_into(&l.path, &files.join(&l.rel)) {
                if let (true, Some(c)) = (unloaded_now, live.as_ref()) {
                    // a file of it is still in use: Kiln removes it at the next start instead
                    progress.report(None, &format!("moving {}: {}", l.rel, e.message));
                    stage_removal(&server, l, &label, c, &files, &mut record, &mut out)?;
                    save_record(&dir, &record)?;
                    continue;
                }
                return Err(e);
            }
            let receipt = copies.remove(&l.path).map(|c| serde_json::to_value(c)).transpose()?;
            if receipt.is_some() {
                control::save_engine_copies(&server, &copies)?;
            }
            record.entries.push(Kept { m: l.removed(), receipt });
            out.removed.push(l.removed());
            save_record(&dir, &record)?;
        }
        // 3. a staged update that would install a removed Kiln mod again, when no copy of it is left
        let mut ids: Vec<(&str, String)> = found.iter().filter(|l| l.kind == ModKind::Kiln && out.removed.iter().any(|r| r.path == l.rel))
            .map(|l| (l.id.as_str(), l.name.clone().unwrap_or_else(|| l.id.clone()))).collect();
        ids.dedup();
        for (id, label) in ids {
            if !kiln_copies(&server, id, &copies)?.is_empty() { continue; }
            for unit_folder in staged_installs_of(&server, id) {
                end_unit(&server, &unit_folder, &label, &files, live.as_ref(), &mut record.unit_state, &mut out.notes)?;
            }
        }
        save_record(&dir, &record)
    })();
    if let Some(c) = live {
        c.shutdown();
    }
    let kept_any = !record.entries.is_empty() || !record.staged.is_empty() || !record.unit_state.is_empty();
    if !kept_any {
        let _ = std::fs::remove_dir_all(&dir);
    }
    if let Err(e) = r {
        if kept_any {
            // what went into the backup before the stop (a mod, or the staged state that goes first) is Undo's to put
            // back: its record says so
            let _ = save_record(&dir, &record);
            return Err(e.with_detail(serde_json::json!({ "backup": name })));
        }
        return Err(e);
    }
    if kept_any {
        out.backup = Some(name);
        out.backup_dir = Some(dir);
    }
    progress.report(Some(1.0), "removed");
    out.mods = control::mods(instance)?;
    Ok(out)
}

/// Kiln.Admin stages `l`'s removal for the next start (`update_remove`); its unit's other staged state ends first (a
/// unit takes one staged change).
fn stage_removal(server: &Path, l: &Located, label: &str, c: &crate::admin::client::AdminClient, files: &Path, record: &mut Record,
                 out: &mut RemoveResult) -> Result<()> {
    end_unit(server, &l.folder, label, files, Some(c), &mut record.unit_state, &mut out.notes)?;
    call(c, "update_remove", serde_json::json!({ "folder": l.folder, "id": l.id, "label": "removed on the launcher's Mods page", "by": by() }))
        .map_err(|e| Error::new(ErrorCode::GameRunning, format!("Stop the server first: {label} can't be removed while it runs ({}).", e.message)))?;
    let s = StagedRemoval { unit: format!("mod.{}", l.folder), folder: l.folder.clone(), id: l.id.clone(), name: l.name.clone() };
    record.staged.push(s.clone());
    out.next_start.push(s);
    Ok(())
}

// ---------------------------------------------------------------- undo

/// Puts back what backup `name` holds (a [`remove`], or what an install replaced): each mod at its place when that place
/// is free (else it stays in the backup, and a note says why), its receipt entry, its unit's staged state; a staged
/// removal is canceled. A running server loads the Kiln mods put back. The backup goes when everything is back.
pub fn undo(dirs: &DataDirs, instance: &ServerInstance, name: &str, progress: &mut dyn Progress) -> Result<UndoResult> {
    let dir = backup_dir(dirs, &instance.id, name)?;
    let mut record: Record = crate::util::read_json(&dir.join(RECORD))?.ok_or_else(|| Error::not_found(format!("No backup {name}.")))?;
    if record.server != instance.id {
        return Err(Error::invalid(format!("{name} is another server's backup")));
    }
    let server = instance.local_dir()?.to_path_buf();
    let _lock = control::server_library_lock(&server)?;
    let mut copies = control::engine_copies(&server)?;
    let running = super::run::pid(instance).is_some();
    if running && record.entries.iter().any(|e| e.m.kind.is_engine()) {
        control::refuse_running_engine(true)?;
    }
    let live = if running { control::admin(instance) } else { None };
    let files = dir.join("files");
    let mut out = UndoResult { restored: Vec::new(), canceled: Vec::new(), loaded: Vec::new(), notes: Vec::new(), mods: Vec::new() };
    let r = (|| -> Result<()> {
        // 1. staged removals: canceled (still waiting), else Kiln removed it at a start already
        let mut left_staged = Vec::new();
        for s in std::mem::take(&mut record.staged) {
            let label = s.name.clone().unwrap_or_else(|| s.id.clone());
            let staged = server.join(STAGED).join("mods").join(&s.folder);
            let waiting = staged_says(&staged).1;
            let canceled = if !waiting {
                false
            } else if let Some(c) = live.as_ref() {
                call(c, "update_cancel", serde_json::json!({ "unit": s.unit })).is_ok()
            } else {
                move_into(&staged, &files.join("canceled").join(rel(&server, &staged))).is_ok()
            };
            if canceled {
                out.canceled.push(s.unit.clone());
            } else if waiting {
                out.notes.push(format!("The removal of {label} staged for the next start could not be canceled now, so this backup keeps it: try Undo again in a moment."));
                left_staged.push(s);
            } else {
                out.notes.push(format!("Kiln removed {label} at a start already: it is kept as its earlier version (kiln/staged/previous/mods/{}).", s.folder));
            }
        }
        record.staged = left_staged;
        // 2. the mods, each at its place when that is free
        let mut left = Vec::new();
        for (i, k) in std::mem::take(&mut record.entries).into_iter().enumerate() {
            progress.report(None, &format!("putting back {} ({})", k.m.path, i + 1));
            let label = k.m.name.clone().unwrap_or_else(|| k.m.id.clone());
            let src = files.join(&k.m.path);
            let dst = server.join(&k.m.path);
            crate::engine_mods::refuse_symlink_path(&server, &dst)?;
            if std::fs::symlink_metadata(&src).is_err() {
                out.notes.push(format!("{label}: its copy is not in the backup any more."));
                continue;
            }
            let taken = std::fs::symlink_metadata(&dst).is_ok()
                || (k.m.kind == ModKind::Kiln && crate::mod_package::is_package(&dst) && {
                    // a package's other place (switched on or off since)
                    let other = if dst.starts_with(server.join("kiln/mods")) { crate::engine_mods::server_disabled_root(ModKind::Kiln, &server).join(&k.m.folder) }
                        else { server.join("kiln/mods").join(&k.m.folder) };
                    std::fs::symlink_metadata(other).is_ok()
                });
            if taken {
                out.notes.push(format!("{label}: {} is on the server again, so the backup's copy stays in the backup.", k.m.path));
                left.push(k);
                continue;
            }
            move_into(&src, &dst)?;
            if let Some(v) = &k.receipt
                && let Ok(c) = serde_json::from_value::<control::EngineCopy>(v.clone())
            {
                copies.insert(dst.clone(), c);
                control::save_engine_copies(&server, &copies)?;
            }
            out.restored.push(k.m.clone());
            if let Some(c) = live.as_ref()
                && k.m.kind == ModKind::Kiln && k.m.enabled && dst.parent() == Some(server.join("kiln/mods").as_path())
                && !(crate::mod_package::is_package(&dst) && control::folder_wins(&server, &k.m.id))
            {
                match call(c, "mod_load", serde_json::json!({ "folder": k.m.folder })) {
                    Ok(_) => out.loaded.push(k.m.id.clone()),
                    Err(e) => out.notes.push(format!("{label} is back and loads at the next start ({}).", e.message)),
                }
            }
        }
        record.entries = left;
        // 3. Kiln's staged state of those mods, where nothing took its place since
        let mut left_state = Vec::new();
        for r in std::mem::take(&mut record.unit_state) {
            let src = files.join(&r);
            let dst = server.join(&r);
            if std::fs::symlink_metadata(&src).is_err() { continue; }
            if std::fs::symlink_metadata(&dst).is_ok() {
                out.notes.push(format!("{r} is on the server again, so the backup keeps the one it holds."));
                left_state.push(r);
                continue;
            }
            crate::engine_mods::refuse_symlink_path(&server, &dst)?;
            move_into(&src, &dst)?;
        }
        record.unit_state = left_state;
        Ok(())
    })();
    if let Some(c) = live {
        c.shutdown();
    }
    // Kiln's staged state that could not go back (a kept earlier version is a whole copy of the mod) keeps the backup too
    let done = record.entries.is_empty() && record.staged.is_empty() && record.unit_state.is_empty();
    if done {
        let _ = std::fs::remove_dir_all(&dir);
    } else {
        save_record(&dir, &record)?;
    }
    r?;
    out.mods = control::mods(instance)?;
    progress.report(Some(1.0), "put back");
    Ok(out)
}

// ---------------------------------------------------------------- an install's replaced copies

/// Before an install ([`super::add::add_with`]): the copies its items replace besides the launcher's own (`by_hand`
/// targets, `also_replaces`) go into a new backup (a rented server's mirror: deleted there, its change's own backup
/// keeps them). A running server unloads those it has loaded first. Items that take the place of a copy that was off
/// come back in `keep_off`.
pub(super) fn set_aside(dirs: &DataDirs, instance: &ServerInstance, items: &[ServerAddItem], progress: &mut dyn Progress) -> Result<Aside> {
    let server = instance.local_dir()?.to_path_buf();
    let copies = control::engine_copies(&server)?;
    let mut aside = Aside::default();
    let mut goes: Vec<(PathBuf, &ServerAddItem)> = Vec::new();
    for i in items.iter().filter(|i| matches!(i.action, AddAction::New | AddAction::Update)) {
        if let Some(to) = &i.to {
            let t = server.join(to);
            let owned = if crate::mod_package::is_package(&t) { control::package_owner(&copies, &t).is_some() }
                else { control::read_marker(&t).is_some_and(|m| m.library.kind == i.entry.kind && m.library.id == i.entry.id) };
            // a copy put there by hand; or a package at the target while other copies of the id go too (the new
            // package is placed on or off as the copies say: super::add::plan_one)
            let hand = i.by_hand && !owned && !i.entry.kind.is_engine();
            let package = crate::mod_package::is_package(&t) && !i.also_replaces.is_empty();
            if std::fs::symlink_metadata(&t).is_ok() && (hand || package) {
                goes.push((t, i));
            }
        }
        for a in &i.also_replaces {
            goes.push((server.join(a), i));
        }
        if i.stays_off {
            aside.keep_off.push(i.entry.clone());
        }
    }
    if goes.is_empty() {
        return Ok(aside);
    }
    let mirror = instance.runner == ServerRunner::Rented;
    let running = !mirror && super::run::pid(instance).is_some();
    let live = if running { control::admin(instance) } else { None };
    let mut found = Vec::new();
    for (p, i) in &goes {
        crate::engine_mods::refuse_symlink_path(&server, p)?;
        let folder = p.file_name().and_then(|n| n.to_str()).unwrap_or("").to_string();
        let kind = if p.starts_with(server.join("kiln/native")) { ModKind::Native } else { ModKind::Kiln };
        let l = locate(&server, &ModTarget { kind: Some(kind), folder }, &copies)?;
        if l.path != *p { continue; }
        if running && l.loadable(&server) && live.is_none() {
            return Err(Error::new(ErrorCode::GameRunning, format!("Stop the server first: Kiln.Admin doesn't answer, so {} can't be unloaded while the server runs.", i.name)));
        }
        found.push(l);
    }
    if mirror {
        let mut copies = copies;
        for l in &found {
            delete(&l.path)?;
            if copies.remove(&l.path).is_some() {
                control::save_engine_copies(&server, &copies)?;
            }
        }
        return Ok(aside);
    }
    let (name, dir) = new_backup(dirs, &instance.id)?;
    let files = dir.join("files");
    let mut copies = copies;
    let mut record = Record { format: 1, name: name.clone(), server: instance.id.clone(), created: crate::util::now_rfc3339(), what: "replace".into(),
        entries: Vec::new(), unit_state: Vec::new(), staged: Vec::new() };
    let mut notes = Vec::new();
    let r = (|| -> Result<()> {
        for l in &found {
            let label = l.name.clone().unwrap_or_else(|| l.id.clone());
            if let (true, Some(c)) = (l.loadable(&server), live.as_ref()) {
                unload(c, &l.id).map_err(|e| Error::new(ErrorCode::GameRunning,
                    format!("Stop the server first: {label} can't be unloaded now ({}).", e.message)))?;
            }
            // another entry's unit (a folder a package replaces): its staged state ends with it; the same entry
            // replaced in place keeps its unit
            let in_place = goes.iter().any(|(p, i)| *p == l.path && i.to.as_deref() == Some(l.rel.as_str()));
            if l.kind == ModKind::Kiln && !in_place {
                end_unit(&server, &l.folder, &label, &files, live.as_ref(), &mut record.unit_state, &mut notes)?;
            }
            progress.report(None, &format!("keeping {} in the launcher's backups", l.rel));
            move_into(&l.path, &files.join(&l.rel))?;
            let receipt = copies.remove(&l.path).map(|c| serde_json::to_value(c)).transpose()?;
            if receipt.is_some() {
                control::save_engine_copies(&server, &copies)?;
            }
            record.entries.push(Kept { m: l.removed(), receipt });
            save_record(&dir, &record)?;
        }
        Ok(())
    })();
    if let Some(c) = live {
        c.shutdown();
    }
    for n in notes {
        progress.report(None, &n);
    }
    if record.entries.is_empty() && record.unit_state.is_empty() {
        let _ = std::fs::remove_dir_all(&dir);
        r?;
        return Ok(aside);
    }
    if let Err(e) = r {
        let _ = undo(dirs, instance, &name, &mut crate::task::NoProgress);
        return Err(e);
    }
    aside.backup = Some(name);
    Ok(aside)
}

// ---------------------------------------------------------------- match a profile

/// A server mod a match takes off (not in the profile, or off there).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MatchRemoval {
    pub kind: ModKind,
    pub folder: String,
    pub id: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub version: Option<String>,
    /// Put there by hand.
    pub by_hand: bool,
    /// Its manifest says side `server`: a player's profile rarely has it (Kilnwarden, say), so a match leaves it unless
    /// the player ticks it.
    pub server_only: bool,
    /// The profile has it, switched off.
    pub off_in_profile: bool,
    /// It changes skill costs (super::effects): the preview warns, and the removal asks.
    #[serde(default, skip_serializing_if = "super::effects::ModEffects::is_empty")]
    pub effects: super::effects::ModEffects,
}

/// What makes a server's mods match a profile ([`match_plan`]). Nothing changes until the page applies it: removals
/// ([`remove`]), then the install ([`super::add::add_with`]).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MatchPlan {
    pub profile_id: String,
    pub profile: String,
    /// New on the server, or another version (`by_hand`: replaces a copy put there by hand).
    pub add: Vec<ServerAddItem>,
    /// There already as the profile has it.
    pub same: Vec<ServerAddItem>,
    pub remove: Vec<MatchRemoval>,
    /// Made for the game client only: not needed on a server.
    pub not_needed: Vec<ServerAddItem>,
    /// Can't go on a server for another reason (`reason`), or not in the Library any more.
    pub refused: Vec<ServerAddItem>,
    pub running: bool,
}

/// The plan that makes `instance`'s mods the server side of profile `profile_id`: its enabled mods a server runs go in
/// at the profile's versions; the server's other mods (not Kiln's own) come off. Client-only mods are listed as not
/// needed on a server.
pub fn match_plan(dirs: &DataDirs, instance: &ServerInstance, profile_id: &str) -> Result<MatchPlan> {
    let server = instance.local_dir()?.to_path_buf();
    let running = instance.runner != ServerRunner::Rented && super::run::pid(instance).is_some();
    let profile = crate::profile::get(dirs, profile_id)?;
    let mut plan = MatchPlan { profile_id: profile.id.clone(), profile: profile.name.clone(), add: Vec::new(), same: Vec::new(), remove: Vec::new(),
        not_needed: Vec::new(), refused: Vec::new(), running };
    let mut wanted: Vec<(ModKind, String)> = Vec::new();
    let mut off: Vec<(ModKind, String)> = Vec::new();
    let mut refs = Vec::new();
    for kind in ModKind::ALL {
        for m in profile.mods.list(kind) {
            if m.enabled { refs.push(LibraryRef { kind, id: m.id.clone(), version: m.version.clone(), hash: m.hash.clone() }); }
            else { off.push((kind, m.id.clone())); }
        }
    }
    let copies = control::engine_copies(&server)?;
    for r in &refs {
        // the profile has it on: a server copy of it stays whatever its plan says
        wanted.push((r.kind, r.id.clone()));
        let r = &crate::library::moved_to(dirs, r);
        let rec = match crate::library::record(dirs, r) {
            Ok(rec) => rec,
            Err(_) => {
                plan.refused.push(super::add::missing_item(r));
                continue;
            }
        };
        let mut item = super::add::plan_one(&server, &copies, r, &rec, running)?;
        item.effects = super::effects::of_entry(dirs, r);
        match item.action {
            AddAction::Refused if item.client_only => plan.not_needed.push(item),
            AddAction::Refused => plan.refused.push(item),
            AddAction::Same => plan.same.push(item),
            _ => plan.add.push(item),
        }
    }
    // the copies an install replaces anyway are not removals of their own
    let replaced: Vec<&String> = plan.add.iter().flat_map(|i| &i.also_replaces).collect();
    for m in control::mods(instance)? {
        let kind = m.kind.unwrap_or(ModKind::Kiln);
        if wanted.iter().any(|(k, id)| *k == kind && *id == m.id) { continue; }
        let at = mod_path(&server, kind, &m);
        let path = rel(&server, &at);
        if replaced.contains(&&path) { continue; }
        if control::refuse_admin_mod(kind, &m.id, &at, false).is_err() || part_of_kiln(&server, &path)? { continue; }
        plan.remove.push(MatchRemoval {
            kind, folder: m.folder.clone(), id: m.id.clone(), name: m.name.clone(), version: m.version.clone(), by_hand: m.source.is_none(),
            server_only: m.side == Some(Side::Server), off_in_profile: off.iter().any(|(k, id)| *k == kind && *id == m.id),
            effects: m.effects.clone(),
        });
    }
    Ok(plan)
}

/// Where a listed server mod is.
fn mod_path(server: &Path, kind: ModKind, m: &ServerMod) -> PathBuf {
    let on = control::root(server, kind).unwrap_or_else(|_| server.join("kiln/mods"));
    let off = crate::engine_mods::server_disabled_root(kind, server);
    let packaged = kind == ModKind::Kiln && crate::mod_package::is_package(Path::new(&m.folder));
    if (kind.is_engine() || packaged) && !m.enabled { off.join(&m.folder) } else { on.join(&m.folder) }
}

/// A server's backups of removed mods, newest first (what Undo puts back; the Backups section may list them).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ModsBackup {
    pub name: String,
    pub created: String,
    pub what: String,
    pub mods: Vec<RemovedMod>,
    pub dir: PathBuf,
}

pub fn backups(dirs: &DataDirs, server_id: &str) -> Result<Vec<ModsBackup>> {
    super::instance::validate_name(server_id)?;
    let mut out: Vec<ModsBackup> = std::fs::read_dir(backups_root(dirs)).into_iter().flatten().flatten()
        .filter(|e| e.file_name().to_string_lossy().starts_with(&format!("{server_id}-")))
        .filter_map(|e| crate::util::read_json::<Record>(&e.path().join(RECORD)).ok().flatten().map(|r| (e.path(), r)))
        .filter(|(_, r)| r.server == server_id)
        .map(|(dir, r)| ModsBackup { name: r.name, created: r.created, what: r.what, mods: r.entries.into_iter().map(|k| k.m).collect(), dir })
        .collect();
    out.sort_by(|a, b| b.created.cmp(&a.created).then(b.name.cmp(&a.name)));
    Ok(out)
}

// ---------------------------------------------------------------- a list that is the whole set (a pack on the server)

/// (0.2.0-dev.32.25) What the player said yes to for [`exact`] (a pack put on the server): taking off mods that change
/// skill costs, adding mods that change characters when players join, replacing copies put there by hand; and the
/// launcher's mods the list leaves out that stay on the server all the same (the ask's "Keep").
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ExactOptions {
    #[serde(default)]
    pub skill_costs: bool,
    #[serde(default)]
    pub changes_characters: bool,
    #[serde(default)]
    pub replace_by_hand: bool,
    #[serde(default)]
    pub keep: Vec<ModTarget>,
}

/// What [`exact`] does to a server, nothing changed yet (the pack install's preview).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ExactPlan {
    /// New on the server, or another version (`by_hand`: replaces a copy put there by hand).
    pub add: Vec<ServerAddItem>,
    /// The launcher's mods the list leaves out: they come off into the launcher's backups (`effects`: the warned ones).
    pub remove: Vec<MatchRemoval>,
    /// Made for the game client only: not placed on a server.
    pub not_needed: Vec<ServerAddItem>,
    /// Can't go on this server (`reason`): the whole change is refused.
    pub refused: Vec<ServerAddItem>,
    pub running: bool,
}

/// What [`exact`] did.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ExactResult {
    /// The backup of the mods taken off ([`undo`] puts them back); None when none came off.
    pub backup: Option<String>,
    pub backup_dir: Option<PathBuf>,
    pub removed: Vec<RemovedMod>,
    /// The launcher's mods the list leaves out that stayed on the player's word, by name.
    pub kept: Vec<String>,
    /// Kiln mods the running server unloaded first; removals Kiln.Admin staged for the next start.
    pub unloaded: Vec<String>,
    pub next_start: Vec<StagedRemoval>,
    pub notes: Vec<String>,
    /// What the install replaced besides the launcher's own copies (copies put there by hand), its own backup.
    pub replaced_backup: Option<String>,
    /// Kiln.Admin took the new Kiln mods at once.
    pub live: bool,
    /// Made for the game client only, not placed: by id.
    pub not_needed: Vec<String>,
    pub mods: Vec<ServerMod>,
}

/// The plan that makes `refs` the whole set of the launcher's mods on `instance` (what [`control::sync`] did with a
/// plain delete): `refs` go in or are updated, the launcher's other copies come off. Copies put there by hand, Kiln.Admin
/// and Kiln's own files stay.
pub fn exact_plan(dirs: &DataDirs, instance: &ServerInstance, refs: &[LibraryRef]) -> Result<ExactPlan> {
    let server = instance.local_dir()?.to_path_buf();
    let running = instance.runner != ServerRunner::Rented && super::run::pid(instance).is_some();
    crate::library::migrate_identities(dirs)?;
    let refs: Vec<LibraryRef> = refs.iter().map(|r| crate::library::moved_to(dirs, r)).collect();
    let copies = control::engine_copies(&server)?;
    let mut plan = ExactPlan { add: Vec::new(), remove: Vec::new(), not_needed: Vec::new(), refused: Vec::new(), running };
    for item in super::add::plan_refs(dirs, &server, &refs, running)? {
        match item.action {
            AddAction::Refused if item.client_only => plan.not_needed.push(item),
            AddAction::Refused => plan.refused.push(item),
            AddAction::Same => {}
            AddAction::New | AddAction::Update => plan.add.push(item),
        }
    }
    // the copies an install replaces anyway are not removals of their own
    let replaced: Vec<String> = plan.add.iter().flat_map(|i| i.also_replaces.clone()).collect();
    for (path, kind) in control::exact_removals(dirs, &server, &refs, &copies)? {
        let Some(folder) = path.file_name().map(|n| n.to_string_lossy().into_owned()) else { continue };
        let l = locate(&server, &ModTarget { kind: Some(kind), folder: folder.clone() }, &copies)?;
        if replaced.contains(&l.rel) || plan.remove.iter().any(|m| m.kind == kind && m.folder == folder) { continue; }
        if control::refuse_admin_mod(kind, &l.id, &l.path, false).is_err() || part_of_kiln(&server, &l.rel)? { continue; }
        plan.remove.push(MatchRemoval {
            kind, folder, id: l.id.clone(), name: l.name.clone(), version: l.version.clone(), by_hand: !l.owned, server_only: false,
            off_in_profile: false, effects: l.effects.clone(),
        });
    }
    Ok(plan)
}

/// [`exact_plan`] carried out, every ask before anything changes: a removal of a mod that changes skill costs, an add of
/// one that changes characters when players join, a copy put there by hand replaced: `consent_required` until `opts`
/// says yes, its detail `{byHand: [names], skillCosts: [{id, name, where}], changesCharacters: [{id, name, what}]}`.
/// What needs the running server stopped refuses (`game_running`). The launcher's mods the list leaves out go into the
/// launcher's backups ([`remove`]: Kiln.Admin's staged state of them too; Undo puts them back), except those in
/// `opts.keep`; then the list goes in ([`super::add::add_with`]). An install that fails puts the removed mods back.
pub fn exact(dirs: &DataDirs, instance: &ServerInstance, refs: &[LibraryRef], opts: &ExactOptions, progress: &mut dyn Progress) -> Result<ExactResult> {
    let plan = exact_plan(dirs, instance, refs)?;
    if !plan.refused.is_empty() {
        let said: Vec<String> = plan.refused.iter().map(|i| format!("{}: {}", i.name, i.reason.as_deref().unwrap_or("refused"))).collect();
        return Err(Error::new(ErrorCode::Refused, format!("{} mod(s) can't go on this server: {}", said.len(), said.join("; "))));
    }
    let stop: Vec<&str> = plan.add.iter().filter(|i| i.live == Some(super::add::LiveApply::Stop)).map(|i| i.name.as_str()).collect();
    if !stop.is_empty() {
        return Err(Error::new(ErrorCode::GameRunning, format!("Stop the server first: {} can't change while it runs.", stop.join(", "))));
    }
    let kept_by = |m: &MatchRemoval| opts.keep.iter().any(|k| k.kind.unwrap_or(ModKind::Kiln) == m.kind && k.folder == m.folder);
    let (kept, remove): (Vec<MatchRemoval>, Vec<MatchRemoval>) = plan.remove.iter().cloned().partition(|m| kept_by(m));
    let label = |name: &Option<String>, id: &str| name.clone().unwrap_or_else(|| id.to_string());
    let by_hand: Vec<String> = if opts.replace_by_hand { Vec::new() } else {
        plan.add.iter().filter(|i| i.by_hand).map(|i| i.name.clone()).chain(remove.iter().filter(|m| m.by_hand).map(|m| label(&m.name, &m.id))).collect()
    };
    let costs: Vec<serde_json::Value> = if opts.skill_costs { Vec::new() } else {
        remove.iter().filter(|m| !m.effects.skill_costs.is_empty())
            .map(|m| serde_json::json!({ "id": m.id, "name": label(&m.name, &m.id), "where": m.effects.skill_costs })).collect()
    };
    let characters: Vec<serde_json::Value> = if opts.changes_characters { Vec::new() } else {
        plan.add.iter().filter_map(|i| i.effects.changes_characters.as_ref().map(|what| serde_json::json!({ "id": i.entry.id, "name": i.name, "what": what })))
            .collect()
    };
    if !by_hand.is_empty() || !costs.is_empty() || !characters.is_empty() {
        let mut said = Vec::new();
        if !by_hand.is_empty() {
            said.push(format!("{} was put on the server by hand (it goes to the launcher's backups)", by_hand.join(", ")));
        }
        for c in &costs {
            said.push(format!("{} comes off and changes skill costs: {SKILL_COSTS_WARNING}", c["name"].as_str().unwrap_or("")));
        }
        for c in &characters {
            said.push(format!("{} changes characters when players join: {}", c["name"].as_str().unwrap_or(""), c["what"].as_str().unwrap_or("")));
        }
        return Err(Error::new(ErrorCode::ConsentRequired, format!("Confirm first. {}", said.join(". ")))
            .with_detail(serde_json::json!({ "byHand": by_hand, "skillCosts": costs, "changesCharacters": characters })));
    }
    let mut out = ExactResult { backup: None, backup_dir: None, removed: Vec::new(), kept: kept.iter().map(|m| label(&m.name, &m.id)).collect(),
        unloaded: Vec::new(), next_start: Vec::new(), notes: Vec::new(), replaced_backup: None, live: false,
        not_needed: plan.not_needed.iter().map(|i| i.entry.id.clone()).collect(), mods: Vec::new() };
    if !remove.is_empty() {
        let targets: Vec<ModTarget> = remove.iter().map(|m| ModTarget { kind: Some(m.kind), folder: m.folder.clone() }).collect();
        // the asks were answered above; the removal checks the files again (a mod changed since asks again)
        let r = self::remove(dirs, instance, &targets, RemoveOptions { by_hand: opts.replace_by_hand, skill_costs: opts.skill_costs }, progress)?;
        (out.backup, out.backup_dir, out.removed, out.unloaded, out.next_start, out.notes) = (r.backup, r.backup_dir, r.removed, r.unloaded, r.next_start, r.notes);
    }
    let todo: Vec<LibraryRef> = plan.add.iter().map(|i| i.entry.clone()).collect();
    if !todo.is_empty() {
        let o = super::add::AddOptions { replace_by_hand: opts.replace_by_hand, changes_characters: opts.changes_characters };
        match super::add::add_with(dirs, instance, &todo, o, progress) {
            Ok(a) => {
                out.replaced_backup = a.backup;
                out.live = a.live;
            }
            Err(e) => {
                // the server as it was before: what came off goes back
                if let Some(b) = &out.backup
                    && let Err(back) = undo(dirs, instance, b, progress)
                {
                    progress.report(None, &format!("putting back {b}: {}", back.message));
                }
                return Err(e);
            }
        }
    }
    out.mods = control::mods(instance)?;
    Ok(out)
}
