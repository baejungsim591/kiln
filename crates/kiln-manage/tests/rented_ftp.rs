//! Kiln's FTP client against a small FTP server in this test (127.0.0.1, std sockets, a folder on disk), set up the
//! way hosts that broke the launcher's Kiln install are (32.18, a G-Portal server): one passive port for every data
//! connection, a filter that refuses some names (550 permission denied), data connections the host refuses (dropped,
//! the transfer answered 425) and a passive port that stops answering (the EPSV answer names a port nobody listens
//! on). Every fault is counted, never timed, so the tests do not depend on the runner's speed. No Docker: it runs on
//! the Windows runner too. The client side is the launcher's own: `ops::open`, `kiln::plan_at` and `kiln::apply_at`.
use kiln_manage::rented::ftp::Ftp;
use kiln_manage::rented::mirror::Layout;
use kiln_manage::rented::path::RPath;
use kiln_manage::rented::quirks::Quirks;
use kiln_manage::rented::transport::{Session, Transport, ATTEMPTS};
use kiln_manage::rented::{kiln, ops, Auth, Protocol, RentedSpec, Secret};
use kiln_manage::task::NoProgress;
use kiln_manage::ErrorCode;
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn tmp(tag: &str) -> Tmp {
    let p = std::env::temp_dir().join(format!("km-rented-ftp-{tag}-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&p);
    std::fs::create_dir_all(&p).unwrap();
    Tmp(p)
}

/// What the server refuses.
#[derive(Default, Clone)]
struct Rules {
    /// STOR of a path for which this says yes: 550 permission denied (G-Portal's answer).
    refuse_stor: Option<fn(&str) -> bool>,
    /// The first `n` STORs of a path for which this says yes: the data connection is dropped and the transfer answered
    /// 425 (a host over its limit of data connections).
    drop_stor: Option<(fn(&str) -> bool, u32)>,
    /// The reply to a path read when nothing is there (some hosts use 501, not 550).
    missing_reply: Option<&'static str>,
    /// Only LIST, CWD and SIZE, without MLSD/MLST.
    no_mlsd: bool,
    mdtm_reply: Option<&'static str>,
    // For /gone, reject a data read either before or after the preliminary 150.
    reject_read: Option<bool>,
    refuse_passive: bool,
    /// Reject this command on boot.json, or understate its size (a stale or misleading stat).
    boot_refusal: Option<(&'static str, &'static str)>,
    boot_size: Option<u64>,
    /// Windows paths preserve their listed spelling but accept other letter case.
    case_insensitive_paths: bool,
}

/// Faults set while the server runs (shared by every control connection).
#[derive(Default)]
struct Faults {
    /// The next this many EPSV answers name a passive port nobody listens on: the client's connection to it fails
    /// (G-Portal's port 58000 stopped answering; on 127.0.0.1 a closed port refuses at once, which takes the client's
    /// same path as a time-out: a data connection that never opened).
    dead: u32,
    /// Every EPSV answer does (passive ports blocked from the start).
    dead_all: bool,
}

#[derive(Default)]
struct Seen {
    commands: Vec<String>,
    stor: Vec<String>,
    refused: Vec<String>,
    /// Transfers answered 425 ([`Rules::drop_stor`]).
    dropped: u32,
    /// EPSV commands answered, and of those the ones that named the dead port.
    epsv: u32,
    dead: u32,
    missing: Vec<String>,
}

struct Server {
    port: u16,
    seen: Arc<Mutex<Seen>>,
    faults: Arc<Mutex<Faults>>,
}

fn start(root: &Path, rules: Rules) -> Server {
    let ctrl = TcpListener::bind("127.0.0.1:0").unwrap();
    // one passive port for every data connection, as G-Portal's (58000)
    let data = Arc::new(TcpListener::bind("127.0.0.1:0").unwrap());
    // a port that was free a moment ago, closed again: nothing listens there
    let dead = TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
    let port = ctrl.local_addr().unwrap().port();
    let seen = Arc::new(Mutex::new(Seen::default()));
    let faults = Arc::new(Mutex::new(Faults::default()));
    let (root, s2, f2) = (root.to_path_buf(), seen.clone(), faults.clone());
    std::thread::spawn(move || {
        for c in ctrl.incoming() {
            let Ok(c) = c else { continue };
            let (root, data, rules, seen, faults) = (root.clone(), data.clone(), rules.clone(), s2.clone(), f2.clone());
            std::thread::spawn(move || {
                let _ = Conn::run(c, &root, &data, dead, &rules, &seen, &faults);
            });
        }
    });
    Server { port, seen, faults }
}

/// One control connection.
struct Conn<'a> {
    w: TcpStream,
    root: &'a Path,
    data: &'a TcpListener,
    dead: u16,
    rules: &'a Rules,
    seen: &'a Mutex<Seen>,
    faults: &'a Mutex<Faults>,
    rest: u64,
    rnfr: Option<PathBuf>,
}

fn mlsd_line(p: &Path, name: &str) -> String {
    let md = std::fs::metadata(p).unwrap();
    if md.is_dir() { format!("type=dir; {name}") } else { format!("type=file;size={}; {name}", md.len()) }
}

impl<'a> Conn<'a> {
    fn run(c: TcpStream, root: &Path, data: &TcpListener, dead: u16, rules: &Rules, seen: &Mutex<Seen>, faults: &Mutex<Faults>) -> std::io::Result<()> {
        let mut r = BufReader::new(c.try_clone()?);
        let mut s = Conn { w: c, root, data, dead, rules, seen, faults, rest: 0, rnfr: None };
        s.say("220 test server")?;
        let mut line = String::new();
        loop {
            line.clear();
            if r.read_line(&mut line)? == 0 {
                return Ok(());
            }
            let l = line.trim_end_matches(['\r', '\n']);
            let (cmd, arg) = l.split_once(' ').unwrap_or((l, ""));
            if !s.handle(&cmd.to_ascii_uppercase(), arg)? {
                return Ok(());
            }
        }
    }

    fn say(&mut self, s: &str) -> std::io::Result<()> {
        self.w.write_all(format!("{s}\r\n").as_bytes())
    }

    fn missing(&mut self, cmd: &str, arg: &str) -> std::io::Result<()> {
        self.seen.lock().unwrap().missing.push(format!("{cmd} {arg}"));
        self.say(self.rules.missing_reply.unwrap_or("550 not found"))
    }

    fn path(&self, arg: &str) -> PathBuf {
        let rel = arg.trim_start_matches('/');
        assert!(!rel.split('/').any(|s| s == ".."), "{arg}");
        if !self.rules.case_insensitive_paths {
            return if rel.is_empty() { self.root.to_path_buf() } else { self.root.join(rel) };
        }
        let mut p = self.root.to_path_buf();
        for name in rel.split('/').filter(|n| !n.is_empty()) {
            let exact = p.join(name);
            p = if exact.exists() { exact } else {
                std::fs::read_dir(&p).into_iter().flatten().flatten()
                    .find(|e| e.file_name().to_string_lossy().eq_ignore_ascii_case(name))
                    .map(|e| e.path()).unwrap_or(exact)
            };
        }
        p
    }

    /// The data connection the client opened after EPSV (taken whatever the answer to the command will be: one left
    /// waiting would be the next command's).
    fn take(&mut self) -> std::io::Result<TcpStream> {
        self.data.set_nonblocking(true)?;
        let deadline = Instant::now() + Duration::from_secs(10);
        let sock = loop {
            match self.data.accept() {
                Ok((s, _)) => break s,
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock && Instant::now() < deadline => std::thread::sleep(Duration::from_millis(2)),
                Err(e) => return Err(e),
            }
        };
        sock.set_nonblocking(false)?;
        Ok(sock)
    }

    /// The data connection for a transfer, or None when the host refuses it (`drop`: dropped, 425 said).
    fn accept(&mut self, drop_it: bool) -> std::io::Result<Option<TcpStream>> {
        let sock = self.take()?;
        if drop_it {
            drop(sock);
            self.seen.lock().unwrap().dropped += 1;
            self.say("425 Can't open data connection")?;
            return Ok(None);
        }
        self.say("150 ok")?;
        Ok(Some(sock))
    }

    fn handle(&mut self, cmd: &str, arg: &str) -> std::io::Result<bool> {
        self.seen.lock().unwrap().commands.push(format!("{cmd} {arg}"));
        if arg.ends_with("/boot.json") && let Some((op, reply)) = self.rules.boot_refusal && op == cmd {
            if cmd == "RETR" { drop(self.take()?); }
            return self.say(reply).map(|_| true);
        }
        let p = self.path(arg);
        match cmd {
            "USER" => self.say("331 password")?,
            "PASS" => self.say("230 in")?,
            "FEAT" if self.rules.mdtm_reply.is_some() => self.say("211-Features:\r\n MDTM\r\n SIZE\r\n211 End")?,
            "FEAT" if self.rules.no_mlsd => self.say("211-Features:\r\n EPSV\r\n SIZE\r\n211 End")?,
            "FEAT" => self.say("211-Features:\r\n MLST type*;size*;\r\n EPSV\r\n SIZE\r\n UTF8\r\n REST STREAM\r\n211 End")?,
            "OPTS" | "TYPE" | "NOOP" => self.say("200 ok")?,
            "PWD" => self.say("257 \"/\" is the current directory")?,
            "EPSV" if self.rules.refuse_passive => self.say("502 not supported")?,
            "PASV" if self.rules.refuse_passive => self.say("550 Unavailable")?,
            "EPSV" => {
                let dead = {
                    let mut f = self.faults.lock().unwrap();
                    let dead = f.dead_all || f.dead > 0;
                    f.dead = f.dead.saturating_sub(1);
                    dead
                };
                {
                    let mut seen = self.seen.lock().unwrap();
                    seen.epsv += 1;
                    seen.dead += u32::from(dead);
                }
                let port = if dead { self.dead } else { self.data.local_addr()?.port() };
                self.say(&format!("229 Entering Extended Passive Mode (|||{port}|)"))?
            }
            "CWD" => if p.is_dir() { self.say("250 ok")? } else { self.missing(cmd, arg)? },
            "MLST" => {
                if p.exists() {
                    let l = if arg.ends_with("/boot.json") && let Some(size) = self.rules.boot_size {
                        format!("type=file;size={size}; {arg}")
                    } else { mlsd_line(&p, arg) };
                    self.say(&format!("250-Listing\r\n {l}\r\n250 End"))?
                } else {
                    self.missing(cmd, arg)?
                }
            }
            "SIZE" => match std::fs::metadata(&p) {
                Ok(m) if m.is_file() => self.say(&format!("213 {}", if arg.ends_with("/boot.json") { self.rules.boot_size.unwrap_or(m.len()) } else { m.len() }))?,
                _ => self.missing(cmd, arg)?,
            },
            "MDTM" => self.say(self.rules.mdtm_reply.unwrap_or("502 unsupported"))?,
            "MLSD" | "LIST" | "RETR" if arg.ends_with("/gone") && self.rules.reject_read.is_some() => {
                let mut sock = self.take()?;
                if self.rules.reject_read == Some(true) {
                    self.say("150 starting")?;
                    drop(sock);
                    self.say("501 No such directory")?;
                } else {
                    // A non-UTF-8 name echoed by the host. It keeps the socket until the client closes it.
                    self.w.write_all(b"501 \xff: NO SUCH DIRECTORY\r\n")?;
                    sock.set_read_timeout(Some(Duration::from_secs(3)))?;
                    assert_eq!(sock.read(&mut [0])?, 0);
                }
            }
            "MLSD" | "LIST" => {
                let p = self.path(arg.trim_start_matches("-a").trim_start());
                if !p.is_dir() {
                    drop(self.take()?);
                    return self.missing(cmd, arg).map(|_| true);
                }
                let Some(mut d) = self.accept(false)? else { return Ok(true) };
                for e in std::fs::read_dir(&p)? {
                    let e = e?;
                    let name = e.file_name().into_string().unwrap();
                    let l = if cmd == "MLSD" { mlsd_line(&e.path(), &name) } else {
                        let md = e.metadata()?;
                        let kind = if md.is_symlink() { "lrwxrwxrwx" } else if md.is_dir() { "drwxr-xr-x" } else { "-rw-r--r--" };
                        format!("{kind} 1 u g {} Jan 01 2026 {name}", md.len())
                    };
                    d.write_all(format!("{l}\r\n").as_bytes())?;
                }
                drop(d);
                self.say("226 done")?
            }
            "MKD" => match std::fs::create_dir(&p) {
                Ok(()) => self.say("257 created")?,
                Err(_) => self.say("550 can't")?,
            },
            "REST" => {
                self.rest = arg.parse().unwrap_or(0);
                self.say("350 ok")?
            }
            "STOR" | "APPE" => {
                if self.rules.refuse_stor.is_some_and(|f| f(arg)) {
                    // the data connection the client opened first is taken and dropped, as a server does
                    drop(self.take()?);
                    self.seen.lock().unwrap().refused.push(arg.to_string());
                    return self.say("550 permission denied").map(|_| true);
                }
                let drop_it = self.rules.drop_stor.is_some_and(|(f, n)| f(arg) && self.seen.lock().unwrap().dropped < n);
                let Some(mut d) = self.accept(drop_it)? else { return Ok(true) };
                let mut buf = Vec::new();
                d.read_to_end(&mut buf)?;
                let mut f = std::fs::OpenOptions::new().create(true).write(true).truncate(cmd == "STOR" && self.rest == 0).open(&p)?;
                if cmd == "APPE" || self.rest > 0 {
                    use std::io::Seek;
                    f.seek(std::io::SeekFrom::Start(if cmd == "APPE" { f.metadata()?.len() } else { self.rest }))?;
                }
                f.write_all(&buf)?;
                self.rest = 0;
                self.seen.lock().unwrap().stor.push(arg.to_string());
                self.say("226 stored")?
            }
            "RETR" => {
                if !p.is_file() {
                    drop(self.take()?);
                    return self.missing(cmd, arg).map(|_| true);
                }
                let Some(mut d) = self.accept(false)? else { return Ok(true) };
                d.write_all(&std::fs::read(&p)?)?;
                drop(d);
                self.say("226 sent")?
            }
            "RNFR" => {
                self.rnfr = Some(p.clone());
                self.say(if p.exists() { "350 ready" } else { "550 not found" })?
            }
            "RNTO" => {
                let from = self.rnfr.take().unwrap();
                if p.exists() {
                    self.say("550 exists")?
                } else {
                    std::fs::rename(from, &p)?;
                    self.say("250 moved")?
                }
            }
            "DELE" => self.say(if std::fs::remove_file(&p).is_ok() { "250 deleted" } else { "550 can't" })?,
            "RMD" => self.say(if std::fs::remove_dir(&p).is_ok() { "250 deleted" } else { "550 can't" })?,
            "QUIT" => {
                self.say("221 bye")?;
                return Ok(false);
            }
            _ => self.say("502 not here")?,
        }
        Ok(true)
    }
}

fn spec(port: u16) -> RentedSpec {
    RentedSpec { host: "127.0.0.1".into(), port, protocol: Protocol::Ftp, user: "kiln".into(), auth: Auth::Password, dir: "/".into(),
        pin: None, plain_ok: true, limit_kib: 0, panel_url: None }
}

fn session(port: u16) -> Session {
    ops::open(&spec(port), &Secret::new("pw")).unwrap().with_pauses(vec![Duration::from_millis(20)], vec![Duration::from_millis(300)])
}

fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

const EW: &str = "kiln/plugins/enshwick/enshwick-version.txt";

/// A runtime bundle shaped like the server's: the loader, the core, some of .NET's many small files, Enshwick (its
/// version file is the one G-Portal refused) and the sigdb after it.
fn bundle(dirs: &kiln_manage::paths::DataDirs, root: &Path, tag: &str, dotnet: usize) -> String {
    let st = root.join(format!("stage-{tag}"));
    put(&st, "kiln-runtime.json", br#"{
  "format": 1, "kiln": "0.2.0-dev", "abi": 2, "api": "0.2.28", "dotnet": "10.0.14",
  "components": { "core": { "sides": ["server", "client"], "default": true } },
  "config": ["kiln/kiln.json"]
}"#);
    put(&st, "core/dinput8.dll", &kiln_manage::pe::build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], format!("KilnProxy/2 0.2.0-dev+{tag}\0").as_bytes()));
    put(&st, "core/kiln/kiln-core.dll", format!("core {tag}").as_bytes());
    put(&st, "core/kiln/kiln.json", b"{}\n");
    for i in 0..dotnet {
        put(&st, &format!("core/kiln/dotnet/shared/Microsoft.NETCore.App/10.0.14/System.Part{i:02}.dll"), format!("{tag} {i}").repeat(50).as_bytes());
    }
    put(&st, "core/kiln/plugins/enshwick/LICENSE.txt", b"MIT");
    put(&st, &format!("core/{EW}"), format!("v1.0.0-alpha.14\n{tag}\n").as_bytes());
    put(&st, "core/kiln/sigdb/server.json", b"{}");
    let zip = kiln_manage::bundle::create(&st, &root.join(format!("out-{tag}")), &kiln_manage::bundle::CreateOptions { source_date_epoch: 1_793_793_600, git: "f01d3a5".into() }).unwrap();
    kiln_manage::bundle::import(dirs, &zip).unwrap().version
}

