//! What the launcher does with a rented server, one connection per call: read its Kiln and mods, plan a change (add,
//! remove, switch, restore a backup), write a confirmed plan, or drop it. The Mods page's own code does the work on the
//! mirror ([`crate::server::control`], [`crate::server::add`]); this module only moves files and keeps the backups.

use super::mirror::{self, Layout, PullReport};
use super::path::RPath;
use super::plan::{self, Change, Plan};
use super::push;
use super::transport::Session;
use super::{RentedSpec, Secret};
use crate::library::LibraryRef;
use crate::manifest::ModKind;
use crate::paths::DataDirs;
use crate::server::instance::{InstanceKind, ServerInstance, ServerRunner};
use crate::server::ServerMod;
use crate::task::Progress;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// Opens the connection a spec names.
pub fn open(spec: &RentedSpec, secret: &Secret) -> Result<Session> {
    spec.validate()?;
    let t: Box<dyn super::transport::Transport> = match spec.protocol {
        super::Protocol::Sftp => Box::new(super::sftp::Sftp::connect(spec, secret)?),
        _ => Box::new(super::ftp::Ftp::connect(spec, secret)?),
    };
    Ok(Session::new(t, spec.limit_kib))
}

/// The mirror as a server folder for the Mods page's code (nothing runs there: the rented runner has no process).
pub fn mirror_instance(id: &str, layout: &Layout) -> ServerInstance {
    let mut s = crate::server::rented::instance(id, id);
    s.kind = InstanceKind::Local;
    s.dir = Some(layout.mirror());
    s.runner = ServerRunner::Rented;
    s
}

/// Kiln on the server, from its receipt.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KilnThere {
    pub version: String,
    pub components: Vec<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub installer: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub updated: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RentedStatus {
    pub id: String,
    /// `sftp://user@host:port/dir`
    pub connection: String,
    /// None: no receipt (no Kiln, or one unzipped by hand: see `loader`).
    pub kiln: Option<KilnThere>,
    /// Whose dinput8.dll the game folder has (`kiln`, `shroudforge`, ..., `none`).
    pub loader: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub loader_version: Option<String>,
    pub mods: Vec<ServerMod>,
    /// When Kiln last booted there (kiln/state/boot.json), and its version then.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub last_boot: Option<String>,
    /// Kilnwarden's version when it is installed (live control in a browser).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kilnwarden: Option<String>,
    /// Kilnwarden's own address on the internet (its launcher-endpoint.json `public`), when it has one: an https URL.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub kilnwarden_url: Option<String>,
    pub pulled: PullReport,
    /// Parked files the host kept in use: deleted at the next change.
    #[serde(default)]
    pub leftovers: Vec<String>,
}

/// One server's state on this PC, the lock held.
struct Here {
    id: String,
    layout: Layout,
    _lock: crate::util::LockedFile,
}

impl Here {
    fn new(_dirs: &DataDirs, id: &str, layout: Layout) -> Result<Here> {
        let lock = layout.lock()?;
        Ok(Here { id: id.to_string(), layout, _lock: lock })
    }
    fn base(&self) -> PathBuf {
        self.layout.plan().join("base")
    }
    fn plan_file(&self) -> PathBuf {
        self.layout.plan().join("plan.json")
    }
    /// A plan nobody confirmed: the mirror goes back to the host's state.
    fn discard(&self) -> Result<()> {
        let base = self.base();
        if base.is_dir() {
            let m = self.layout.mirror();
            if m.exists() {
                std::fs::remove_dir_all(&m).map_err(crate::util::io_at(&m, "replacing"))?;
            }
            std::fs::rename(&base, &m).map_err(crate::util::io_at(&base, "restoring"))?;
        }
        let p = self.layout.plan();
        if p.exists() {
            std::fs::remove_dir_all(&p).map_err(crate::util::io_at(&p, "deleting"))?;
        }
        Ok(())
    }
    /// Connected and current: an interrupted push finished or put back, a waiting plan dropped, the mirror pulled.
    fn ready(&self, s: &mut Session, progress: &mut dyn Progress) -> Result<PullReport> {
        self.ready_listing(s, progress).map(|(r, _)| r)
    }
    fn ready_listing(&self, s: &mut Session, progress: &mut dyn Progress) -> Result<(PullReport, mirror::Listing)> {
        push::recover(s, &self.layout, progress)?;
        self.discard()?;
        mirror::pull_listing(s, &self.layout, &[], progress)
    }
    fn instance(&self) -> ServerInstance {
        mirror_instance(&self.id, &self.layout)
    }
}

