//! Kiln itself on a rented server, from a runtime bundle the launcher has: the server's components as the installer
//! picks them ([`crate::install::resolve_components`], [`crate::install::plan`]: the receipt's components, plus new
//! defaults), without any `.exe` (rented hosts refuse them, and a server never runs them: the server pack leaves them
//! out too). Only files that differ from the server's receipt go up; a server unzipped by hand (no receipt) gets every
//! file, and its `kiln/dotnet`, `kiln/host`, `kiln/services` and `kiln/sigdb` end up exactly the new version's, as the
//! manual update in dedicated-servers.md does.
//!
//! Writing it: every new file is uploaded under `kiln/.kiln-up-<r>/` first; then, journaled as a mod push is, each old
//! file is moved to `kiln/backups/rented-<stamp>/` on the host (the backup: renames only, so it works for files a
//! running Windows server holds open) and the new one moved into place, `dinput8.dll` second to last and the receipt
//! `kiln/.install.json` last. A failure puts every step back. The two newest such backups are kept on the host.
//! A host that refuses a temporary name (32.18, G-Portal: STOR of one `.kiln-up-` file answered 550) gets that file and
//! every later one uploaded under its own name in the swap instead (journaled too), and once that worked, from then on
//! every file ([`Quirks`], until a launcher update tries temporary names again); a file the host refuses under its own
//! name too is named in the error, with what the player can do.
//! `dinput8.dll` is the one file outside kiln/ the launcher writes, and only when the one there is Kiln's or none.

use super::mirror::{self, Layout};
use super::path::RPath;
use super::plan::{Change, Plan};
use super::push::{self, Journal, Phase};
use super::quirks::Quirks;
use super::transport::{Kind, Session, PROXY};
use crate::install::{InstallReceipt, ReceiptFile, ReceiptRuntime};
use crate::manifest::RunSide;
use crate::paths::DataDirs;
use crate::task::Progress;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet};

/// Folders a server-pack install replaces whole (Kiln.Admin's Staging.PackFolders).
const PACK_FOLDERS: [&str; 4] = ["kiln/dotnet", "kiln/host", "kiln/services", "kiln/sigdb"];
const RECEIPT: &str = "kiln/.install.json";
/// Kiln backups the launcher made on the host that are kept.
const KEEP_BACKUPS: usize = 2;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
struct KilnPlan {
    version: String,
    /// Files to upload (game-relative), from the stage folder.
    upload: Vec<String>,
    /// Files moved into the backup (not in the new version, or replaced by a new copy).
    retire: Vec<String>,
    /// Folders to create.
    dirs: Vec<String>,
}

fn is_exe(p: &str) -> bool {
    p.to_ascii_lowercase().ends_with(".exe")
}

/// The files the host lists in the folders that hold `paths` (each folder listed once): size and time as the listing
/// gives them, so a plan and its check before the write compare the same kind of answer.
fn listed(s: &mut Session, paths: impl IntoIterator<Item = String>) -> Result<BTreeMap<String, (u64, Option<i64>)>> {
    let mut parents: BTreeSet<String> = BTreeSet::new();
    for p in paths {
        parents.insert(RPath::new(&p)?.parent().unwrap_or_default().as_str().to_string());
    }
    let mut out = BTreeMap::new();
    for d in &parents {
        let dp = RPath::new(d)?;
        for e in s.list(&dp)?.unwrap_or_default() {
            if e.kind == Kind::File {
                out.insert(dp.child(&e.name)?.as_str().to_string(), (e.size, e.mtime));
            }
        }
    }
    Ok(out)
}

/// Plans Kiln `version` (a bundle in the launcher's Runtime list) for the server. Nothing on the server changes.
pub fn plan(dirs: &DataDirs, id: &str, spec: &super::RentedSpec, secret: &super::Secret, version: &str, progress: &mut dyn Progress) -> Result<Plan> {
    plan_at(dirs, id, Layout::of(id)?, &mut super::ops::open(spec, secret)?, version, progress)
}

