//! OS file opens use the same UI drop path: .kiln mods go to the active profile; .kilnpack goes to Crucible's preview.
//! A double-click starts the launcher with the file (Windows `"<launcher>" "%1"`, the NSIS installer's association;
//! Linux `Exec=... %f`, the deb's and the AppImage's entries): when a launcher already runs, the file goes into its
//! inbox (`<data>/mod-file-inbox/`) and this process waits for a reader to claim it before ending; if that launcher
//! exits first, this start reclaims the file for its own window. With no running launcher it keeps it in memory. Either way
//! the window takes it with [`mod_package_files`] (shell/drop.tsx, every second) and hands it to the same flow as a
//! drop onto the window.
use kiln_manage::{Error, paths::DataDirs};
use std::{path::{Path, PathBuf}, sync::Mutex};
static HELD: Mutex<Vec<String>> = Mutex::new(Vec::new());

fn accepted(path: &str) -> bool {
    let p = Path::new(path);
    p.is_absolute() && (kiln_manage::mod_package::is_package(p)
        || p.extension().is_some_and(|s| s.eq_ignore_ascii_case(kiln_manage::modpack::pack::EXTENSION)))
}

/// Exactly one file, never launcher options embedded in an association invocation.
pub fn argument(args: &[String]) -> Result<Option<&str>, ()> {
    match args {
        [_, path] if accepted(path) => Ok(Some(path)),
        [_, flag, path] if flag == "--open-mod" && accepted(path) => Ok(Some(path)),
        _ if args.iter().skip(1).any(|s| s == "--open-mod" || accepted(s)) => Err(()),
        _ => Ok(None),
    }
}
fn inbox(d: &DataDirs) -> PathBuf { d.root.join("mod-file-inbox") }

/// Finder delivers file URLs to the running process instead of using command-line arguments.
#[cfg(target_os = "macos")]
pub(crate) fn opened(urls: &[tauri::Url]) {
    let mut held = HELD.lock().unwrap();
    for path in urls.iter().filter_map(|url| url.to_file_path().ok()) {
        if let Some(p) = path.to_str().filter(|p| accepted(p)) { held.push(p.into()); }
    }
}

/// Before the data gate: only hand off to a running launcher when its folder explicitly permits it. Otherwise keep
/// the path in memory for this window, as kiln:// links do. No package is opened or code loaded here.
pub fn entry(path: &str) -> bool {
    if let Some(d) = crate::folder::handoff_dirs() && hand_off(&d, path) {
        return false;
    }
    HELD.lock().unwrap().push(path.into());
    true
}

/// True: the launcher that runs with `d` (it holds Crucible's instance lock) has the file in its inbox. False: none
/// runs, the inbox could not be written, or that launcher ended while the file was queued (then the file is taken back,
/// as kiln:// links do, so it never waits in the inbox for a later start).
fn hand_off(d: &DataDirs, path: &str) -> bool {
    hand_off_with(d, path, || std::thread::sleep(std::time::Duration::from_millis(25)))
}

fn hand_off_with(d: &DataDirs, path: &str, mut wait: impl FnMut()) -> bool {
    use kiln_manage::crucible::links::{Found, find_instance};
    if !matches!(find_instance(d), Ok(Found::Running)) {
        return false;
    }
    let dir = inbox(d);
    let queued = (|| -> Result<PathBuf, Error> {
        kiln_manage::engine_mods::refuse_symlink_path(&d.root, &dir)?;
        std::fs::create_dir_all(&dir)?;
        let p = dir.join(format!("{}.json", kiln_manage::util::uuid_v4()?));
        kiln_manage::util::write_atomic_exclusive(&p, &serde_json::to_vec(path)?)?;
        Ok(p)
    })();
    let Ok(p) = queued else { return false };
    loop {
        if std::fs::symlink_metadata(&p).is_err_and(|e| e.kind() == std::io::ErrorKind::NotFound) {
            return true; // a reader claimed it
        }
        if matches!(find_instance(d), Ok(Found::Running)) {
            // A second lock probe is not an acknowledgement: that process can exit
            // immediately after it. Stay until a reader claims the file or it exits.
            wait();
            continue;
        }
        // Gone meanwhile. Removal competes atomically with the reader's rename.
        // If removal fails, leave ownership with the inbox rather than deliver twice.
        return std::fs::remove_file(&p).is_err();
    }
}

/// Everything queued for this launcher's window, oldest first among the inbox's files (each read once, then removed);
/// anything stale, linked, too big or not a mod or modpack path is dropped unread.
fn take_inbox(d: &DataDirs) -> Result<Vec<String>, Error> {
    take_inbox_with(d, |_| {})
}