fn leftovers(layout: &Layout) -> Vec<String> {
    crate::util::read_json::<push::Leftovers>(&layout.root.join("leftovers.json")).ok().flatten().map(|l| l.paths).unwrap_or_default()
}

/// The status from the mirror as it is now (after a pull).
pub(crate) fn status_after(id: &str, spec: &RentedSpec, layout: &Layout, pulled: PullReport) -> Result<RentedStatus> {
    status_of(id, spec, layout, pulled)
}

fn status_of(id: &str, spec: &RentedSpec, layout: &Layout, pulled: PullReport) -> Result<RentedStatus> {
    let m = layout.mirror();
    let receipt = crate::install::read_receipt(&m).ok().flatten();
    let class = crate::pe::classify_proxy(&m.join(super::transport::PROXY))?;
    let mods = crate::server::control::mods(&mirror_instance(id, layout))?;
    let kilnwarden = mods.iter().find(|x| x.id == "kilnwarden" || x.folder == "kilnwarden").map(|x| x.version.clone().unwrap_or_default());
    let boot = crate::state::read_boot(&m).ok().flatten();
    // the host's file: only a plain https address is passed on, as a link the player opens
    let kilnwarden_url = crate::util::read_json::<serde_json::Value>(&m.join("kiln/data/kilnwarden/launcher-endpoint.json")).ok().flatten()
        .and_then(|v| v.get("public").and_then(|p| p.as_str()).map(String::from))
        .filter(|u| u.starts_with("https://") && u.len() < 512 && !u.chars().any(|c| c.is_whitespace() || c.is_control() || "<>\"'`".contains(c)))
        .filter(|_| kilnwarden.is_some());
    Ok(RentedStatus {
        id: id.into(),
        connection: spec.describe(),
        kiln: receipt.map(|r| KilnThere { version: r.runtime.version, components: r.runtime.components, installer: r.installer, updated: r.updated.or(Some(r.installed)) }),
        loader: serde_json::to_value(class.kind).ok().and_then(|v| v.as_str().map(String::from)).unwrap_or_else(|| "unknown".into()),
        loader_version: class.version,
        mods,
        last_boot: boot.map(|b| format!("{} (Kiln {})", b.written, b.kiln)),
        kilnwarden,
        kilnwarden_url,
        pulled,
        leftovers: leftovers(layout),
    })
}

/// The game folder proven by Kiln itself, for hosts whose login hides enshrouded_server.exe (G-Portal, 12-06): Kiln
/// running inside a game process writes `kiln/state/boot.json` beside that process's own .exe only
/// (native/core/src/common.cpp init_paths), with the side and the .exe's name. A server's start there proves the folder
/// as the .exe would; a receipt does not (a rented install writes one without checking the folder), nor a client's start.
fn server_started_here(s: &mut Session) -> Result<bool> {
    #[derive(Deserialize)]
    struct Exe {
        name: Option<String>,
    }
    #[derive(Deserialize)]
    struct Boot {
        side: crate::manifest::RunSide,
        exe: Option<Exe>,
    }
    let bytes = match s.read(&RPath::new(crate::paths::game::BOOT_JSON)?, 1 << 20) {
        Ok(Some(b)) => b,
        Ok(None) => return Ok(false),
        Err(e) if e.code == ErrorCode::Canceled => return Err(e),
        // Missing, unreadable, not a plain file, or too large: none proves this is the game folder.
        Err(_) => return Ok(false),
    };
    Ok(serde_json::from_slice::<Boot>(&bytes).is_ok_and(|b| {
        b.side == crate::manifest::RunSide::Server
            && b.exe.and_then(|e| e.name).is_none_or(|n| n.eq_ignore_ascii_case(crate::game::SERVER_EXE))
    }))
}

