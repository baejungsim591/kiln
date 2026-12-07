//! The mods and DLLs that failed at the last start, from the files that start wrote: kiln/state/mods.json (Kiln mods),
//! native.json, boot.json's plugin and chain lines, and each engine plugin's own state file (kiln/state/<engine>.json:
//! Greeneye, EMF, Shroudtopia, ...). The support report's "N mods or DLLs failed at the last start" finding (report.rs)
//! and the launcher's Play page notice (`launch_state`, HadToRegister 2026-12-01: two Greeneye mods and a Kiln mod did
//! not start and only kiln.log said so) read them here, so both name the same mods.
//!
//! Each failure has a plain [`Cause`] for the player: the mod needs an update for this game build (its signatures were
//! not found in the game's code, or its own status file says an `error_*` state), it failed while starting, or it chose
//! not to start. No log is read.
use crate::engine_mods::EngineStatus;
use crate::game::GameInstall;
use crate::manifest::ModKind;
use crate::state::{BootJson, ChainStatus, ManagedState, ModsJson, NativeJson, NativeModState};
use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// Why a mod did not start, in the player's words (the launcher's notice).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Cause {
    /// Made for another build of the game: its signatures were not found, or the game's layout changed ("needs an update
    /// from its author for this game build").
    Update,
    /// It threw or crashed while starting, or a file of it could not be loaded ("failed while starting").
    Error,
    /// It declined by itself, for a reason of its own ("chose not to start").
    Declined,
}

/// One mod or DLL that failed at the last start.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StartFailure {
    /// The mod's id (a plugin's or chain line's file name).
    pub id: String,
    /// Its display name, when the state file has one ("Hollow Halls Progression").
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    /// `kiln`, `native`, `plugin`, `chain`, or the engine kind (`greeneye`, `emf`, ...).
    pub source: String,
    /// The source in words, as the report says it: `Kiln`, `native`, `Kiln plugin`, `chain.ini`, `Greeneye Loader`.
    pub source_name: String,
    /// The state file's own reason, as written.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    pub cause: Cause,
}

impl StartFailure {
    /// The report's line: `xhl-vein-mining (Kiln): mod xhl-vein-mining: OnLoad failed (...)`.
    pub fn report_line(&self) -> String {
        format!("{} ({}): {}", self.id, self.source_name, self.reason.as_deref().unwrap_or("no reason given"))
    }
}

/// The last start, when the failures must be its own (the launcher): boot.json's pid and write time. mods.json and
/// native.json count when the same process wrote them after boot.json (2 s of slack, as the Play page's last boot
/// line; Wine reuses pids from run to run); an engine plugin's file when it names that pid and, when it gives its time
/// (`updatedUnixMs`, `updated`, `written`), was written after that start's boot began: kiln-greeneye and the other
/// engine plugins write in their `on_ready`, inside `kiln_boot` and before boot.json, so boot.json's time less its
/// `bootMs` (2 s of slack). The start before's file, of the same pid under Wine, was written before this process
/// existed. None: every failure in the files, of whatever start (the support report).
pub struct Run<'a> {
    pub boot: &'a BootJson,
}

impl Run<'_> {
    fn same(&self, pid: u32, written: &str) -> bool {
        let since = crate::util::parse_rfc3339(&self.boot.written).map(|s| s - 2);
        pid == self.boot.pid && match (since, crate::util::parse_rfc3339(written)) {
            (Some(s), Some(w)) => w >= s,
            _ => false,
        }
    }

    /// An engine plugin's state file is of this start (see [`Run`]).
    fn engine_same(&self, st: &serde_json::Value) -> bool {
        if st.get("pid").and_then(|v| v.as_u64()) != Some(u64::from(self.boot.pid)) {
            return false;
        }
        let Some(at) = engine_written_ms(st) else { return true };
        let Some(written) = crate::util::parse_rfc3339(&self.boot.written) else { return false };
        let boot_ms = self.boot.boot_ms.filter(|m| m.is_finite() && *m >= 0.0).unwrap_or(0.0) as i64;
        at >= written.saturating_mul(1000).saturating_sub(boot_ms).saturating_sub(2000)
    }
}