fn take_inbox_with(d: &DataDirs, mut before_delivery: impl FnMut(&Path)) -> Result<Vec<String>, Error> {
    let dir = inbox(d);
    kiln_manage::engine_mods::refuse_symlink_path(&d.root, &dir)?;
    let mut files: Vec<(std::time::SystemTime, PathBuf)> = std::fs::read_dir(&dir).into_iter().flatten().flatten()
        .map(|e| (e.metadata().and_then(|m| m.modified()).unwrap_or(std::time::UNIX_EPOCH), e.path())).collect();
    files.sort();
    let mut out = Vec::new();
    for (_, p) in files {
        if p.extension().is_none_or(|s| s != "json") { continue; }
        // Claim before reading: another window or the sender's shutdown recovery may
        // take the original name. Exactly one rename/removal can win.
        let Ok(id) = kiln_manage::util::uuid_v4() else { continue };
        let claimed = dir.join(format!("{id}.reading"));
        match std::fs::rename(&p, &claimed) {
            Ok(()) => {},
            Err(_) => continue, // leave this file queued for a later round
        }
        if std::fs::symlink_metadata(&claimed).is_ok_and(|m| m.is_file() && !m.is_symlink() && m.len() < 65536
            && m.modified().ok().and_then(|t| t.elapsed().ok()).is_some_and(|t| t.as_secs() < 3600))
            && let Ok(Some(path)) = kiln_manage::util::read_json::<String>(&claimed)
            && accepted(&path)
        { before_delivery(&p); out.push(path); }
        let _ = std::fs::remove_file(claimed);
    }
    Ok(out)
}

fn take_pending(d: &DataDirs, held: &Mutex<Vec<String>>) -> Result<Vec<String>, Error> {
    let queued = take_inbox(d)?; // a refused inbox must not discard this start's held file
    let mut out = std::mem::take(&mut *held.lock().unwrap());
    out.extend(queued);
    Ok(out)
}