/// Reads the server's Kiln and mods (a pull of the mirror).
pub fn status(dirs: &DataDirs, id: &str, spec: &RentedSpec, secret: &Secret, progress: &mut dyn Progress) -> Result<RentedStatus> {
    status_at(dirs, id, spec, Layout::of(id)?, &mut open(spec, secret)?, progress)
}

pub fn status_at(dirs: &DataDirs, id: &str, spec: &RentedSpec, layout: Layout, s: &mut Session, progress: &mut dyn Progress) -> Result<RentedStatus> {
    let here = Here::new(dirs, id, layout)?;
    if spec.protocol.is_ftp() {
        // Before recovery or a pull can change the mirror, distinguish this required path
        // from the optional mod folders. Do not download the server executable.
        let folder = if spec.dir.is_empty() { "(login folder)" } else { &spec.dir };
        let entries = s.list(&RPath::root())?.ok_or_else(|| Error::not_found(format!("Game folder {folder} was not found on the server.")))?;
        let exe = entries.iter().any(|e| e.kind == super::transport::Kind::File && e.name.eq_ignore_ascii_case(crate::game::SERVER_EXE));
        if !exe && !server_started_here(s)? {
            return Err(Error::not_found(format!(
                "Game folder {folder} shows neither {} nor Kiln's record of a server start there ({}). Check the folder in your host's file manager.",
                crate::game::SERVER_EXE, crate::paths::game::BOOT_JSON)));
        }
    }
    let pulled = here.ready(s, progress)?;
    status_of(id, spec, &here.layout, pulled)
}

/// A change the player asks for.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", tag = "kind")]
pub enum Request {
    /// Library entries to install or update (the Mods page's "Add" and a drop's confirmed entries).
    Add { entries: Vec<LibraryRef> },
    /// One mod folder off the server (a copy is kept in the backup).
    Remove { folder: String },
    /// (0.2.0-dev.32.25) `options`: the player's yes (server::manage::switch: off for a mod that changes skill costs, on
    /// for one that changes characters when players join).
    Enable {
        folder: String,
        enabled: bool,
        #[serde(default)]
        options: crate::server::manage::SwitchOptions,
    },
    /// A backup of an earlier change put back.
    Restore { backup: String },
    /// (0.2.0-dev.32.25) The Mods page's change of several mods at once (a multi-select removal, "Match a profile"):
    /// `remove` first, then `add` installed or updated. `replaceByHand`: the player said yes to replacing copies put
    /// there by hand (server::add::AddOptions). Every copy that goes is in the change's backup.
    Change {
        #[serde(default)]
        add: Vec<LibraryRef>,
        #[serde(default)]
        remove: Vec<crate::server::manage::ModTarget>,
        #[serde(default, rename = "replaceByHand")]
        replace_by_hand: bool,
        /// Remove copies put there by hand and mods that change skill costs; add mods that change characters when
        /// players join (server::manage::RemoveOptions, server::add::AddOptions: the player said yes).
        #[serde(default, rename = "removeOptions")]
        remove_options: crate::server::manage::RemoveOptions,
        #[serde(default, rename = "changesCharacters")]
        changes_characters: bool,
    },
}

/// Where a kind's mods sit on a server: refused for a rented one unless inside kiln/ or mods/.
fn rented_kind_ok(kind: ModKind, mirror: &Path) -> Result<()> {
    let root = match kind {
        ModKind::Kiln | ModKind::Native => return Ok(()),
        k if k.is_engine() => crate::engine_mods::server_root(k, mirror),
        _ => None,
    };
    let ok = root.as_deref().and_then(|r| RPath::of_local(mirror, r).ok()).is_some_and(|r| super::transport::may_write(&r, false));
    if ok {
        Ok(())
    } else {
        Err(Error::new(ErrorCode::Refused, format!("{} mods go outside kiln/ and mods/, where the launcher does not write on a rented server: put them there by hand", kind.as_str())))
    }
}