struct Host {
    t: Tmp,
    srv: Server,
    dirs: kiln_manage::paths::DataDirs,
    layout: Layout,
}

impl Host {
    fn new(tag: &str, rules: Rules) -> Host {
        let t = tmp(tag);
        let game = t.0.join("game");
        put(&game, "enshrouded_server.json", b"{}");
        put(&game, "enshrouded_server.exe", b"");
        let srv = start(&game, rules);
        let dirs = kiln_manage::paths::DataDirs::at(t.0.join("data"));
        let layout = Layout::new(t.0.join("srv"));
        Host { t, srv, dirs, layout }
    }
    fn game(&self) -> PathBuf {
        self.t.0.join("game")
    }
    fn install(&self, v: &str) -> kiln_manage::Result<ops::RentedStatus> {
        let p = kiln::plan_at(&self.dirs, "gp", self.layout.clone(), &mut session(self.srv.port), v, &mut NoProgress).unwrap();
        kiln::apply_at(&self.dirs, "gp", &spec(self.srv.port), self.layout.clone(), &mut session(self.srv.port), &p.id, &mut NoProgress)
    }
    /// Every file in the game folder, sorted (no temporary names may be among them after a change).
    fn files(&self) -> Vec<String> {
        fn walk(root: &Path, d: &Path, out: &mut Vec<String>) {
            for e in std::fs::read_dir(d).unwrap() {
                let e = e.unwrap();
                if e.path().is_dir() { walk(root, &e.path(), out) } else { out.push(e.path().strip_prefix(root).unwrap().to_string_lossy().replace('\\', "/")) }
            }
        }
        let mut v = Vec::new();
        walk(&self.game(), &self.game(), &mut v);
        v.sort();
        v
    }
}