/// When an engine plugin wrote its state file (Unix ms): `updatedUnixMs`, else `updated` (seconds, kiln-shroudforge),
/// else `written` (RFC 3339). None when it gives none of them.
pub(crate) fn engine_written_ms(st: &serde_json::Value) -> Option<i64> {
    if let Some(ms) = st.get("updatedUnixMs").and_then(|v| v.as_i64()) {
        return Some(ms);
    }
    if let Some(s) = st.get("updated").and_then(|v| v.as_i64()) {
        return Some(s.saturating_mul(1000));
    }
    st.get("written").and_then(|v| v.as_str()).and_then(crate::util::parse_rfc3339).map(|s| s.saturating_mul(1000))
}

/// An engine plugin's state of the last start: its kind and the file's JSON.
pub type EngineState<'a> = (ModKind, &'a serde_json::Value);

/// The engine states of [`crate::engine_mods::status`] (the report's), unreadable ones left out.
pub fn engine_states(engines: &[EngineStatus]) -> Vec<EngineState<'_>> {
    engines.iter().filter(|e| e.error.is_none()).filter_map(|e| Some((e.kind, e.state.as_ref()?))).collect()
}

/// Every failure in the files, in the report's order: Kiln mods, native mods, Kiln plugins, chain.ini lines, then each
/// engine's mods. `run`: only the last start's (see [`Run`]). Causes from the files alone (no mod folder is read: see
/// [`with_own_status`]).
pub fn collect(boot: Option<&BootJson>, mods: Option<&ModsJson>, native: Option<&NativeJson>, engines: &[EngineState<'_>],
               run: Option<&Run<'_>>) -> Vec<StartFailure> {
    let mut out = Vec::new();
    if let Some(m) = mods.filter(|m| run.is_none_or(|r| r.same(m.pid, &m.written))) {
        for x in m.mods.iter().filter(|x| x.state == ManagedState::Failed) {
            out.push(failure(&x.id, x.name.as_deref(), "kiln", "Kiln", x.reason.as_deref(), Cause::Error));
        }
    }
    if let Some(n) = native.filter(|n| run.is_none_or(|r| r.same(n.pid, &n.written))) {
        for x in n.mods.iter().filter(|x| x.state == NativeModState::Failed) {
            out.push(failure(&x.id, None, "native", "native", x.reason.as_deref(), Cause::Error));
        }
    }
    if let Some(b) = boot {
        for p in b.plugins.iter().filter(|p| p.status == "failed") {
            out.push(failure(&p.file, None, "plugin", "Kiln plugin", p.error.as_deref(), Cause::Error));
        }
        for c in b.chain.iter().filter(|c| matches!(c.status, ChainStatus::Failed | ChainStatus::Missing)) {
            let file = c.path.rsplit(['\\', '/']).next().unwrap_or(&c.path);
            let status = format!("{:?}", c.status).to_lowercase();
            out.push(failure(file, None, "chain", "chain.ini", Some(&status), Cause::Error));
        }
    }
    for (kind, st) in engines {
        if run.is_some_and(|r| !r.engine_same(st)) {
            continue;
        }
        let names = display_names(st);
        for (id, state, why) in crate::report::engine_mod_lines(st) {
            if !state.as_deref().is_some_and(crate::report::failed_word) { continue; }
            // Greeneye's "did not start": GreeneyeModStart returned false by itself (native/plugins/greeneye hot.cpp)
            let declined = *kind == ModKind::Greeneye && why.as_deref() == Some("did not start");
            let name = names.iter().find(|(i, _)| *i == id).map(|(_, n)| n.as_str());
            out.push(failure(&id, name, kind.as_str(), crate::report::kind_name(*kind), why.as_deref(),
                if declined { Cause::Declined } else { Cause::Error }));
        }
    }
    out
}

/// A Greeneye mod's own word overrides the loader's (the coordinator, 2026-12-01): a mod that did not start and left a
/// `<Name>.status` file with a `state=error_*` line (The Worst Map Mod's `state=error_signature_not_found`, although
/// the loader saw every signature it asked for found) needs an update for this game build. Read in the mod folder
/// greeneye.json names and in `<game>/greeneye/<id>`, and in their `game` subfolder, when that folder lies inside
/// `<game>/greeneye` or `library` (the launcher's Library folder of Greeneye mods, when given).
pub fn with_own_status(mut failures: Vec<StartFailure>, install: &GameInstall, engines: &[EngineState<'_>],
                       library: Option<&Path>) -> Vec<StartFailure> {
    let game_root = install.path.join(crate::engine_mods::GREENEYE_MODS);
    let roots: Vec<PathBuf> = std::iter::once(game_root.clone()).chain(library.map(Path::to_path_buf))
        .filter_map(|r| r.canonicalize().ok()).collect();
    let folders: Vec<(String, String)> = engines.iter().filter(|(k, _)| *k == ModKind::Greeneye)
        .flat_map(|(_, st)| st.get("mods").and_then(|m| m.as_array()).into_iter().flatten())
        .filter_map(|m| Some((m.get("id")?.as_str()?.to_string(), m.get("folder")?.as_str()?.to_string()))).collect();
    for f in failures.iter_mut().filter(|f| f.source == ModKind::Greeneye.as_str() && f.cause != Cause::Update) {
        let named = folders.iter().filter(|(id, _)| *id == f.id).filter_map(|(_, dir)| crate::winpath::to_host(dir, install).ok());
        let dirs: Vec<PathBuf> = named.chain(std::iter::once(game_root.join(&f.id))).collect();
        // the `game` subfolder is judged as its own folder: a link there to anywhere else is not read
        if dirs.iter().any(|d| inside(d, &roots) && (own_error(d) || { let g = d.join("game"); inside(&g, &roots) && own_error(&g) })) {
            f.cause = Cause::Update;
        }
    }
    failures
}

/// The same failures with the causes their reasons give: a reason that names signatures or the game's layout (Kiln's
/// greeneye plugin says "did not start: 2 of its 12 signatures were not found in the game's code") is [`Cause::Update`].
pub fn by_reason(mut failures: Vec<StartFailure>) -> Vec<StartFailure> {
    for f in &mut failures {
        if f.reason.as_deref().is_some_and(names_game_build) { f.cause = Cause::Update; }
    }
    failures
}

/// The last start's failures for the launcher: boot.json's run only, causes from the reasons and the Greeneye mods'
/// own status files. Empty without a boot.json.
pub fn last_start(install: &GameInstall, boot: Option<&BootJson>, mods: Option<&ModsJson>, native: Option<&NativeJson>,
                  library: Option<&Path>) -> Vec<StartFailure> {
    let Some(boot) = boot else { return Vec::new() };
    let states = crate::engine_mods::states(&install.path);
    let engines: Vec<EngineState<'_>> = states.iter().map(|(k, v)| (*k, v)).collect();
    let found = by_reason(collect(Some(boot), mods, native, &engines, Some(&Run { boot })));
    with_own_status(found, install, &engines, library)
}

fn failure(id: &str, name: Option<&str>, source: &str, source_name: &str, reason: Option<&str>, cause: Cause) -> StartFailure {
    StartFailure {
        id: id.to_string(),
        name: name.filter(|n| !n.trim().is_empty() && *n != id).map(str::to_string),
        source: source.to_string(),
        source_name: source_name.to_string(),
        // as written, an empty one too: the report's line says "no reason given" only when there is none (report_line)
        reason: reason.map(str::to_string),
        cause,
    }
}

/// (id, name) of each mod of an engine's state file that has both.
fn display_names(st: &serde_json::Value) -> Vec<(String, String)> {
    st.get("mods").and_then(|m| m.as_array()).into_iter().flatten()
        .filter_map(|m| Some((m.get("id")?.as_str()?.to_string(), m.get("name")?.as_str()?.to_string())))
        .collect()
}

fn names_game_build(reason: &str) -> bool {
    let r = reason.to_ascii_lowercase();
    r.contains("signature") || r.contains("layout changed") || r.contains("layout has changed")
}

/// `dir` exists, is no link, and lies strictly inside one of `roots` (both resolved).
fn inside(dir: &Path, roots: &[PathBuf]) -> bool {
    if dir.components().any(|c| matches!(c, std::path::Component::ParentDir)) { return false; }
    if std::fs::symlink_metadata(dir).map(|m| crate::quick::import_is_link(&m) || !m.is_dir()).unwrap_or(true) { return false; }
    let Ok(d) = dir.canonicalize() else { return false };
    roots.iter().any(|r| d != *r && d.starts_with(r))
}

/// Status files read per folder, bytes per file, and the folder's entries looked at (a mod folder with thousands of files
/// costs no more than this on every poll of the Play page).
const STATUS_FILES: usize = 8;
const STATUS_BYTES: u64 = 16 * 1024;
const STATUS_ENTRIES: usize = 512;

/// A top-level `*.status` file in `dir` with a `state=error_...` line (a Greeneye mod's own record of its start).
fn own_error(dir: &Path) -> bool {
    let Ok(rd) = std::fs::read_dir(dir) else { return false };
    rd.take(STATUS_ENTRIES).flatten().map(|e| e.path())
        .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("status")))
        .take(STATUS_FILES)
        .any(|p| read_status(&p).is_some_and(|text| status_says_error(&text)))
}