fn title_of(req: &Request, dirs: &DataDirs) -> String {
    match req {
        Request::Add { entries } => {
            let names: Vec<String> = entries.iter().map(|r| {
                let n = crate::library::record(dirs, r).ok().and_then(|rec| rec.name).unwrap_or_else(|| r.id.clone());
                format!("{n} {}", r.version)
            }).collect();
            format!("Add {}", names.join(", "))
        }
        Request::Remove { folder } => format!("Remove {folder}"),
        Request::Enable { folder, enabled: true, .. } => format!("Switch {folder} on"),
        Request::Enable { folder, enabled: false, .. } => format!("Switch {folder} off"),
        Request::Restore { backup } => format!("Put back the backup {backup}"),
        Request::Change { add, remove, .. } => {
            let mut parts = Vec::new();
            if !add.is_empty() {
                parts.push(title_of(&Request::Add { entries: add.clone() }, dirs));
            }
            if !remove.is_empty() {
                parts.push(format!("Remove {}", remove.iter().map(|t| t.folder.as_str()).collect::<Vec<_>>().join(", ")));
            }
            if parts.is_empty() { "Change nothing".into() } else { parts.join("; ") }
        }
    }
}

/// Notes every plan for a rented server carries.
fn notes(changes: &[Change]) -> Vec<String> {
    let mut n = vec!["Restart the server from your host's panel afterwards: the server reads its mods when it starts.".to_string()];
    if changes.iter().any(|c| c.places().iter().any(|p| p.starts_with("kiln/native/") || p.starts_with("mods/") || p.starts_with("kiln/disabled/"))) {
        n.push("Native and engine mods can't be replaced while the server runs on a Windows host: stop it in your host's panel first.".into());
    }
    n
}

/// Makes the plan for `req` (nothing on the server changes). It waits for [`apply`] or [`discard`].
pub fn plan(dirs: &DataDirs, id: &str, spec: &RentedSpec, secret: &Secret, req: &Request, progress: &mut dyn Progress) -> Result<Plan> {
    plan_at(dirs, id, Layout::of(id)?, &mut open(spec, secret)?, req, progress)
}

pub fn plan_at(dirs: &DataDirs, id: &str, layout: Layout, s: &mut Session, req: &Request, progress: &mut dyn Progress) -> Result<Plan> {
    let here = Here::new(dirs, id, layout)?;
    let (_, listing) = here.ready_listing(s, progress)?;
    let m = here.layout.mirror();
    plan::snapshot(&m, &here.base())?;
    let made = (|| -> Result<Vec<Change>> {
        let inst = here.instance();
        match req {
            Request::Add { entries } => {
                for r in entries {
                    rented_kind_ok(r.kind, &m)?;
                }
                crate::server::add::add(dirs, &inst, entries, progress)?;
            }
            Request::Remove { folder } => {
                crate::server::control::remove_folder(dirs, &inst, folder, progress)?;
            }
            Request::Enable { folder, enabled, options } => crate::server::manage::switch(&inst, folder, *enabled, *options)?,
            Request::Restore { backup } => restore_into(dirs, id, backup, &m)?,
            Request::Change { add, remove, replace_by_hand, remove_options, changes_characters } => {
                for r in add {
                    rented_kind_ok(r.kind, &m)?;
                }
                if !remove.is_empty() {
                    crate::server::manage::remove(dirs, &inst, remove, *remove_options, progress)?;
                }
                if !add.is_empty() {
                    let opts = crate::server::add::AddOptions { replace_by_hand: *replace_by_hand, changes_characters: *changes_characters };
                    crate::server::add::add_with(dirs, &inst, add, opts, progress)?;
                }
            }
        }
        plan::diff(&here.base(), &m)
    })();
    let changes = match made {
        Ok(c) => c,
        Err(e) => {
            here.discard()?;
            return Err(e);
        }
    };
    let what = match req {
        Request::Add { .. } => "add",
        Request::Remove { .. } => "remove",
        Request::Enable { enabled: true, .. } => "enable",
        Request::Enable { enabled: false, .. } => "disable",
        Request::Restore { .. } => "restore",
        Request::Change { add, .. } if add.is_empty() => "remove",
        Request::Change { .. } => "change",
    };
    let mut p = Plan {
        format: 1,
        id: push::token()?,
        server: id.into(),
        created: crate::util::now_rfc3339(),
        what: what.into(),
        title: title_of(req, dirs),
        upload_bytes: changes.iter().map(Change::upload_bytes).sum(),
        upload_files: changes.iter().map(|c| match c { Change::Add { files, .. } | Change::Replace { files, .. } => *files, _ => 0 }).sum(),
        notes: if changes.is_empty() { vec!["Nothing changes: the server has this already.".into()] } else { notes(&changes) },
        changes,
        base: Default::default(),
    };
    // the host's state the plan (and its backup) was made from: the pull's own listing, not a later one
    p.base = mirror::fingerprint_of(&listing, &p.places());
    crate::util::write_json_atomic(&here.plan_file(), &p)?;
    Ok(p)
}