fn no_temp_names(h: &Host) {
    let f = h.files();
    assert!(f.iter().all(|p| ![".kiln-up-", ".kiln-old-", ".kiln-rm-"].iter().any(|t| p.contains(t))), "{f:?}");
}

#[test]
fn a_missing_optional_mod_root_answered_501_does_not_break_reading_the_server() {
    let h = Host::new("missing-root", Rules { missing_reply: Some("501 No such directory."), ..Default::default() });
    put(&h.game(), "mods/keep/config.json", b"{}");
    let st = ops::status_at(&h.dirs, "ftp501", &spec(h.srv.port), h.layout.clone(), &mut session(h.srv.port), &mut NoProgress).unwrap();
    assert_eq!(st.pulled.files, 1);
    assert_eq!(std::fs::read(h.layout.mirror().join("mods/keep/config.json")).unwrap(), b"{}");
    assert!(h.srv.seen.lock().unwrap().missing.contains(&"MLSD /kiln".to_string()), "the missing optional root was listed");
}

fn required_game_path_error(tag: &str, dir: &str, missing: &str) {
    for no_mlsd in [false, true] {
        let h = Host::new(&format!("{tag}-{no_mlsd}"), Rules { missing_reply: Some("501 No such directory"), no_mlsd, ..Default::default() });
        std::fs::remove_file(h.game().join("enshrouded_server.exe")).unwrap();
        let spec = RentedSpec { dir: dir.into(), ..spec(h.srv.port) };
        let mut s = ops::open(&spec, &Secret::new("pw")).unwrap();
        put(&h.layout.mirror(), "mods/keep/config.json", b"old");
        let e = ops::status_at(&h.dirs, "ftp501", &spec, h.layout.clone(), &mut s, &mut NoProgress).unwrap_err();
        assert_eq!(e.code, ErrorCode::NotFound);
        assert!(e.message.contains(missing) && e.message.to_ascii_lowercase().contains("game folder"), "{}", e.message);
        assert_eq!(std::fs::read(h.layout.mirror().join("mods/keep/config.json")).unwrap(), b"old");
    }
}

