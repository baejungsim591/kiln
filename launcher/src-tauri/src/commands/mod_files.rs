//! OS file opens use the same UI drop path: .kiln mods go to the active profile; .kilnpack goes to Crucible's preview.
//! A double-click starts the launcher with the file (Windows `"<launcher>" "%1"`, the NSIS installer's association;
//! Linux `Exec=... %f`, the deb's and the AppImage's entries): when a launcher already runs, the file goes into its
//! inbox (`<data>/mod-file-inbox/`) and this process ends; else this start keeps it until its window is up. Either way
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
    if matches!(find_instance(d), Ok(Found::Running)) {
        return true;
    }
    // gone meanwhile: unless its last round took the file already, this start keeps it
    std::fs::remove_file(&p).is_err_and(|e| e.kind() == std::io::ErrorKind::NotFound)
}

/// Everything queued for this launcher's window, oldest first among the inbox's files (each read once, then removed);
/// anything stale, linked, too big or not a mod or modpack path is dropped unread.
fn take_inbox(d: &DataDirs) -> Result<Vec<String>, Error> {
    let dir = inbox(d);
    kiln_manage::engine_mods::refuse_symlink_path(&d.root, &dir)?;
    let mut files: Vec<(std::time::SystemTime, PathBuf)> = std::fs::read_dir(&dir).into_iter().flatten().flatten()
        .map(|e| (e.metadata().and_then(|m| m.modified()).unwrap_or(std::time::UNIX_EPOCH), e.path())).collect();
    files.sort();
    let mut out = Vec::new();
    for (_, p) in files {
        if p.extension().is_none_or(|s| s != "json") { continue; }
        if std::fs::symlink_metadata(&p).is_ok_and(|m| m.is_file() && !m.is_symlink() && m.len() < 65536
            && m.modified().ok().and_then(|t| t.elapsed().ok()).is_some_and(|t| t.as_secs() < 3600))
            && let Ok(Some(path)) = kiln_manage::util::read_json::<String>(&p)
            && accepted(&path)
        { out.push(path); }
        let _ = std::fs::remove_file(p);
    }
    Ok(out)
}

#[tauri::command]
pub async fn mod_package_files() -> Result<Vec<String>, Error> {
    crate::state::blocking(|| {
        let _writing = crate::state::writing();
        let d = crate::state::dirs()?; // nothing is consumed until the data gate is open
        let mut out = std::mem::take(&mut *HELD.lock().unwrap());
        out.extend(take_inbox(&d)?);
        Ok(out)
    }).await
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn file_arguments_keep_mods_and_modpacks_distinct_and_reject_options() {
        let args = |xs: &[&str]| xs.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let dir = std::env::temp_dir();
        for name in ["a.kiln", "a.KILNPACK"] {
            let file = dir.join(name);
            let p = file.to_str().unwrap();
            assert_eq!(argument(&args(&["kiln", p])), Ok(Some(p)));
            assert_eq!(argument(&args(&["kiln", "--open-mod", p])), Ok(Some(p)));
            assert!(argument(&args(&["kiln", "--open-mod", p, "--selftest"])).is_err());
        }
        assert!(argument(&args(&["kiln", "--open-mod", "/tmp/a.zip"])).is_err());
        assert_ne!(kiln_manage::mod_package::MIME, "application/vnd.kiln.pack+zip");
        // what the associations pass: the path alone (two files selected: one process each); never a relative path
        assert_eq!(argument(&args(&["kiln", "relative.kiln"])), Ok(None));
        let two = [dir.join("a.kiln"), dir.join("b.kiln")].map(|p| p.to_str().unwrap().to_owned());
        assert!(argument(&args(&["kiln", &two[0], &two[1]])).is_err());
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
        assert!(hand_off(&d, file));
        assert!(hand_off(&d, pack));
        // something that is no mod path never reaches the window
        std::fs::write(inbox(&d).join("x.json"), serde_json::to_vec("/etc/passwd").unwrap()).unwrap();
        std::fs::write(inbox(&d).join("y.txt"), "not json").unwrap();
        let mut got = take_inbox(&d).unwrap();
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