#[tauri::command]
pub async fn mod_package_files() -> Result<Vec<String>, Error> {
    crate::state::blocking(|| {
        let _writing = crate::state::writing();
        let d = crate::state::dirs()?; // nothing is consumed until the data gate is open
        take_pending(&d, &HELD)
    }).await
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn file_arguments_keep_mods_and_modpacks_distinct_and_reject_options() {
        let args = |xs: &[&str]| xs.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let dir = std::env::temp_dir();
        for name in ["a.kiln", "a.KILNPACK", "Better Torches 日本語.kiln"] {
            let file = dir.join(name);
            let p = file.to_str().unwrap();
            assert_eq!(argument(&args(&["kiln", p])), Ok(Some(p)));
            assert_eq!(argument(&args(&["kiln", "--open-mod", p])), Ok(Some(p)));
            assert!(argument(&args(&["kiln", "--open-mod", p, "--selftest"])).is_err());
            for other in ["--selftest", "--kiln-ctrl-c", "--deck", "kiln://crucible/H7QK-3MZP", "nxm://enshrouded/mods/1/files/2"] {
                assert!(argument(&args(&["kiln", p, other])).is_err());
                assert!(argument(&args(&["kiln", other, p])).is_err());
            }
        }
        assert!(argument(&args(&["kiln", "--open-mod", "/tmp/a.zip"])).is_err());
        assert_ne!(kiln_manage::mod_package::MIME, "application/vnd.kiln.pack+zip");
        // what the associations pass: the path alone (two files selected: one process each); never a relative path
        assert_eq!(argument(&args(&["kiln", "relative.kiln"])), Ok(None));
        let two = [dir.join("a.kiln"), dir.join("b.kiln")].map(|p| p.to_str().unwrap().to_owned());
        assert!(argument(&args(&["kiln", &two[0], &two[1]])).is_err());
    }

    #[test]
    fn concurrent_windows_claim_each_queued_file_once() {
        let root = std::env::temp_dir().join(format!("kiln-mod-readers-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let d = DataDirs::at(root.clone());
        std::fs::create_dir_all(inbox(&d)).unwrap();
        for i in 0..64 {
            std::fs::write(inbox(&d).join(format!("{i}.json")), serde_json::to_vec(root.join(format!("Mod {i} 日本語.kiln")).to_str().unwrap()).unwrap()).unwrap();
        }
        let ready = std::sync::Barrier::new(8);
        let mut got = std::thread::scope(|scope| {
            let workers: Vec<_> = (0..8).map(|_| scope.spawn(|| { ready.wait(); take_inbox(&d).unwrap() })).collect();
            workers.into_iter().flat_map(|worker| worker.join().unwrap()).collect::<Vec<_>>()
        });
        assert_eq!(got.len(), 64);
        got.sort();
        got.dedup();
        assert_eq!(got.len(), 64);
        assert_eq!(std::fs::read_dir(inbox(&d)).unwrap().count(), 0);
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn handoff_waits_for_a_claim_and_recovers_if_the_instance_exits() {
        for consumed in [false, true] {
            let root = std::env::temp_dir().join(format!("kiln-mod-shutdown-{consumed}-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&root);
            let d = DataDirs::at(root.clone());
            let mut running = kiln_manage::crucible::links::acquire_instance(&d).unwrap();
            let mut delivered = Vec::new();
            let mut waited = false;
            let path = root.join("Torch 日本語.kiln").to_str().unwrap().to_owned();
            let handed = hand_off_with(&d, &path, || {
                assert!(!waited, "the handoff did not finish after shutdown");
                waited = true;
                if consumed { delivered = take_inbox(&d).unwrap(); }
                drop(running.take()); // exit just after a probe said Running
            });
            assert!(waited, "a running lock alone was treated as delivery");
            assert_eq!(handed, consumed);
            assert_eq!(delivered.len() + usize::from(!handed), 1);
            assert!(take_inbox(&d).unwrap().is_empty());
            std::fs::remove_dir_all(root).unwrap();
        }
    }

    #[cfg(unix)]
    #[test]
    fn an_inbox_error_does_not_discard_this_starts_file() {
        let root = std::env::temp_dir().join(format!("kiln-mod-held-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let d = DataDirs::at(root.clone());
        std::fs::create_dir_all(&root).unwrap();
        let held = Mutex::new(vec![root.join("Torch 日本語.kiln").to_str().unwrap().to_owned()]);
        std::os::unix::fs::symlink(root.join("missing"), inbox(&d)).unwrap();
        assert!(take_pending(&d, &held).is_err());
        assert_eq!(held.lock().unwrap().len(), 1, "held file lost when the inbox was refused");
        std::fs::remove_file(inbox(&d)).unwrap();
        assert_eq!(take_pending(&d, &held).unwrap().len(), 1);
        assert!(take_pending(&d, &held).unwrap().is_empty());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_sender_reclaiming_during_delivery_does_not_install_twice() {
        let root = std::env::temp_dir().join(format!("kiln-mod-reclaim-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let d = DataDirs::at(root.clone());
        std::fs::create_dir_all(inbox(&d)).unwrap();
        let path = root.join("Torch 日本語.kiln").to_str().unwrap().to_owned();
        std::fs::write(inbox(&d).join("test.json"), serde_json::to_vec(&path).unwrap()).unwrap();
        let mut reclaimed = false;
        let got = take_inbox_with(&d, |queued| {
            // The sender observed the old instance exit and tries to keep the file locally.
            reclaimed = std::fs::remove_file(queued).is_ok();
        }).unwrap();
        assert_eq!(usize::from(reclaimed) + got.len(), 1, "sender and reader both delivered the file");
        std::fs::remove_dir_all(root).unwrap();
    }

    /// Double-click with a launcher running: argv -> that launcher's inbox -> its window's `mod_package_files` (the drop
    /// flow). Without one: this start keeps the file (HELD).
    #[test]
    fn a_double_clicked_file_reaches_the_running_launchers_window_once() {
        let root = std::env::temp_dir().join(format!("kiln-mod-files-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(&root).unwrap();
        let d = DataDirs::at(root.join("data"));
        let file = root.join("Better Torches.kiln");
        let pack = root.join("Ashen Frontier.KILNPACK");
        let (file, pack) = (file.to_str().unwrap(), pack.to_str().unwrap());
        // no launcher runs: nothing queued, nothing created in the data folder
        assert!(!hand_off(&d, file));
        assert!(!inbox(&d).exists());
        // a launcher runs (it holds Crucible's instance lock)
        let running = kiln_manage::crucible::links::acquire_instance(&d).unwrap().expect("the running launcher");
        let mut delivered = Vec::new();
        assert!(hand_off_with(&d, file, || delivered.extend(take_inbox(&d).unwrap())));
        assert!(hand_off_with(&d, pack, || delivered.extend(take_inbox(&d).unwrap())));
        // something that is no mod path never reaches the window
        std::fs::write(inbox(&d).join("x.json"), serde_json::to_vec("/etc/passwd").unwrap()).unwrap();
        std::fs::write(inbox(&d).join("y.txt"), "not json").unwrap();
        delivered.extend(take_inbox(&d).unwrap());
        let mut got = delivered;
        got.sort();
        let mut want = vec![file.to_owned(), pack.to_owned()];
        want.sort();
        assert_eq!(got, want);
        assert!(take_inbox(&d).unwrap().is_empty(), "taken once");
        // only what is not the inbox's is left (never read)
        assert_eq!(std::fs::read_dir(inbox(&d)).unwrap().flatten().map(|e| e.file_name()).collect::<Vec<_>>(), ["y.txt"]);
        // that launcher ended: the next double-click starts a window that keeps its file
        drop(running);
        assert!(!hand_off(&d, file));
        assert!(take_inbox(&d).unwrap().is_empty());
        let _ = std::fs::remove_dir_all(&root);
    }
}