#[test]
fn a_missing_game_folder_is_not_an_empty_server() {
    required_game_path_error("missing-game", "/wrong", "/wrong");
}

#[test]
fn a_folder_without_the_server_executable_is_not_an_empty_server() {
    required_game_path_error("missing-exe", "/", "enshrouded_server.exe");
}

/// What Kiln running inside a game process writes beside itself (native/core/src/boot.cpp), `side` as given.
fn boot_json(side: &str, exe: &str) -> Vec<u8> {
    format!(r#"{{"format":1,"kiln":"0.2.0-dev.32.22","pid":4242,"written":"2026-12-06T13:40:00Z","side":"{side}",
"exe":{{"name":"{exe}","sha256":"00","verified":true}},"hooks":true,"profile":{{"mode":"legacy"}}}}"#).into_bytes()
}

/// A G-Portal login (Mech, 12-06): the game folder lists Config, Kiln, Logs, mods, Savegame, shroudforge and
/// _CommonRedist, but neither enshrouded_server.exe nor enshrouded_server.json.
fn gportal_like(tag: &str, no_mlsd: bool) -> Host {
    let h = Host::new(tag, Rules { missing_reply: Some("501 No such directory"), no_mlsd, case_insensitive_paths: true, ..Default::default() });
    for f in ["enshrouded_server.exe", "enshrouded_server.json"] {
        std::fs::remove_file(h.game().join(f)).unwrap();
    }
    for f in ["Config/enshrouded_server.json", "Logs/enshrouded_server.log", "Savegame/3ad85aea", "shroudforge/state.json", "_CommonRedist/x.txt"] {
        put(&h.game(), f, b"{}");
    }
    put(&h.game(), "kiln/mods/auto-loot/kiln.mod.json", br#"{ "id": "auto-loot", "version": "1.0.0", "apiVersion": "0.2", "entryAssembly": "A.dll" }"#);
    put(&h.game(), "kiln/mods/auto-loot/A.dll", b"auto loot");
    h
}

#[test]
fn a_hidden_server_executable_is_proven_by_kilns_own_server_start_in_that_folder() {
    for no_mlsd in [false, true] {
        for (tag, exe) in [("named", Some("enshrouded_server.exe")), ("upper", Some("ENSHROUDED_SERVER.EXE")), ("legacy", None)] {
            let h = gportal_like(&format!("gportal-{no_mlsd}-{tag}"), no_mlsd);
            let mut boot: serde_json::Value = serde_json::from_slice(&boot_json("server", exe.unwrap_or("enshrouded_server.exe"))).unwrap();
            if exe.is_none() { boot.as_object_mut().unwrap().remove("exe"); }
            put(&h.game(), "kiln/state/boot.json", &serde_json::to_vec(&boot).unwrap());
            if tag == "upper" { std::fs::rename(h.game().join("kiln"), h.game().join("Kiln")).unwrap(); }
            let st = ops::status_at(&h.dirs, "gp", &spec(h.srv.port), h.layout.clone(), &mut session(h.srv.port), &mut NoProgress).unwrap();
            assert!(st.mods.iter().any(|m| m.folder == "auto-loot"), "{:?}", st.mods);
            assert!(st.last_boot.as_deref().is_some_and(|b| b.contains("0.2.0-dev.32.22")), "{:?}", st.last_boot);
        }
    }
}

#[test]
fn a_visible_server_executable_does_not_probe_boot_json_before_recovery() {
    for no_mlsd in [false, true] {
        let h = Host::new(&format!("visible-exe-{no_mlsd}"), Rules { no_mlsd, boot_refusal: Some((if no_mlsd { "SIZE" } else { "MLST" }, "550 Permission denied")), ..Default::default() });
        put(&h.game(), "mods/keep/config.json", b"remote");
        put(&h.layout.root, "journal.json", br#"{"format":1,"plan":"interrupted","phase":"swap","staged":[],"done":[{"step":"deleted","path":"mods/keep/.disabled"}],"parked":[]}"#);
        ops::status_at(&h.dirs, "gp", &spec(h.srv.port), h.layout.clone(), &mut session(h.srv.port), &mut NoProgress).unwrap();
        assert!(h.game().join("mods/keep/.disabled").is_file(), "the visible exe permitted recovery");
        let seen = h.srv.seen.lock().unwrap();
        assert!(seen.commands.iter().any(|c| c == "STOR /mods/keep/.disabled"), "{:?}", seen.commands);
        assert!(!seen.commands.iter().any(|c| c.ends_with("/boot.json") || c == "RETR /enshrouded_server.exe"), "no proof probe or exe download: {:?}", seen.commands);
    }
}

#[test]
fn a_small_file_can_reach_exactly_its_download_limit() {
    for no_mlsd in [false, true] {
        let h = Host::new(&format!("boot-at-limit-{no_mlsd}"), Rules { no_mlsd, ..Default::default() });
        let mut boot = boot_json("server", "enshrouded_server.exe");
        boot.resize(1 << 20, b' ');
        put(&h.game(), "kiln/state/boot.json", &boot);
        assert_eq!(session(h.srv.port).read(&RPath::new("kiln/state/boot.json").unwrap(), 1 << 20).unwrap(), Some(boot));
    }
}

/// Rejection must precede recovery (which would write .disabled), plan discard and any mirror pull.
fn assert_no_server_proof(h: &Host) {
    put(&h.game(), "mods/keep/config.json", b"remote");
    put(&h.layout.mirror(), "mods/keep/config.json", b"old");
    put(&h.layout.plan(), "base/mods/keep/config.json", b"base");
    let journal = br#"{"format":1,"plan":"interrupted","phase":"swap","staged":[],"done":[{"step":"deleted","path":"mods/keep/.disabled"}],"parked":[]}"#;
    std::fs::write(h.layout.journal(), journal).unwrap();
    let e = ops::status_at(&h.dirs, "gp", &spec(h.srv.port), h.layout.clone(), &mut session(h.srv.port), &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::NotFound, "{}", e.message);
    assert!(e.message.contains("enshrouded_server.exe") && e.message.contains("kiln/state/boot.json"), "{}", e.message);
    assert_eq!(std::fs::read(h.layout.mirror().join("mods/keep/config.json")).unwrap(), b"old", "the mirror is untouched");
    assert_eq!(std::fs::read(h.layout.plan().join("base/mods/keep/config.json")).unwrap(), b"base", "the plan is untouched");
    assert_eq!(std::fs::read(h.layout.journal()).unwrap(), journal, "recovery has not run");
    assert!(!h.game().join("mods/keep/.disabled").exists(), "recovery must not write to an unproven folder");
    let seen = h.srv.seen.lock().unwrap();
    assert!(seen.commands.iter().all(|c| !["STOR ", "APPE ", "MKD ", "RNFR ", "RNTO ", "DELE ", "RMD "].iter().any(|op| c.starts_with(op))), "{:?}", seen.commands);
    assert!(!seen.commands.iter().any(|c| c.starts_with("RETR ") && !c.ends_with("/boot.json")), "no mirror files were pulled: {:?}", seen.commands);
}

#[test]
fn a_folder_with_neither_the_executable_nor_kilns_server_start_is_still_refused() {
    // a Kiln receipt or a client's start is no proof: the receipt's writer did not check the folder, a client is not a server
    let cases = [
        ("none", None),
        ("receipt", None),
        ("directory", None),
        ("client", Some(boot_json("client", "enshrouded.exe"))),
        ("wrong-exe", Some(boot_json("server", "enshrouded.exe"))),
        ("wrong-side", Some(boot_json("both", "enshrouded_server.exe"))),
        ("broken", Some(b"{ not json".to_vec())),
        ("empty", Some(Vec::new())),
        ("oversized", Some(vec![b' '; (1 << 20) + 1])),
        ("deep", Some(format!(r#"{{"side":"server","exe":{{"name":{}0{}}}}}"#, "[".repeat(512), "]".repeat(512)).into_bytes())),
    ];
    for no_mlsd in [false, true] {
        for (tag, boot) in &cases {
            let h = gportal_like(&format!("wrong-{tag}-{no_mlsd}"), no_mlsd);
            if *tag == "receipt" {
                put(&h.game(), "kiln/.install.json", b"{\"format\":1}");
            }
            if let Some(b) = boot {
                put(&h.game(), "kiln/state/boot.json", b);
            }
            if *tag == "directory" { std::fs::create_dir_all(h.game().join("kiln/state/boot.json")).unwrap(); }
            assert_no_server_proof(&h);
        }
    }
}

#[test]
fn an_unreadable_boot_record_is_no_proof_not_a_different_error() {
    for no_mlsd in [false, true] {
        for (i, reply) in ["550 Permission denied", "501 Syntax error", "530 Login incorrect"].into_iter().enumerate() {
            for op in [if no_mlsd { "SIZE" } else { "MLST" }, "RETR"] {
                let h = Host::new(&format!("boot-read-error-{no_mlsd}-{i}-{op}"), Rules { no_mlsd, boot_refusal: Some((op, reply)), ..Default::default() });
                std::fs::remove_file(h.game().join("enshrouded_server.exe")).unwrap();
                put(&h.game(), "kiln/state/boot.json", &boot_json("server", "enshrouded_server.exe"));
                assert_no_server_proof(&h);
            }
        }
    }
}

#[test]
fn a_boot_record_that_outgrows_its_stat_is_no_proof() {
    for no_mlsd in [false, true] {
        let h = Host::new(&format!("boot-outgrows-stat-{no_mlsd}"), Rules { no_mlsd, boot_size: Some(32), ..Default::default() });
        std::fs::remove_file(h.game().join("enshrouded_server.exe")).unwrap();
        let mut boot = boot_json("server", "enshrouded_server.exe");
        boot.resize((1 << 20) + 1, b' '); // valid JSON, too large despite the smaller MLST/SIZE
        put(&h.game(), "kiln/state/boot.json", &boot);
        assert_no_server_proof(&h);
    }
}

#[cfg(unix)]
#[test]
fn neither_a_linked_boot_record_nor_linked_parents_prove_the_game_folder() {
    for no_mlsd in [false, true] {
        for part in ["boot.json", "state", "kiln"] {
            let h = gportal_like(&format!("boot-link-{no_mlsd}-{part}"), no_mlsd);
            put(&h.game(), "kiln/state/boot.json", &boot_json("server", "enshrouded_server.exe"));
            let link = h.game().join(match part { "kiln" => "kiln", "state" => "kiln/state", _ => "kiln/state/boot.json" });
            let target = h.t.0.join("elsewhere");
            std::fs::rename(&link, &target).unwrap();
            std::os::unix::fs::symlink(&target, &link).unwrap();
            if part == "kiln" { std::fs::rename(&link, h.game().join("Kiln")).unwrap(); }
            assert_no_server_proof(&h);
        }
    }
}

#[test]
fn missing_path_replies_agree_for_listing_stat_and_downloads() {
    for (i, reply) in ["550 not found", "501 No such directory.", "450 File doesn't exist", "553 Cannot find the file"].iter().enumerate() {
        for no_mlsd in [false, true] {
            let h = Host::new(&format!("missing-{i}-{no_mlsd}"), Rules { missing_reply: Some(reply), no_mlsd, ..Default::default() });
            let mut f = Ftp::connect(&spec(h.srv.port), &Secret::new("pw")).unwrap();
            let p = RPath::new("absent").unwrap();
            assert!(f.list(&p).unwrap().is_none(), "{reply}, LIST only: {no_mlsd}");
            assert!(f.stat(&p).unwrap().is_none(), "{reply}, LIST only: {no_mlsd}");
            assert_eq!(f.get(&p, 0, &mut Vec::new()).unwrap_err().code, ErrorCode::NotFound, "{reply}");
            let seen = h.srv.seen.lock().unwrap();
            let cmds: &[&str] = if no_mlsd { &["CWD /absent", "SIZE /absent", "RETR /absent"] } else { &["MLSD /absent", "MLST /absent", "RETR /absent"] };
            assert!(cmds.iter().all(|c| seen.missing.iter().any(|s| s == c)), "{:?}", seen.missing);
        }
    }
}

#[test]
fn non_missing_path_errors_are_not_hidden() {
    for (i, (reply, code)) in [
        ("501 Syntax error", ErrorCode::Io),
        ("550 Permission denied", ErrorCode::Permission),
        ("530 Login incorrect", ErrorCode::AuthFailed),
    ].iter().enumerate() {
        for no_mlsd in [false, true] {
            let h = Host::new(&format!("path-error-{i}-{no_mlsd}"), Rules { missing_reply: Some(reply), no_mlsd, ..Default::default() });
            let mut f = Ftp::connect(&spec(h.srv.port), &Secret::new("pw")).unwrap();
            let p = RPath::new("absent").unwrap();
            assert_eq!(f.list(&p).unwrap_err().code, *code, "{reply}, LIST only: {no_mlsd}");
            assert_eq!(f.stat(&p).unwrap_err().code, *code, "{reply}, LIST only: {no_mlsd}");
            assert_eq!(f.get(&p, 0, &mut Vec::new()).unwrap_err().code, *code, "{reply}");
        }
    }
}

#[test]
fn rejected_data_reads_leave_the_next_transfer_usable() {
    for late in [false, true] {
        for no_mlsd in [false, true] {
            let h = Host::new(&format!("rejected-{late}-{no_mlsd}"), Rules { reject_read: Some(late), no_mlsd, ..Default::default() });
            std::fs::create_dir(h.game().join("gone")).unwrap(); // CWD works but LIST fails
            let mut f = Ftp::connect(&spec(h.srv.port), &Secret::new("pw")).unwrap();
            let p = RPath::new("gone").unwrap();
            assert!(f.list(&p).unwrap().is_none(), "late={late}, LIST only={no_mlsd}");
            assert_eq!(f.get(&p, 0, &mut Vec::new()).unwrap_err().code, ErrorCode::NotFound);
            let mut buf = Vec::new();
            f.get(&RPath::new("enshrouded_server.json").unwrap(), 0, &mut buf).unwrap();
            assert_eq!(buf, b"{}");
        }
    }
}

#[test]
fn a_refused_passive_command_is_not_a_missing_directory() {
    let h = Host::new("pasv", Rules { refuse_passive: true, ..Default::default() });
    let mut f = Ftp::connect(&spec(h.srv.port), &Secret::new("pw")).unwrap();
    let e = f.list(&RPath::root()).unwrap_err();
    assert_ne!(e.code, ErrorCode::NotFound);
    assert!(e.message.contains("PASV"));
}

#[test]
fn stat_checks_an_advertised_mdtm_reply_after_size() {
    for (i, (reply, want)) in [("501 No such file", None), ("550 Access is denied", Some(ErrorCode::Permission)),
        ("501 Syntax error", Some(ErrorCode::Io)), ("426 Connection closed", Some(ErrorCode::Network))].iter().enumerate() {
        let h = Host::new(&format!("mdtm-{i}"), Rules { mdtm_reply: Some(reply), ..Default::default() });
        let mut f = Ftp::connect(&spec(h.srv.port), &Secret::new("pw")).unwrap();
        let r = f.stat(&RPath::new("enshrouded_server.json").unwrap());
        match want {
            Some(code) => assert_eq!(r.unwrap_err().code, *code),
            None => assert!(r.unwrap().is_none(), "{reply} after SIZE must not return a stale entry"),
        }
    }
}

#[test]
fn a_host_that_refuses_a_temporary_name_gets_the_file_and_the_rest_under_their_own_names_and_later_installs_too() {
    // the filter refuses the staged copy of Enshwick's version file only (STOR kiln/.kiln-up-<r>/kiln/plugins/...)
    let h = Host::new("tempname", Rules { refuse_stor: Some(|p| p.contains("/.kiln-up-") && p.ends_with("-version.txt")), ..Default::default() });
    let v1 = bundle(&h.dirs, &h.t.0, "a", 4);
    let st = h.install(&v1).unwrap_or_else(|e| panic!("{e:?}"));
    assert_eq!(st.kiln.map(|k| k.version), Some(v1));
    assert_eq!(std::fs::read(h.game().join(EW)).unwrap(), b"v1.0.0-alpha.14\na\n");
    assert!(h.game().join("kiln/sigdb/server.json").is_file() && h.game().join("dinput8.dll").is_file() && h.game().join("kiln/.install.json").is_file());
    no_temp_names(&h);
    let seen = h.srv.seen.lock().unwrap();
    assert_eq!(seen.refused.len(), 1, "{:?}", seen.refused);
    assert!(seen.stor.contains(&format!("/{EW}")) && seen.stor.contains(&"/kiln/sigdb/server.json".to_string()), "{:?}", seen.stor);
    drop(seen);
    let q = Quirks::load(&h.layout);
    assert!(q.direct_upload);
    assert_eq!(q.refused.as_deref(), Some(EW));
    // the update goes direct from the start: no temporary name is offered to the host again
    let v2 = bundle(&h.dirs, &h.t.0, "b", 4);
    h.srv.seen.lock().unwrap().stor.clear();
    h.install(&v2).unwrap_or_else(|e| panic!("{e:?}"));
    let seen = h.srv.seen.lock().unwrap();
    assert!(seen.stor.iter().all(|p| !p.contains(".kiln-up-")), "{:?}", seen.stor);
    assert_eq!(seen.refused.len(), 1);
    drop(seen);
    assert_eq!(std::fs::read(h.game().join("kiln/kiln-core.dll")).unwrap(), b"core b");
    assert_eq!(std::fs::read(h.game().join(EW)).unwrap(), b"v1.0.0-alpha.14\nb\n");
    no_temp_names(&h);
}

#[test]
fn a_name_the_host_refuses_everywhere_is_named_in_plain_words_and_the_server_is_left_as_it_was() {
    let h = Host::new("refused", Rules { refuse_stor: Some(|p| p.ends_with("-version.txt")), ..Default::default() });
    let v1 = bundle(&h.dirs, &h.t.0, "a", 2);
    let before = h.files();
    let e = h.install(&v1).unwrap_err();
    assert_eq!(e.code, ErrorCode::Permission);
    assert_eq!(e.message, format!("The server refused {EW} (STOR: the server answered 550 permission denied). Upload the server pack by hand (its \
        KILN-SERVER-README.txt says how), or ask your host why it refuses this file. Nothing on the server changed: every step was put back."));
    assert_eq!(h.files(), before, "every file that went up was taken back");
}

#[test]
fn a_host_that_refuses_data_connections_gets_every_file_with_a_gap_that_the_next_session_starts_from() {
    // the transfer of the staged receipt (the last upload) is refused twice: its data connection dropped, 425 answered
    // (G-Portal let its data connections time out on its one passive port: see the next test). Counted, not timed.
    let h = Host::new("limit", Rules { drop_stor: Some((|p: &str| p.contains("/.kiln-up-") && p.ends_with("/kiln/.install.json"), 2)), ..Default::default() });
    let v1 = bundle(&h.dirs, &h.t.0, "a", 4);
    h.install(&v1).unwrap_or_else(|e| panic!("{e:?}"));
    assert_eq!(h.srv.seen.lock().unwrap().dropped, 2);
    for i in 0..4 {
        assert!(h.game().join(format!("kiln/dotnet/shared/Microsoft.NETCore.App/10.0.14/System.Part{i:02}.dll")).is_file(), "{i}");
    }
    assert!(h.game().join("kiln/.install.json").is_file());
    no_temp_names(&h);
    let q = Quirks::load(&h.layout);
    assert_eq!(q.pace_ms, 1000, "500 ms after the first refusal, doubled at the second: {q:?}");
    assert!(!q.direct_upload);
    // the next session starts at half that gap
    let mut s = session(h.srv.port);
    q.apply(&mut s);
    assert_eq!(s.pace(), Duration::from_millis(500));
}

#[test]
fn a_passive_port_that_stops_answering_widens_the_gap_and_the_transfer_goes_through_after_more_than_the_ordinary_tries() {
    let h = Host::new("dial", Rules::default());
    put(&h.game(), "kiln/keep.txt", b"x");
    let local = h.t.0.join("a.bin");
    std::fs::write(&local, b"0123456789").unwrap();
    let mut s = session(h.srv.port);
    s.upload(&local, &RPath::new("kiln/a.bin").unwrap()).unwrap();
    assert!(s.data_worked(), "the passive port answered");
    // then it stops answering for three data connections in a row (the client's connect fails: G-Portal's
    // "connecting to <ip>:58000: connection timed out"), one more than the ordinary tries
    h.srv.faults.lock().unwrap().dead = 3;
    let t0 = Instant::now();
    s.upload(&local, &RPath::new("kiln/b.bin").unwrap()).unwrap_or_else(|e| panic!("{e:?}"));
    assert_eq!(std::fs::read(h.game().join("kiln/b.bin")).unwrap(), b"0123456789");
    assert_eq!(h.srv.seen.lock().unwrap().dead, 3);
    assert_eq!(s.pace(), Duration::from_secs(2), "500 ms after the first failed connection, then 1 s, then 2 s");
    // the client kept those gaps (a lower bound: a sleep is never shorter)
    assert!(t0.elapsed() >= Duration::from_millis(500 + 1000 + 2000), "{:?}", t0.elapsed());
}

#[test]
fn a_host_whose_passive_port_never_answers_fails_after_the_ordinary_tries_and_teaches_no_gap() {
    let h = Host::new("blocked", Rules::default());
    let v1 = bundle(&h.dirs, &h.t.0, "a", 2);
    let p = kiln::plan_at(&h.dirs, "gp", h.layout.clone(), &mut session(h.srv.port), &v1, &mut NoProgress).unwrap();
    // from the write's first data connection on, no passive connection opens (blocked ports: a setup problem, not a
    // host that worked and then limited them)
    h.srv.faults.lock().unwrap().dead_all = true;
    h.srv.seen.lock().unwrap().epsv = 0;
    let before = h.files();
    let e = kiln::apply_at(&h.dirs, "gp", &spec(h.srv.port), h.layout.clone(), &mut session(h.srv.port), &p.id, &mut NoProgress).unwrap_err();
    assert_eq!(e.code, ErrorCode::Network, "{e:?}");
    assert_eq!(h.srv.seen.lock().unwrap().epsv, ATTEMPTS, "the ordinary tries, not the patient ones");
    assert_eq!(h.files(), before);
    // and no gap is kept: the next session is neither paced nor patient from the start
    assert_eq!(Quirks::load(&h.layout).pace_ms, 0);
}