pub fn plan_at(dirs: &DataDirs, id: &str, layout: Layout, s: &mut Session, version: &str, progress: &mut dyn Progress) -> Result<Plan> {
    let bundle = crate::bundle::list(dirs)?
        .into_iter()
        .find(|b| b.version == version)
        .ok_or_else(|| Error::not_found(format!("No runtime bundle {version}: import it on the Runtime page.")))?;
    let _lock = layout.lock()?;
    push::recover(s, &layout, progress)?;
    drop_plan(&layout)?;
    mirror::pull(s, &layout, progress)?;
    let m = layout.mirror();
    let class = crate::pe::classify_proxy(&m.join(PROXY))?;
    match class.kind {
        crate::pe::ProxyKind::None | crate::pe::ProxyKind::Kiln => {}
        other => {
            let name = serde_json::to_value(other).ok().and_then(|v| v.as_str().map(String::from)).unwrap_or_default();
            return Err(Error::new(ErrorCode::Refused, format!(
                "The server's dinput8.dll belongs to another loader ({name}). The launcher only replaces Kiln's own: install Kiln there by hand as the server pack's KILN-SERVER-README.txt says.")));
        }
    }
    progress.report(None, "checking the runtime bundle");
    let manifest = crate::bundle::verify(&bundle.file, progress)?;
    let old = crate::install::read_receipt(&m)?;
    if let Some(o) = &old
        && o.side != RunSide::Server
    {
        return Err(Error::new(ErrorCode::Conflict, "The receipt on the server says it is a game client's Kiln."));
    }
    let choice = crate::install::resolve_components(&manifest, RunSide::Server, old.as_ref(), None)?;
    let all = crate::install::plan(&manifest, RunSide::Server, Some(&choice.components))?;
    let skipped_exe = all.iter().filter(|f| is_exe(&f.path)).count();
    let files: Vec<_> = all.into_iter().filter(|f| !is_exe(&f.path)).collect();
    if !files.iter().any(|f| f.path == PROXY) {
        return Err(Error::invalid(format!("the bundle's server components have no {PROXY}")));
    }
    for f in &files {
        let p = RPath::new(&f.path)?;
        if !(super::transport::may_write(&p, true)) || f.path.eq_ignore_ascii_case(RECEIPT) {
            return Err(Error::new(ErrorCode::Refused, format!("the bundle names {}, which the launcher does not write on a rented server", f.path)));
        }
    }
    // what the host has where the files go (each folder listed once)
    let olds: BTreeMap<String, &ReceiptFile> = old.iter().flat_map(|o| o.files.iter()).map(|f| (f.path.clone(), f)).collect();
    let mut there = listed(s, files.iter().map(|f| f.path.clone()).chain(olds.keys().cloned()).chain([RECEIPT.to_string()]))?;
    // a server unzipped by hand: Kiln's own folders become exactly the new version's
    let new_paths: BTreeSet<String> = files.iter().map(|f| f.path.to_ascii_lowercase()).collect();
    let mut extra: Vec<String> = Vec::new();
    if old.is_none() && class.kind == crate::pe::ProxyKind::Kiln {
        for pf in PACK_FOLDERS {
            let l = mirror::list_path(s, &RPath::new(pf)?)?;
            for (k, e) in l.files {
                there.insert(k.clone(), (e.size, e.mtime));
                if !new_paths.contains(&k.to_ascii_lowercase()) && !is_exe(&k) {
                    extra.push(k);
                }
            }
        }
    }
    let mut upload = Vec::new();
    let mut retire = Vec::new();
    let mut changes = Vec::new();
    for f in &files {
        let at = there.get(&f.path);
        if f.config && at.is_some() {
            continue; // a config file the player may have changed: installed only when missing
        }
        let same = olds.get(&f.path).is_some_and(|o| o.sha256 == f.sha256) && at.is_some_and(|(size, _)| *size == f.size);
        if same {
            continue;
        }
        upload.push(f.path.clone());
        if at.is_some() {
            retire.push(f.path.clone());
            changes.push(Change::Replace { path: f.path.clone(), files: 1, bytes: f.size });
        } else {
            changes.push(Change::Add { path: f.path.clone(), files: 1, bytes: f.size });
        }
    }
    for (p, o) in &olds {
        if !new_paths.contains(&p.to_ascii_lowercase()) && !o.config && there.contains_key(p) && !is_exe(p) {
            retire.push(p.clone());
            changes.push(Change::Remove { path: p.clone(), files: 1 });
        }
    }
    for p in extra {
        if !retire.contains(&p) {
            retire.push(p.clone());
            changes.push(Change::Remove { path: p, files: 1 });
        }
    }
    // the receipt, always (it says which version and files Kiln has there now)
    let now = crate::util::now_rfc3339();
    let bundle_sha = crate::bundle::zip_sha256(&bundle.file)?;
    let receipt = InstallReceipt {
        format: 1,
        install_id: match &old { Some(o) => o.install_id.clone(), None => crate::util::uuid_v4()? },
        installed: old.as_ref().map(|o| o.installed.clone()).unwrap_or_else(|| now.clone()),
        updated: old.as_ref().map(|_| now.clone()),
        installer: Some(format!("kiln-launcher {} (rented server)", crate::VERSION)),
        runtime: ReceiptRuntime { version: manifest.version.clone(), sha256: bundle_sha, components: choice.components.clone(), deselected: Some(choice.deselected.clone()) },
        side: RunSide::Server,
        platform: None,
        game: None,
        files: files.iter().map(|f| ReceiptFile { path: f.path.clone(), sha256: f.sha256.clone(), size: Some(f.size), component: Some(f.component.clone()), config: f.config }).collect(),
        replaced: old.as_ref().map(|o| o.replaced.clone()).unwrap_or_default(),
        emf_content: old.as_ref().and_then(|o| o.emf_content.clone()),
    };
    // stage the files on this PC
    let pd = layout.plan();
    std::fs::create_dir_all(&pd).map_err(crate::util::io_at(&pd, "creating"))?;
    let stage = pd.join("kiln-stage");
    let todo: Vec<_> = files.iter().filter(|f| upload.contains(&f.path)).cloned().collect();
    if !todo.is_empty() {
        crate::bundle::extract(&bundle.file, &todo, &stage, progress)?;
    }
    let rp = RPath::new(RECEIPT)?.on(&stage);
    std::fs::create_dir_all(rp.parent().expect("parent")).map_err(crate::util::io_at(&rp, "creating"))?;
    crate::util::write_json_atomic(&rp, &receipt)?;
    let had_receipt = there.contains_key(RECEIPT);
    if had_receipt {
        retire.push(RECEIPT.into());
    }
    upload.push(RECEIPT.into());
    changes.push(if had_receipt { Change::Replace { path: RECEIPT.into(), files: 1, bytes: std::fs::metadata(&rp)?.len() } } else { Change::Add { path: RECEIPT.into(), files: 1, bytes: std::fs::metadata(&rp)?.len() } });
    let dirs_needed: Vec<String> = crate::install::standard_dirs(RunSide::Server);
    let mut notes = vec![
        "Stop the server in your host's panel before Kiln is written, and start it there afterwards: a running server holds Kiln's files.".to_string(),
        "The files Kiln replaces stay on the server in kiln/backups/ (the two newest updates are kept).".to_string(),
    ];
    if skipped_exe > 0 {
        notes.push(format!("{skipped_exe} .exe file(s) of the runtime are left out: rented hosts refuse them, and a server does not use them."));
    }
    if Quirks::load(&layout).direct_upload {
        notes.push("This host refuses temporary file names, so every file goes up under its own name: stop the server first, or it may start with only part of the new files.".to_string());
    }
    if let Some(o) = &old {
        notes.insert(0, format!("Kiln {} -> {}", o.runtime.version, manifest.version));
    }
    let base: BTreeMap<String, (u64, Option<i64>)> = there.into_iter().filter(|(k, _)| upload.contains(k) || retire.contains(k)).collect();
    let kp = KilnPlan { version: manifest.version.clone(), upload, retire, dirs: dirs_needed };
    crate::util::write_json_atomic(&pd.join("kiln.json"), &kp)?;
    let p = Plan {
        format: 1,
        id: push::token()?,
        server: id.into(),
        created: now,
        what: "kiln".into(),
        title: match &old { Some(o) if o.runtime.version != manifest.version => format!("Update Kiln {} to {}", o.runtime.version, manifest.version), Some(_) => format!("Repair Kiln {}", manifest.version), None => format!("Install Kiln {}", manifest.version) },
        upload_bytes: changes.iter().map(Change::upload_bytes).sum(),
        upload_files: changes.iter().filter(|c| matches!(c, Change::Add { .. } | Change::Replace { .. })).count() as u32,
        notes,
        changes,
        base,
    };
    crate::util::write_json_atomic(&pd.join("plan.json"), &p)?;
    Ok(p)
}