/// At most [`STATUS_BYTES`] of a plain file, through one handle opened without following a link (Unix O_NOFOLLOW, and
/// O_NONBLOCK so that a FIFO put there cannot hold the read; Windows: the reparse point itself, then refused), and only
/// when that handle is a regular file. None otherwise.
fn read_status(path: &Path) -> Option<String> {
    use std::io::Read;
    let mut o = std::fs::OpenOptions::new();
    o.read(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        o.custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        o.custom_flags(0x0020_0000); // FILE_FLAG_OPEN_REPARSE_POINT
    }
    let f = o.open(path).ok()?;
    let m = f.metadata().ok()?;
    if crate::quick::import_is_link(&m) || !m.is_file() {
        return None;
    }
    let mut bytes = Vec::new();
    f.take(STATUS_BYTES).read_to_end(&mut bytes).ok()?;
    Some(String::from_utf8_lossy(&bytes).into_owned())
}

/// A Greeneye mod's status text says an `error_*` state (`state=error_signature_not_found`).
pub fn status_says_error(text: &str) -> bool {
    text.lines().filter_map(|l| l.trim().strip_prefix("state=")).any(|v| v.trim().to_ascii_lowercase().starts_with("error_"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::BootPlugin;
    use serde_json::json;

    fn boot(pid: u32, written: &str) -> BootJson {
        serde_json::from_value(json!({
            "format": 1, "kiln": "0.2.0-dev.32.9", "pid": pid, "written": written, "side": "client", "hooks": true,
            "profile": { "mode": "active", "generation": 1 },
        })).unwrap()
    }

    fn kiln_mods(pid: u32, written: &str) -> ModsJson {
        serde_json::from_value(json!({
            "format": 1, "pid": pid, "written": written, "generation": 1,
            "mods": [
                { "id": "xhl-vein-mining", "version": "0.1.1", "state": "failed",
                  "reason": "mod xhl-vein-mining: OnLoad failed (InvalidOperationException: The XHL gameplay library failed to start (2). See kiln.log. (in OnLoad))" },
                { "id": "busy-hands", "version": "0.2.10", "name": "Busy Hands", "state": "loaded" },
            ],
        })).unwrap()
    }

    fn greeneye(pid: u32) -> serde_json::Value {
        json!({ "plugin": "kiln-greeneye", "pid": pid, "status": "running", "mods": [
            { "id": "hollow-halls-progression", "name": "Hollow Halls Progression", "status": "failed",
              "reason": "did not start: 2 of its 12 signatures were not found in the game's code", "folder": "C:\\nowhere\\hollow-halls-progression" },
            { "id": "find", "name": "Find - Base Storage Search", "status": "failed", "reason": "did not start" },
            { "id": "quick-deposit", "name": "Quick Deposit", "status": "started", "reason": "" },
            { "id": "unlock-map-markers", "name": "The Worst Map Mod", "status": "failed", "reason": "did not start" },
        ]})
    }

    #[test]
    fn the_report_lines_stay_as_they_were() {
        let b = boot(40116, "2026-12-01T20:52:20Z");
        let m = kiln_mods(40116, "2026-12-01T20:52:38Z");
        let g = greeneye(40116);
        let lines: Vec<String> = collect(Some(&b), Some(&m), None, &[(ModKind::Greeneye, &g)], None).iter().map(StartFailure::report_line).collect();
        assert_eq!(lines, [
            "xhl-vein-mining (Kiln): mod xhl-vein-mining: OnLoad failed (InvalidOperationException: The XHL gameplay library failed to start (2). See kiln.log. (in OnLoad))",
            "hollow-halls-progression (Greeneye Loader): did not start: 2 of its 12 signatures were not found in the game's code",
            "find (Greeneye Loader): did not start",
            "unlock-map-markers (Greeneye Loader): did not start",
        ]);
    }

    #[test]
    fn causes_follow_the_reasons() {
        let b = boot(40116, "2026-12-01T20:52:20Z");
        let m = kiln_mods(40116, "2026-12-01T20:52:38Z");
        let g = greeneye(40116);
        let f = by_reason(collect(Some(&b), Some(&m), None, &[(ModKind::Greeneye, &g)], Some(&Run { boot: &b })));
        let got: Vec<(&str, Option<&str>, Cause)> = f.iter().map(|f| (f.id.as_str(), f.name.as_deref(), f.cause)).collect();
        assert_eq!(got, [
            ("xhl-vein-mining", None, Cause::Error),
            ("hollow-halls-progression", Some("Hollow Halls Progression"), Cause::Update),
            ("find", Some("Find - Base Storage Search"), Cause::Declined),
            ("unlock-map-markers", Some("The Worst Map Mod"), Cause::Declined),
        ]);
    }

    #[test]
    fn only_the_last_start_counts_for_the_launcher() {
        let b = boot(500, "2026-12-01T21:00:00Z");
        // the run before's mods.json (another pid) and the same pid from an hour before (Wine reuses pids)
        let other_pid = kiln_mods(40116, "2026-12-01T21:00:05Z");
        let older = kiln_mods(500, "2026-12-01T20:00:00Z");
        let g_other = greeneye(40116);
        let run = Run { boot: &b };
        assert!(collect(Some(&b), Some(&other_pid), None, &[(ModKind::Greeneye, &g_other)], Some(&run)).is_empty());
        assert!(collect(Some(&b), Some(&older), None, &[], Some(&run)).is_empty());
        // written a second before boot.json by the same process: still this run (2 s of slack)
        let same = kiln_mods(500, "2026-12-01T20:59:59Z");
        assert_eq!(collect(Some(&b), Some(&same), None, &[], Some(&run)).len(), 1);
        // an engine file without a pid is of no known start
        let no_pid = json!({ "mods": [{ "id": "x", "status": "failed", "reason": "did not start" }] });
        assert!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &no_pid)], Some(&run)).is_empty());
    }

    #[test]
    fn plugins_and_chain_lines_are_failures_too() {
        let mut b = boot(1, "2026-12-01T21:00:00Z");
        b.plugins.push(BootPlugin { file: "kiln-flame.dll".into(), id: None, version: None, status: "failed".into(), error: Some("LoadLibrary 126".into()) });
        b.chain = serde_json::from_value(json!([{ "path": "C:\\g\\kiln\\chain\\x\\ReShade64.dll", "source": "profile", "status": "missing" }])).unwrap();
        let f = collect(Some(&b), None, None, &[], None);
        assert_eq!(f.iter().map(StartFailure::report_line).collect::<Vec<_>>(),
            ["kiln-flame.dll (Kiln plugin): LoadLibrary 126", "ReShade64.dll (chain.ini): missing"]);
    }

    #[test]
    fn a_mods_own_error_state_means_an_update() {
        assert!(status_says_error("state=error_signature_not_found\npatched=0\n"));
        assert!(status_says_error("  state=ERROR_layout_changed\n"));
        assert!(!status_says_error("state=patched\npatched=4\n"));
        assert!(!status_says_error("laststate=error_x\n"));

        let root = std::env::temp_dir().join(format!("kl-startfail-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let game = root.join("game");
        std::fs::create_dir_all(game.join("greeneye/unlock-map-markers")).unwrap();
        std::fs::create_dir_all(game.join("greeneye/find/game")).unwrap();
        std::fs::write(game.join("greeneye/unlock-map-markers/UnlockMapMarkers.status"), "state=error_signature_not_found\npatched=0\n").unwrap();
        std::fs::write(game.join("greeneye/find/game/Find.status"), "state=running\n").unwrap();
        let install = GameInstall {
            id: "g".into(), kind: crate::game::GameKind::Client, path: game.clone(), exe: "enshrouded.exe".into(),
            app_id: crate::CLIENT_APP_ID, library: None, platform: crate::game::Platform::Proton, prefix: None, build_id: None,
            exe_sha256: None, steam_flavor: None, path_mode: crate::game::PathMode::Native, source: "steam".into(),
        };
        let b = boot(7, "2026-12-01T21:00:00Z");
        let g = greeneye(7);
        let engines = [(ModKind::Greeneye, &g)];
        let f = with_own_status(by_reason(collect(Some(&b), None, None, &engines, Some(&Run { boot: &b }))), &install, &engines, None);
        let got: Vec<(&str, Cause)> = f.iter().map(|f| (f.id.as_str(), f.cause)).collect();
        assert_eq!(got, [("hollow-halls-progression", Cause::Update), ("find", Cause::Declined), ("unlock-map-markers", Cause::Update)]);
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn an_empty_reason_keeps_the_reports_old_line() {
        // before start_failures.rs the report wrote `x.reason.unwrap_or("no reason given")`: an empty reason stayed empty
        let mut m = kiln_mods(1, "2026-12-01T21:00:05Z");
        m.mods[0].reason = Some(String::new());
        let mut n: NativeJson = serde_json::from_value(json!({
            "format": 1, "pid": 1, "written": "2026-12-01T21:00:05Z", "policy": "always",
            "mods": [{ "id": "fps-unlock", "state": "failed" }],
        })).unwrap();
        let lines = |m: &ModsJson, n: &NativeJson| collect(None, Some(m), Some(n), &[], None).iter().map(StartFailure::report_line).collect::<Vec<_>>();
        assert_eq!(lines(&m, &n), ["xhl-vein-mining (Kiln): ", "fps-unlock (native): no reason given"]);
        n.mods[0].reason = Some(String::new());
        assert_eq!(lines(&m, &n)[1], "fps-unlock (native): ");
    }

    #[test]
    fn an_engine_file_of_the_start_before_with_the_same_pid_does_not_count() {
        // Wine gives the game the same pid start after start: boot.json at 21:00:30 after a boot of 25 s began at 21:00:05
        let mut b = boot(32, "2026-12-01T21:00:30Z");
        b.boot_ms = Some(25_000.0);
        let run = Run { boot: &b };
        let at = |ms: i64| { let mut g = greeneye(32); g["updatedUnixMs"] = json!(ms); g };
        let begun = crate::util::parse_rfc3339("2026-12-01T21:00:05Z").unwrap() * 1000;
        // written as the start before ended (a minute earlier): not this start's
        assert!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &at(begun - 60_000))], Some(&run)).is_empty());
        // written in this start's on_ready, before boot.json, and at its end
        assert_eq!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &at(begun + 3_000))], Some(&run)).len(), 3);
        assert_eq!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &at(begun + 3_600_000))], Some(&run)).len(), 3);
        // kiln-shroudforge's `updated` is in seconds
        let mut sf = greeneye(32);
        sf["updated"] = json!(begun / 1000 - 600);
        assert!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &sf)], Some(&run)).is_empty());
        // the support report takes every start's file
        assert_eq!(collect(Some(&b), None, None, &[(ModKind::Greeneye, &at(begun - 60_000))], None).len(), 3);
    }

    #[cfg(unix)]
    #[test]
    fn status_files_are_read_only_inside_the_greeneye_folders() {
        let root = std::env::temp_dir().join(format!("kl-startfail-links-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let game = root.join("game");
        let outside = root.join("outside");
        std::fs::create_dir_all(&outside).unwrap();
        std::fs::write(outside.join("Other.status"), "state=error_signature_not_found\n").unwrap();
        // find's `game` subfolder and unlock-map-markers' folder are links to a folder outside <game>/greeneye
        std::fs::create_dir_all(game.join("greeneye/find")).unwrap();
        std::os::unix::fs::symlink(&outside, game.join("greeneye/find/game")).unwrap();
        std::os::unix::fs::symlink(&outside, game.join("greeneye/unlock-map-markers")).unwrap();
        // hollow-halls-progression's status file is a FIFO: never opened in a way that waits for a writer
        std::fs::create_dir_all(game.join("greeneye/hollow-halls-progression")).unwrap();
        let fifo = std::ffi::CString::new(game.join("greeneye/hollow-halls-progression/Hhp.status").into_os_string().into_encoded_bytes()).unwrap();
        assert_eq!(unsafe { libc::mkfifo(fifo.as_ptr(), 0o600) }, 0);
        let install = GameInstall {
            id: "g".into(), kind: crate::game::GameKind::Client, path: game.clone(), exe: "enshrouded.exe".into(),
            app_id: crate::CLIENT_APP_ID, library: None, platform: crate::game::Platform::Proton, prefix: None, build_id: None,
            exe_sha256: None, steam_flavor: None, path_mode: crate::game::PathMode::Native, source: "steam".into(),
        };
        let b = boot(7, "2026-12-01T21:00:00Z");
        let g = greeneye(7);
        let engines = [(ModKind::Greeneye, &g)];
        // causes from the files alone (no by_reason): hollow-halls-progression stays Error
        let f = with_own_status(collect(Some(&b), None, None, &engines, Some(&Run { boot: &b })), &install, &engines, None);
        let got: Vec<(&str, Cause)> = f.iter().map(|f| (f.id.as_str(), f.cause)).collect();
        assert_eq!(got, [("hollow-halls-progression", Cause::Error), ("find", Cause::Declined), ("unlock-map-markers", Cause::Declined)]);
        let _ = std::fs::remove_dir_all(&root);
    }
}
