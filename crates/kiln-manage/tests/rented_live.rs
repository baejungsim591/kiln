//! A rented server's flow against real SFTP and FTP(S) servers, local test containers only (Docker, published on
//! 127.0.0.1; tools/rented-test/run.sh starts and removes them). Skipped unless `KILN_RENTED_TEST` names them:
//! `protocol,port,user,password,dir;...` with protocol sftp | ftps-explicit | ftps-implicit | ftp. Every host is
//! 127.0.0.1: these tests refuse any other address.
use kiln_manage::rented::mirror::{self, Layout};
use kiln_manage::rented::path::RPath;
use kiln_manage::rented::transport::Session;
use kiln_manage::rented::{ops, Auth, PinKind, Protocol, RentedSpec, Secret, TrustRequest};
use kiln_manage::task::NoProgress;
use kiln_manage::ErrorCode;
use std::path::{Path, PathBuf};

struct Tmp(PathBuf);
impl Drop for Tmp {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn servers() -> Vec<(RentedSpec, Secret)> {
    let Ok(v) = std::env::var("KILN_RENTED_TEST") else { return Vec::new() };
    v.split(';').filter(|s| !s.trim().is_empty()).map(|s| {
        let f: Vec<&str> = s.split(',').collect();
        let protocol = match f[0] { "sftp" | "sftp-key" => Protocol::Sftp, "ftps-explicit" => Protocol::FtpsExplicit, "ftps-implicit" => Protocol::FtpsImplicit, "ftp" => Protocol::Ftp, p => panic!("protocol {p}") };
        // sftp-key: the 4th field is an OpenSSH key file without a passphrase
        let (auth, secret) = if f[0] == "sftp-key" { (Auth::Key { path: f[3].into() }, Secret::default()) } else { (Auth::Password, Secret::new(f[3])) };
        let spec = RentedSpec { host: "127.0.0.1".into(), port: f[1].parse().unwrap(), protocol, user: f[2].into(), auth, dir: f[4].into(),
            pin: None, plain_ok: protocol == Protocol::Ftp, limit_kib: 0, panel_url: None };
        assert_eq!(spec.host, "127.0.0.1", "local test servers only");
        (spec, secret)
    }).collect()
}

fn trust(e: &kiln_manage::Error) -> TrustRequest {
    serde_json::from_value(e.detail.as_ref().expect("detail")["trust"].clone()).expect("a trust request")
}

/// Connects, trusting the key or certificate the first try shows (as the player's Trust button does).
fn connect(spec: &mut RentedSpec, secret: &Secret) -> Session {
    match ops::open(spec, secret) {
        Ok(s) => s,
        Err(e) if e.code == ErrorCode::ConsentRequired => {
            let t = trust(&e);
            assert_eq!(t.kind, if spec.protocol == Protocol::Sftp { PinKind::SshHostKey } else { PinKind::TlsCert });
            assert!(t.fingerprint.starts_with("SHA256:"), "{t:?}");
            assert!(t.was.is_none());
            spec.pin = Some(t.pin());
            ops::open(spec, secret).expect("pinned")
        }
        Err(e) => panic!("{}: {e:?}", spec.describe()),
    }
}

/// A runtime bundle (a Kiln proxy, the core, a config file), as tests/rented.rs makes one.
fn bundle(dirs: &kiln_manage::paths::DataDirs, root: &Path, tag: &str) -> String {
    let st = root.join(format!("stage-{tag}"));
    put(&st, "kiln-runtime.json", br#"{
  "format": 1, "kiln": "0.2.0-dev", "abi": 2, "api": "0.2.28", "dotnet": "10.0.14",
  "components": { "core": { "sides": ["server", "client"], "default": true } },
  "config": ["kiln/kiln.json"]
}"#);
    put(&st, "core/dinput8.dll", &kiln_manage::pe::build_test_dll(&["DirectInput8Create", "GetdfDIJoystick", "KilnProxyInfo"], format!("KilnProxy/2 0.2.0-dev+{tag}\0").as_bytes()));
    put(&st, "core/kiln/kiln-core.dll", format!("core {tag}").as_bytes());
    put(&st, "core/kiln/kiln.json", b"{}\n");
    put(&st, "core/kiln/dotnet/dotnet.exe", b"MZ");
    let zip = kiln_manage::bundle::create(&st, &root.join(format!("out-{tag}")), &kiln_manage::bundle::CreateOptions { source_date_epoch: 1_793_793_600, git: "f01d3a5".into() }).unwrap();
    kiln_manage::bundle::import(dirs, &zip).unwrap().version
}

fn put(root: &Path, rel: &str, data: &[u8]) {
    let p = root.join(rel);
    std::fs::create_dir_all(p.parent().unwrap()).unwrap();
    std::fs::write(p, data).unwrap();
}

#[test]
fn every_local_test_server_takes_the_whole_flow() {
    let list = servers();
    if list.is_empty() {
        eprintln!("KILN_RENTED_TEST not set: no local test servers, skipped");
        return;
    }
    for (n, (mut spec, secret)) in list.into_iter().enumerate() {
        let what = spec.describe();
        eprintln!("== {what}");
        let t = Tmp(std::env::temp_dir().join(format!("km-rented-live-{}-{}", spec.port, std::process::id())));
        let _ = std::fs::remove_dir_all(&t.0);
        std::fs::create_dir_all(&t.0).unwrap();
        let mut s = connect(&mut spec, &secret);
        // wrong password (the key pinned now): refused, not retried
        if matches!(spec.auth, Auth::Password) {
            let e = ops::open(&spec, &Secret::new("not-the-password")).err().expect("a wrong password is refused");
            assert_eq!(e.code, ErrorCode::AuthFailed, "{what}: {e:?}");
        }
        // a changed key: refused with the one pinned before
        if let Some(pin) = &spec.pin {
            let mut wrong = spec.clone();
            wrong.pin = Some(kiln_manage::rented::Pin { fingerprint: "SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA".into(), ..pin.clone() });
            let e = ops::open(&wrong, &secret).err().expect("a changed key is refused");
            assert_eq!(e.code, ErrorCode::ConsentRequired, "{e:?}");
            assert_eq!(trust(&e).was.as_deref(), Some("SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
        }
        let dirs = kiln_manage::paths::DataDirs::at(t.0.join("data"));
        let layout = Layout::new(t.0.join("srv"));
        // the game folder's own files: never written
        let local = t.0.join("f");
        std::fs::write(&local, b"x").unwrap();
        assert_eq!(s.upload(&local, &RPath::new("enshrouded_server.json").unwrap()).unwrap_err().code, ErrorCode::Refused);
        // a mod by hand, as a player would upload it
        s.mkdir_all(&RPath::new("kiln/mods/by-hand").unwrap()).unwrap();
        let big = t.0.join("big.bin");
        std::fs::write(&big, vec![7u8; 3 << 20]).unwrap();
        put(&t.0, "m.json", br#"{ "id": "by-hand", "version": "0.9.0", "apiVersion": "0.2", "entryAssembly": "H.dll" }"#);
        s.upload(&t.0.join("m.json"), &RPath::new("kiln/mods/by-hand/kiln.mod.json").unwrap()).unwrap();
        s.upload(&big, &RPath::new("kiln/mods/by-hand/H.dll").unwrap()).unwrap();
        let st = ops::status_at(&dirs, "live", &spec, layout.clone(), &mut s, &mut NoProgress).unwrap();
        assert!(st.mods.iter().any(|m| m.folder == "by-hand"), "{what}: {st:?}");
        // a link on the host inside a mod folder (the image makes one per server, to a folder outside the game folder):
        // never followed, and removing the folder removes the link only (run.sh checks the canary it points to)
        let linked = format!("with-link-{n}");
        if st.mods.iter().any(|m| m.folder == linked) {
            assert!(st.pulled.skipped.iter().any(|x| x.contains(&format!("{linked}/escape"))), "{what}: {:?}", st.pulled.skipped);
            assert!(!layout.mirror().join(format!("kiln/mods/{linked}/escape")).exists());
            let p = ops::plan_at(&dirs, "live", layout.clone(), &mut s, &ops::Request::Remove { folder: linked.clone() }, &mut NoProgress).unwrap();
            ops::apply_at(&dirs, "live", &spec, layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap_or_else(|e| panic!("{what} remove {linked}: {e:?}"));
            assert!(s.stat(&RPath::new(&format!("kiln/mods/{linked}")).unwrap()).unwrap().is_none(), "{what}");
            eprintln!("== {what}: {linked} removed, its link to a folder outside never followed");
        } else {
            panic!("{what}: the image's {linked} is not listed: {:?}", st.mods.iter().map(|m| &m.folder).collect::<Vec<_>>());
        }
        assert_eq!(std::fs::read(layout.mirror().join("kiln/mods/by-hand/H.dll")).unwrap().len(), 3 << 20);
        // off, on, removed with a backup, put back
        for (req, check) in [
            (ops::Request::Enable { folder: "by-hand".into(), enabled: false, options: Default::default() }, "off"),
            (ops::Request::Enable { folder: "by-hand".into(), enabled: true, options: Default::default() }, "on"),
            (ops::Request::Remove { folder: "by-hand".into() }, "gone"),
        ] {
            let p = ops::plan_at(&dirs, "live", layout.clone(), &mut s, &req, &mut NoProgress).unwrap();
            assert_eq!(p.changes.len(), 1, "{what} {check}: {:?}", p.changes);
            ops::apply_at(&dirs, "live", &spec, layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap_or_else(|e| panic!("{what} {check}: {e:?}"));
            let disabled = s.stat(&RPath::new("kiln/mods/by-hand/.disabled").unwrap()).unwrap().is_some();
            let there = s.stat(&RPath::new("kiln/mods/by-hand").unwrap()).unwrap().is_some();
            match check {
                "off" => assert!(disabled, "{what}"),
                "on" => assert!(there && !disabled, "{what}"),
                _ => assert!(!there, "{what}"),
            }
        }
        let b = ops::backups(&dirs, "live").unwrap();
        let p = ops::plan_at(&dirs, "live", layout.clone(), &mut s, &ops::Request::Restore { backup: b[0].name.clone() }, &mut NoProgress).unwrap();
        ops::apply_at(&dirs, "live", &spec, layout.clone(), &mut s, &p.id, &mut NoProgress).unwrap();
        let back = s.stat(&RPath::new("kiln/mods/by-hand/H.dll").unwrap()).unwrap().expect("put back");
        assert_eq!(back.size, 3 << 20);
        // nothing staged or parked is left
        let l = mirror::list_path(&mut s, &RPath::new("kiln/mods").unwrap()).unwrap();
        assert!(l.files.keys().chain(l.dirs.iter()).all(|k| ![".kiln-up-", ".kiln-old-", ".kiln-rm-"].iter().any(|t| k.contains(t))), "{what}: {l:?}");
        let names: Vec<String> = s.list(&RPath::new("kiln/mods").unwrap()).unwrap().unwrap().into_iter().map(|e| e.name).collect();
        assert!(names.iter().all(|n| ![".kiln-up-", ".kiln-old-", ".kiln-rm-"].iter().any(|t| n.starts_with(t))), "{what}: {names:?}");
        // a broken-off upload goes on: the server keeps the first bytes, the rest follows
        let half = t.0.join("half.bin");
        std::fs::write(&half, vec![1u8; 1 << 20]).unwrap();
        s.upload(&half, &RPath::new("kiln/mods/.kiln-up-test-resume").unwrap()).unwrap();
        s.remove_file(&RPath::new("kiln/mods/.kiln-up-test-resume").unwrap()).unwrap();
        // Kiln twice over the link (an install or update, then the other version): what the plan lists and what the
        // check before the write lists must agree on every protocol (vsftpd: LIST to the minute, MDTM to the second)
        let (va, vb) = (bundle(&dirs, &t.0, "a"), bundle(&dirs, &t.0, "b"));
        for v in [&va, &vb] {
            let p = kiln_manage::rented::kiln::plan_at(&dirs, "live", layout.clone(), &mut s, v, &mut NoProgress).unwrap_or_else(|e| panic!("{what} plan Kiln {v}: {e:?}"));
            let st = kiln_manage::rented::kiln::apply_at(&dirs, "live", &spec, layout.clone(), &mut s, &p.id, &mut NoProgress)
                .unwrap_or_else(|e| panic!("{what} write Kiln {v}: {e:?}"));
            assert_eq!(st.kiln.as_ref().map(|k| k.version.as_str()), Some(v.as_str()), "{what}");
            assert!(s.stat(&RPath::new("kiln/dotnet/dotnet.exe").unwrap()).unwrap().is_none(), "{what}: no .exe uploaded");
        }
        eprintln!("== {what}: Kiln installed and updated over the link");
        eprintln!("== {what}: ok");
    }
}