fn drop_plan(layout: &Layout) -> Result<()> {
    let base = layout.plan().join("base");
    if base.is_dir() {
        let m = layout.mirror();
        if m.exists() {
            std::fs::remove_dir_all(&m).map_err(crate::util::io_at(&m, "replacing"))?;
        }
        std::fs::rename(&base, &m).map_err(crate::util::io_at(&base, "restoring"))?;
    }
    let p = layout.plan();
    if p.exists() {
        std::fs::remove_dir_all(&p).map_err(crate::util::io_at(&p, "deleting"))?;
    }
    Ok(())
}

/// Writes the waiting Kiln plan `plan_id`.
pub fn apply(dirs: &DataDirs, id: &str, spec: &super::RentedSpec, secret: &super::Secret, plan_id: &str, progress: &mut dyn Progress) -> Result<super::ops::RentedStatus> {
    apply_at(dirs, id, spec, Layout::of(id)?, &mut super::ops::open(spec, secret)?, plan_id, progress)
}

pub fn apply_at(dirs: &DataDirs, _id: &str, spec: &super::RentedSpec, layout: Layout, s: &mut Session, plan_id: &str, progress: &mut dyn Progress)
                -> Result<super::ops::RentedStatus> {
    let _ = dirs;
    let _lock = layout.lock()?;
    let before = Quirks::load(&layout);
    let mut q = before.clone();
    q.apply(s);
    let r = apply_with(spec, &layout, s, plan_id, &mut q, progress);
    q.keep(&layout, s, &before);
    r
}