/// The plan waiting for the player, if any.
pub fn pending(id: &str) -> Result<Option<Plan>> {
    crate::util::read_json(&Layout::of(id)?.plan().join("plan.json"))
}

/// Drops the waiting plan.
pub fn discard(dirs: &DataDirs, id: &str) -> Result<()> {
    Here::new(dirs, id, Layout::of(id)?)?.discard()
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Applied {
    pub plan: Plan,
    /// The backup of what it replaced or removed (`<data>/backups/rented/<id>/<name>`), None for a plan that removed
    /// and replaced nothing.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub backup: Option<String>,
    pub status: RentedStatus,
}

/// One kept backup of a rented server's change.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RentedBackup {
    pub name: String,
    pub created: String,
    /// Orders backups made within one second.
    #[serde(default)]
    pub seq: u64,
    pub title: String,
    /// The places it holds, and whether each was there before the change.
    pub units: Vec<BackupUnit>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct BackupUnit {
    pub path: String,
    pub present: bool,
}

fn backup_root(dirs: &DataDirs, id: &str) -> Result<PathBuf> {
    crate::server::instance::validate_name(id)?;
    Ok(dirs.backups().join("rented").join(id))
}

/// Copies what the plan replaces or removes (the host's state, from the plan's base) to a new backup.
fn back_up(dirs: &DataDirs, id: &str, plan: &Plan, base: &Path) -> Result<Option<String>> {
    let units: Vec<String> = plan.changes.iter().flat_map(|c| c.places().into_iter().map(String::from)).collect();
    if units.is_empty() {
        return Ok(None);
    }
    let name = format!("{}-{}", crate::util::ts_compact(crate::util::now_unix()), plan.id);
    let dir = backup_root(dirs, id)?.join(&name);
    let mut kept = Vec::new();
    for u in units {
        let p = RPath::new(&u)?;
        let src = p.on(base);
        let present = src.exists();
        if present {
            let dst = p.on(&dir.join("files"));
            if src.is_dir() {
                crate::util::copy_tree(&src, &dst)?;
            } else {
                std::fs::create_dir_all(dst.parent().expect("parent")).map_err(crate::util::io_at(&dst, "creating"))?;
                std::fs::copy(&src, &dst).map_err(crate::util::io_at(&dst, "copying to"))?;
            }
        }
        kept.push(BackupUnit { path: u, present });
    }
    let seq = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos() as u64).unwrap_or(0);
    let b = RentedBackup { name: name.clone(), created: crate::util::now_rfc3339(), seq, title: plan.title.clone(), units: kept };
    crate::util::write_json_atomic(&dir.join("backup.json"), &b)?;
    Ok(Some(name))
}

/// The backups of a rented server's changes, newest first.
pub fn backups(dirs: &DataDirs, id: &str) -> Result<Vec<RentedBackup>> {
    let root = backup_root(dirs, id)?;
    let mut out: Vec<RentedBackup> = std::fs::read_dir(&root).into_iter().flatten().flatten()
        .filter_map(|e| crate::util::read_json::<RentedBackup>(&e.path().join("backup.json")).ok().flatten())
        .collect();
    out.sort_by(|a, b| b.seq.cmp(&a.seq).then(b.name.cmp(&a.name)));
    Ok(out)
}

/// A backup's places put into the mirror as they were before that change.
fn restore_into(dirs: &DataDirs, id: &str, backup: &str, mirror: &Path) -> Result<()> {
    if RPath::new(backup).map(|p| p.depth() != 1).unwrap_or(true) || backup.starts_with('.') {
        return Err(Error::invalid(format!("{backup:?} is not a backup name")));
    }
    let dir = backup_root(dirs, id)?.join(backup);
    let b: RentedBackup = crate::util::read_json(&dir.join("backup.json"))?.ok_or_else(|| Error::not_found(format!("no backup {backup}")))?;
    for u in &b.units {
        let p = RPath::new(&u.path)?;
        if plan::unit_of(p.as_str()).as_deref() != Some(p.as_str()) {
            return Err(Error::new(ErrorCode::Refused, format!("{p} in the backup is not a mod folder")));
        }
        let here = p.on(mirror);
        if here.is_dir() {
            std::fs::remove_dir_all(&here).map_err(crate::util::io_at(&here, "replacing"))?;
        } else if here.exists() {
            std::fs::remove_file(&here).map_err(crate::util::io_at(&here, "replacing"))?;
        }
        if u.present {
            let src = p.on(&dir.join("files"));
            if src.is_dir() {
                crate::util::copy_tree(&src, &here)?;
            } else {
                std::fs::create_dir_all(here.parent().expect("parent")).map_err(crate::util::io_at(&here, "creating"))?;
                std::fs::copy(&src, &here).map_err(crate::util::io_at(&here, "copying to"))?;
            }
        }
    }
    Ok(())
}

/// Writes the waiting plan `plan_id` (it must be the one the player saw): a backup first, then the push.
pub fn apply(dirs: &DataDirs, id: &str, spec: &RentedSpec, secret: &Secret, plan_id: &str, progress: &mut dyn Progress) -> Result<Applied> {
    apply_at(dirs, id, spec, Layout::of(id)?, &mut open(spec, secret)?, plan_id, progress)
}

pub fn apply_at(dirs: &DataDirs, id: &str, spec: &RentedSpec, layout: Layout, s: &mut Session, plan_id: &str, progress: &mut dyn Progress) -> Result<Applied> {
    let here = Here::new(dirs, id, layout)?;
    let plan: Plan = crate::util::read_json(&here.plan_file())?
        .filter(|p: &Plan| p.id == plan_id)
        .ok_or_else(|| Error::new(ErrorCode::Conflict, "That plan is no longer waiting (another change, or the launcher restarted): review the change again."))?;
    if plan.what == "kiln" {
        return Err(Error::invalid("a Kiln install is written with kiln::apply"));
    }
    let backup = back_up(dirs, id, &plan, &here.base())?;
    let r = push::push(s, &here.layout, &plan, &here.layout.mirror(), progress);
    // the mirror goes back to what the host has, whatever happened, then follows it (what the plan touched fetched again)
    here.discard()?;
    r?;
    let (pulled, _) = mirror::pull_listing(s, &here.layout, &plan.places(), progress)?;
    let status = status_of(id, spec, &here.layout, pulled)?;
    Ok(Applied { plan, backup, status })
}

/// A drop on a rented server's Mods page, step 1: the files go into the Library and the plan says, per mod, where it
/// would go there (as [`crate::server::add::plan_paths`] for a server on this PC). Kinds a rented server does not
/// take are refused with the reason.
pub fn plan_drop(dirs: &DataDirs, id: &str, spec: &RentedSpec, secret: &Secret, paths: &[PathBuf], progress: &mut dyn Progress)
                 -> Result<crate::server::add::ServerAddPlan> {
    plan_drop_at(dirs, id, Layout::of(id)?, &mut open(spec, secret)?, paths, progress)
}

pub fn plan_drop_at(dirs: &DataDirs, id: &str, layout: Layout, s: &mut Session, paths: &[PathBuf], progress: &mut dyn Progress)
                    -> Result<crate::server::add::ServerAddPlan> {
    let here = Here::new(dirs, id, layout)?;
    here.ready(s, progress)?;
    let m = here.layout.mirror();
    let mut p = crate::server::add::plan_paths_with(dirs, &m, paths, false, progress)?;
    for item in &mut p.items {
        if item.action != crate::server::add::AddAction::Refused
            && let Err(e) = rented_kind_ok(item.entry.kind, &m)
        {
            item.action = crate::server::add::AddAction::Refused;
            item.reason = Some(e.message);
        }
    }
    crate::server::add::fold_pack_refusals(&mut p);
    p.notes.push("A rented server reads new mods when it starts: restart it from your host's panel afterwards.".into());
    Ok(p)
}