const PACK_BY_HAND: &str = "Upload the server pack by hand (its KILN-SERVER-README.txt says how)";

fn apply_with(spec: &super::RentedSpec, layout: &Layout, s: &mut Session, plan_id: &str, q: &mut Quirks, progress: &mut dyn Progress)
              -> Result<super::ops::RentedStatus> {
    let layout = layout.clone();
    let pd = layout.plan();
    let plan: Plan = crate::util::read_json(&pd.join("plan.json"))?
        .filter(|p: &Plan| p.id == plan_id && p.what == "kiln")
        .ok_or_else(|| Error::new(ErrorCode::Conflict, "That plan is no longer waiting: review the Kiln install again."))?;
    let kp: KilnPlan = crate::util::read_json(&pd.join("kiln.json"))?.ok_or_else(|| Error::new(ErrorCode::Conflict, "The Kiln plan is incomplete: review it again."))?;
    push::recover(s, &layout, progress)?;
    // the host must still have what the plan was made from (listed as the plan listed it), and nothing where a new file goes
    let now = listed(s, plan.base.keys().cloned().chain(kp.upload.iter().cloned()))?;
    let same = plan.base.iter().all(|(k, v)| now.get(k) == Some(v))
        && kp.upload.iter().all(|u| plan.base.contains_key(u) || !now.contains_key(u));
    if !same {
        drop_plan(&layout)?;
        return Err(Error::new(ErrorCode::Conflict, "Kiln's files on the server changed since this plan was made. Review it again."));
    }
    s.allow_proxy(true);
    let r = push::token()?;
    let stage_remote = RPath::new(&format!("kiln/.kiln-up-{r}"))?;
    // the backup is made under a temporary name and gets its own only once the install is in: a failed install leaves
    // no empty backup behind to count among the kept ones
    let backup_name = format!("rented-{}-{r}", crate::util::ts_compact(crate::util::now_unix()));
    let backup_remote = RPath::new(&format!("kiln/backups/.kiln-up-{r}-{backup_name}"))?;
    let mut j = Journal { format: 1, plan: plan.id.clone(), phase: Phase::Stage, staged: vec![stage_remote.as_str().into(), backup_remote.as_str().into()],
        done: Vec::new(), parked: Vec::new(), proxy: true, kept: Vec::new() };
    push::save(&layout, &j)?;
    let local = pd.join("kiln-stage");
    // files that go up under their own names in the swap: every file on a host that refused a temporary name before,
    // else those whose temporary name (or the move into place) it refuses now, and every file after the first such
    let mut direct: BTreeSet<String> = BTreeSet::new();
    let total = kp.upload.len().max(1);
    let mut sent = 0usize;
    let staged = (|| -> Result<()> {
        s.mkdir_all(&RPath::new("kiln")?)?;
        for d in &kp.dirs {
            s.mkdir_all(&RPath::new(d)?)?;
        }
        for f in &kp.upload {
            if q.goes_direct() {
                direct.insert(f.clone());
                continue;
            }
            let p = RPath::new(f)?;
            let to = stage_remote.join(f)?;
            progress.report(Some(0.1 + 0.8 * sent as f32 / total as f32), &format!("uploading {f}"));
            match s.mkdir_all(&to.parent().unwrap_or_default()).and_then(|_| s.upload(&p.on(&local), &to)) {
                Ok(_) => sent += 1,
                Err(e) if push::refused(&e) => {
                    progress.report(None, &format!("the server refused the temporary name of {f} ({}): it and the files after it go up under their own names", e.message));
                    q.refused_temp(f);
                    direct.insert(f.clone());
                }
                Err(e) => return Err(push::named(f, e, PACK_BY_HAND)),
            }
        }
        Ok(())
    })();
    if let Err(e) = staged {
        let back = push::roll_back(s, &layout, &mut j, progress)?;
        drop_plan(&layout)?;
        return Err(push::staging_failed(e, back));
    }
    j.phase = Phase::Swap;
    push::save(&layout, &j)?;
    // order: retired files that get no new copy, then the files (dinput8.dll second to last), the receipt last
    let mut order: Vec<String> = kp.retire.iter().filter(|r| !kp.upload.contains(r)).cloned().collect();
    let mut files: Vec<String> = kp.upload.iter().filter(|f| !f.eq_ignore_ascii_case(PROXY) && f.as_str() != RECEIPT).cloned().collect();
    files.sort();
    if kp.upload.iter().any(|f| f.eq_ignore_ascii_case(PROXY)) {
        files.push(PROXY.into());
    }
    files.push(RECEIPT.into());
    order.extend(files);
    let swapped = (|| -> Result<()> {
        for f in &order {
            let p = RPath::new(f)?;
            if kp.retire.contains(f) {
                let to = backup_remote.join(f)?;
                s.mkdir_all(&to.parent().unwrap_or_default())?;
                push::journaled_rename(s, &layout, &mut j, &p, &to)?;
            }
            if kp.upload.contains(f) {
                s.mkdir_all(&p.parent().unwrap_or_default())?;
                if s.stat(&p)?.is_some() {
                    return Err(Error::new(ErrorCode::Conflict, format!("{p} appeared on the server meanwhile")));
                }
                let put = direct.contains(f) || match push::journaled_rename(s, &layout, &mut j, &stage_remote.join(f)?, &p) {
                    Ok(()) => false,
                    Err(e) if push::refused(&e) => {
                        progress.report(None, &format!("the server refused to move {f} into place ({}): it goes up under its own name", e.message));
                        push::refused_move(&layout, &mut j)?;
                        q.refused_temp(f);
                        true
                    }
                    Err(e) => return Err(e),
                };
                if put {
                    progress.report(Some(0.1 + 0.8 * sent as f32 / total as f32), &format!("uploading {f}"));
                    push::store_direct(s, &layout, &mut j, &p.on(&local), &p, &r, progress).map_err(|e| push::named(f, e, PACK_BY_HAND))?;
                    q.stored_direct(f);
                    sent += 1;
                }
            }
        }
        Ok(())
    })();
    if let Err(e) = swapped {
        let back = push::roll_back(s, &layout, &mut j, progress)?;
        drop_plan(&layout)?;
        let how = push::put_back_words(back, &j.kept);
        return Err(Error::new(e.code, format!("{} {how}", e.message)).with_detail(push::put_back_detail(e.detail, back, &j.kept)));
    }
    s.allow_proxy(false);
    // in: from here on an interruption finishes the cleanup, it never puts the install back
    j.phase = Phase::Clean;
    j.parked.push(stage_remote.as_str().into());
    push::save(&layout, &j)?;
    let backups = RPath::new("kiln/backups")?;
    let kept = backups.join(&backup_name)?;
    if s.stat(&backup_remote).ok().flatten().is_some() && s.rename(&backup_remote, &kept).is_err() {
        progress.report(None, &format!("the backup of the old files stays at {backup_remote}"));
    }
    // Kiln backups beyond the newest two (failures here change nothing that matters: the install is in)
    let mut olds: Vec<String> = s.list(&backups).ok().flatten().unwrap_or_default().into_iter()
        .filter(|e| e.kind == Kind::Dir && e.name.starts_with("rented-")).map(|e| e.name).collect();
    olds.sort();
    olds.reverse();
    for old in olds.into_iter().skip(KEEP_BACKUPS) {
        let (Ok(from), Ok(rm)) = (backups.child(&old), backups.child(&format!(".kiln-rm-{r}-{old}"))) else { continue };
        // into the journal first: a rename that happened is cleaned up even after an interruption
        j.parked.push(rm.as_str().into());
        push::save(&layout, &j)?;
        let _ = s.rename(&from, &rm);
    }
    let _ = push::clean(s, &layout, &mut j, progress)?;
    drop_plan(&layout)?;
    let (pulled, _) = mirror::pull_listing(s, &layout, &[RPath::new(RECEIPT)?, RPath::new(PROXY)?], progress)?;
    let id = plan.server.clone();
    super::ops::status_after(&id, spec, &layout, pulled)
}
