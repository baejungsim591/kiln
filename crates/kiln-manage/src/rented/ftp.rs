//! FTP and FTPS (explicit `AUTH TLS`, or implicit TLS) as a [`Transport`]: Kiln's own small client on std's sockets and
//! rustls, the TLS library the launcher already has. Passive mode always (EPSV, else PASV), binary transfers, and data
//! connections only to the address the control connection reached (a PASV reply's address is ignored: a host behind
//! NAT names its inner one, and a hostile reply could name any machine). The data connections resume the control
//! connection's TLS session, as FTPS servers ask. Listings: MLSD where the server has it (exact times, dot names),
//! else `LIST -a` or `LIST` in the Unix or DOS form.

use super::path::{self, RPath};
use super::transport::{net_error, Entry, Kind, Transport};
use super::{Protocol, RentedSpec, Secret};
use crate::{Error, ErrorCode, Result};
use std::io::{Read, Write};
use std::net::{IpAddr, SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::{Arc, Mutex};
use std::time::Duration;

const CONNECT: Duration = Duration::from_secs(15);
const IO: Duration = Duration::from_secs(30);

enum Stream {
    Plain(TcpStream),
    Tls(Box<rustls::StreamOwned<rustls::ClientConnection, TcpStream>>),
}

impl Stream {
    fn tcp(&self) -> &TcpStream {
        match self {
            Stream::Plain(s) => s,
            Stream::Tls(t) => &t.sock,
        }
    }
}

impl Read for Stream {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        match self {
            Stream::Plain(s) => s.read(buf),
            Stream::Tls(t) => match t.read(buf) {
                // a server that closes the data connection without TLS's close message (common): the end; sizes are
                // checked after every transfer
                Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => Ok(0),
                r => r,
            },
        }
    }
}

impl Write for Stream {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        match self {
            Stream::Plain(s) => s.write(buf),
            Stream::Tls(t) => t.write(buf),
        }
    }
    fn flush(&mut self) -> std::io::Result<()> {
        match self {
            Stream::Plain(s) => s.flush(),
            Stream::Tls(t) => t.flush(),
        }
    }
}

struct Ctrl {
    s: Stream,
    buf: Vec<u8>,
}

impl Ctrl {
    fn line(&mut self) -> std::io::Result<String> {
        loop {
            if let Some(i) = self.buf.iter().position(|b| *b == b'\n') {
                let line: Vec<u8> = self.buf.drain(..=i).collect();
                return Ok(String::from_utf8_lossy(&line).trim_end_matches(['\r', '\n']).to_string());
            }
            if self.buf.len() > 64 * 1024 {
                return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "an FTP reply line longer than 64 KiB"));
            }
            let mut chunk = [0u8; 4096];
            let n = self.s.read(&mut chunk)?;
            if n == 0 {
                return Err(std::io::Error::new(std::io::ErrorKind::UnexpectedEof, "the server closed the connection"));
            }
            self.buf.extend_from_slice(&chunk[..n]);
        }
    }

    /// One reply (several lines for `123-` ... `123 `): its code and text.
    fn reply(&mut self) -> std::io::Result<(u16, String)> {
        let first = self.line()?;
        let code = parse_code(&first).ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidData, format!("not an FTP reply: {first:?}")))?;
        let mut text = first.get(4..).unwrap_or("").to_string();
        if first.as_bytes().get(3) == Some(&b'-') {
            let end = format!("{code} ");
            let mut lines = 0;
            loop {
                let l = self.line()?;
                lines += 1;
                if l.starts_with(&end) || l == code.to_string() || lines > 10_000 {
                    text.push('\n');
                    text.push_str(l.get(4..).unwrap_or(""));
                    break;
                }
                text.push('\n');
                text.push_str(&l);
            }
        }
        Ok((code, text))
    }

    fn send(&mut self, cmd: &str) -> std::io::Result<()> {
        self.s.write_all(cmd.as_bytes())?;
        self.s.write_all(b"\r\n")?;
        self.s.flush()
    }
}

fn parse_code(line: &str) -> Option<u16> {
    let b = line.as_bytes();
    (b.len() >= 3 && b[..3].iter().all(u8::is_ascii_digit) && (b.len() == 3 || b[3] == b' ' || b[3] == b'-'))
        .then(|| line[..3].parse().ok())
        .flatten()
}

#[derive(Debug, Default, Clone)]
struct Feat {
    mlsd: bool,
    epsv: bool,
    utf8: bool,
    size: bool,
    mdtm: bool,
    rest: bool,
}

fn parse_feat(text: &str) -> Feat {
    let mut f = Feat::default();
    for l in text.lines() {
        let w = l.trim().split_whitespace().next().unwrap_or("").to_ascii_uppercase();
        match w.as_str() {
            "MLST" | "MLSD" => f.mlsd = true,
            "EPSV" => f.epsv = true,
            "UTF8" => f.utf8 = true,
            "SIZE" => f.size = true,
            "MDTM" => f.mdtm = true,
            "REST" => f.rest = l.to_ascii_uppercase().contains("STREAM"),
            _ => {}
        }
    }
    f
}

pub struct Ftp {
    spec: RentedSpec,
    secret: Secret,
    ctrl: Option<Ctrl>,
    peer: Option<IpAddr>,
    base: String,
    feat: Feat,
    tls: Option<Arc<rustls::ClientConfig>>,
    seen: super::tls::Seen,
    epsv: bool,
    list_a: Option<bool>,
    /// The gap kept between data connections (zero until the host let one fail), and when the last one opened.
    pace: Duration,
    last_data: Option<std::time::Instant>,
    /// A data connection went through (opened, its command accepted) since the client connected, across reconnects.
    data_ok: bool,
}

/// A refused write (STOR, APPE, MKD, RNTO answered 550 or 553) is Permission whatever the reply's text says: hosts
/// word it "Permission denied", "Forbidden filename", "Prohibited file name" or "Could not create file", and the
/// callers fall back on it (a refused temporary name goes up under its own) or name the file to the player.
fn write_refused(e: Error) -> Error {
    if e.code == ErrorCode::NotFound { Error { code: ErrorCode::Permission, ..e } } else { e }
}

/// 550 is often just "Unavailable" (or localized). For ambiguous 450/501/553 replies,
/// require a missing path, not an unsupported command, a busy file or a refused transfer.
fn path_reply_code(code: u16, text: &str, otherwise: ErrorCode) -> ErrorCode {
    let lower = text.to_ascii_lowercase();
    let has = |phrases: &[&str]| phrases.iter().any(|p| lower.contains(p));
    if has(&["denied", "forbidden", "not permitted", "not allowed", "not authorized", "not authorised", "insufficient privilege", "no access", "permission"]) {
        return if code == 550 { ErrorCode::Permission } else { otherwise };
    }
    // A missing command/option or certificate is not a missing file, even on a path command.
    let missing_subject = ["command", "parameter", "argument", "option", "certificate"].iter().any(|subject| {
        lower.match_indices(subject).any(|(i, word)| {
            let rest = &lower[i + word.len()..];
            lower[..i].ends_with("no such ") || [" not found", " was not found", " doesn't exist", " does not exist"].iter().any(|s| rest.starts_with(s))
        })
    });
    if missing_subject || has(&["unknown command", "invalid parameter", "invalid argument"])
        || lower.split_ascii_whitespace().any(|w| matches!(w.trim_matches([':', '.', ',']), "syntax" | "tls" | "ssl" | "ssl/tls")) {
        return otherwise;
    }
    if code == 550 || has(&["no such file", "no such directory", "no such folder", "no such path", "not found", "does not exist", "doesn't exist", "cannot find"]) {
        ErrorCode::NotFound
    } else {
        otherwise
    }
}

/// An FTP reply as an error, with the code the session's retries understand.
fn reply_error(what: &str, code: u16, text: &str) -> Error {
    let cmd = what.split_whitespace().next().unwrap_or("");
    let mut e = match code {
        421 | 425 | 426 => ErrorCode::Network,
        450 | 451 => ErrorCode::Busy,
        530 | 532 => ErrorCode::AuthFailed,
        553 => ErrorCode::Permission,
        _ => ErrorCode::Io,
    };
    if matches!(code, 450 | 501 | 550 | 553) && matches!(cmd, "MLSD" | "LIST" | "NLST" | "CWD" | "SIZE" | "MDTM" | "RETR" | "MLST") {
        e = path_reply_code(code, text, e);
    } else if code == 550 && matches!(cmd, "RNFR" | "RNTO" | "DELE" | "RMD" | "MKD" | "STOR" | "APPE") {
        let lower = text.to_ascii_lowercase();
        e = if lower.contains("permission") || lower.contains("denied") { ErrorCode::Permission } else { ErrorCode::NotFound };
    }
    let text = text.lines().next().unwrap_or("").trim();
    Error::new(e, format!("{what}: the server answered {code} {text}"))
}

impl Ftp {
    pub fn connect(spec: &RentedSpec, secret: &Secret) -> Result<Ftp> {
        if !spec.protocol.is_ftp() {
            return Err(Error::invalid("not an FTP connection"));
        }
        if secret.expose().contains(['\r', '\n']) || spec.user.contains(['\r', '\n']) {
            return Err(Error::invalid("a line break can't be part of an FTP login"));
        }
        let seen: super::tls::Seen = Arc::new(Mutex::new(None));
        let tls = match spec.protocol {
            Protocol::Ftp => None,
            _ => Some(super::tls::config(spec.pin_for(super::PinKind::TlsCert).map(|p| p.fingerprint.clone()), seen.clone())?),
        };
        let mut f = Ftp { spec: spec.clone(), secret: secret.clone(), ctrl: None, peer: None, base: "/".into(), feat: Feat::default(), tls, seen, epsv: true, list_a: None,
            pace: Duration::ZERO, last_data: None, data_ok: false };
        f.open()?;
        Ok(f)
    }

    fn ctrl(&mut self) -> Result<&mut Ctrl> {
        self.ctrl.as_mut().ok_or_else(|| Error::new(ErrorCode::Network, "not connected"))
    }

    fn cmd(&mut self, cmd: &str) -> Result<(u16, String)> {
        let what = cmd.split_whitespace().next().unwrap_or("").to_string();
        let c = self.ctrl()?;
        c.send(cmd).map_err(|e| net_error(&format!("FTP {what}"), e))?;
        c.reply().map_err(|e| net_error(&format!("FTP {what}"), e))
    }

    fn expect(&mut self, cmd: &str, ok: &[u16]) -> Result<String> {
        let (code, text) = self.cmd(cmd)?;
        if ok.contains(&code) {
            Ok(text)
        } else {
            let what = if cmd.starts_with("PASS") { "the password".to_string() } else { cmd.to_string() };
            Err(reply_error(&what, code, &text))
        }
    }

    fn server_name(&self) -> Result<rustls::pki_types::ServerName<'static>> {
        rustls::pki_types::ServerName::try_from(self.spec.host.clone()).map_err(|_| Error::invalid(format!("{} is not a host name for TLS", self.spec.host)))
    }

    fn handshake(&self, mut sock: TcpStream) -> Result<Box<rustls::StreamOwned<rustls::ClientConnection, TcpStream>>> {
        let cfg = self.tls.clone().ok_or_else(|| Error::new(ErrorCode::Internal, "no TLS config"))?;
        let mut conn = rustls::ClientConnection::new(cfg, self.server_name()?).map_err(|e| Error::new(ErrorCode::Network, format!("TLS: {e}")))?;
        while conn.is_handshaking() {
            if let Err(e) = conn.complete_io(&mut sock) {
                if let Some(t) = self.seen.lock().unwrap().take() {
                    return Err(t.into_error());
                }
                return Err(net_error("TLS handshake", e));
            }
        }
        Ok(Box::new(rustls::StreamOwned::new(conn, sock)))
    }

    fn dial(addr: SocketAddr) -> Result<TcpStream> {
        let s = TcpStream::connect_timeout(&addr, CONNECT).map_err(|e| net_error(&format!("connecting to {addr}"), e))?;
        s.set_read_timeout(Some(IO)).ok();
        s.set_write_timeout(Some(IO)).ok();
        s.set_nodelay(true).ok();
        Ok(s)
    }

    fn open(&mut self) -> Result<()> {
        self.ctrl = None;
        let addr = (self.spec.host.as_str(), self.spec.port)
            .to_socket_addrs()
            .map_err(|e| Error::new(ErrorCode::Network, format!("{}: {e}", self.spec.host)))?
            .next()
            .ok_or_else(|| Error::new(ErrorCode::Network, format!("{} has no address", self.spec.host)))?;
        let sock = Self::dial(addr)?;
        self.peer = Some(sock.peer_addr().map_err(|e| net_error("connecting", e))?.ip());
        let s = if self.spec.protocol == Protocol::FtpsImplicit { Stream::Tls(self.handshake(sock)?) } else { Stream::Plain(sock) };
        self.ctrl = Some(Ctrl { s, buf: Vec::new() });
        let (code, text) = self.ctrl()?.reply().map_err(|e| net_error("FTP greeting", e))?;
        if code != 220 {
            return Err(reply_error("the greeting", code, &text));
        }
        if self.spec.protocol == Protocol::FtpsExplicit {
            let (code, text) = self.cmd("AUTH TLS")?;
            if code != 234 {
                return Err(Error::new(ErrorCode::Refused, format!("The server does not offer TLS on this port (AUTH TLS: {code} {}). Try FTPS implicit, or SFTP.", text.trim())));
            }
            let c = self.ctrl.take().expect("connected");
            if !c.buf.is_empty() {
                return Err(Error::new(ErrorCode::Refused, "the server sent data before TLS started"));
            }
            let Stream::Plain(sock) = c.s else { unreachable!() };
            self.ctrl = Some(Ctrl { s: Stream::Tls(self.handshake(sock)?), buf: Vec::new() });
        }
        // the login: answered once, never tried again by the session (a host may lock the account after failed tries)
        let login_error = |what: &str, code: u16, text: &str| match code {
            530 | 532 => Error::new(ErrorCode::AuthFailed, format!("The server refused the login ({code} {}).", text.lines().next().unwrap_or("").trim()))
                .with_detail(serde_json::json!({ "needSecret": true })),
            _ => Error::new(ErrorCode::Refused, format!("{what}: the server answered {code} {}", text.lines().next().unwrap_or("").trim())),
        };
        let user = format!("USER {}", self.spec.user);
        let (code, text) = self.cmd(&user)?;
        match code {
            230 => {}
            331 => {
                let pass = format!("PASS {}", self.secret.expose());
                let (code, text) = self.cmd(&pass)?;
                if code != 230 && code != 202 {
                    return Err(login_error("the password", code, &text));
                }
            }
            _ => return Err(login_error("the user name", code, &text)),
        }
        if self.tls.is_some() {
            self.expect("PBSZ 0", &[200])?;
            self.expect("PROT P", &[200])?;
        }
        let (code, text) = self.cmd("FEAT")?;
        self.feat = if code == 211 { parse_feat(&text) } else { Feat::default() };
        if self.feat.utf8 {
            let _ = self.cmd("OPTS UTF8 ON");
        }
        self.expect("TYPE I", &[200])?;
        let login = match self.cmd("PWD")? {
            (257, t) => parse_pwd(&t).unwrap_or_else(|| "/".into()),
            _ => "/".into(),
        };
        self.base = path::resolve_base(&self.spec.dir, &login);
        Ok(())
    }

    fn abs(&self, p: &RPath) -> String {
        path::absolute(&self.base, p)
    }

    /// A data connection, the pace's gap after the last one; one that fails for the network (a host that limits them:
    /// G-Portal's passive port timed out after a few hundred quick files) widens the gap.
    fn data_socket(&mut self) -> Result<TcpStream> {
        if let Some(last) = self.last_data {
            let due = last + self.pace;
            let now = std::time::Instant::now();
            if due > now {
                std::thread::sleep(due - now);
            }
        }
        self.last_data = Some(std::time::Instant::now());
        let r = self.dial_data();
        if r.as_ref().is_err_and(super::transport::retryable) {
            self.pace = super::transport::slower(self.pace);
        }
        r
    }

    fn dial_data(&mut self) -> Result<TcpStream> {
        let peer = self.peer.ok_or_else(|| Error::new(ErrorCode::Network, "not connected"))?;
        if self.epsv {
            match self.cmd("EPSV")? {
                (229, t) => {
                    let port = parse_epsv(&t).ok_or_else(|| Error::new(ErrorCode::Network, format!("an EPSV reply without a port: {t}")))?;
                    return Self::dial(SocketAddr::new(peer, port));
                }
                _ => self.epsv = false,
            }
        }
        let t = self.expect("PASV", &[227])?;
        let port = parse_pasv(&t).ok_or_else(|| Error::new(ErrorCode::Network, format!("a PASV reply without a port: {t}")))?;
        Self::dial(SocketAddr::new(peer, port))
    }

    /// Opens a data connection for `cmd`; Err with the server's reply when it refuses the command.
    fn open_data(&mut self, cmd: &str) -> Result<Stream> {
        let sock = self.data_socket()?;
        let (code, text) = self.cmd(cmd)?;
        if matches!(code, 421 | 425 | 426) {
            // "can't open data connection", "too many connections": the host limits them too
            self.pace = super::transport::slower(self.pace);
        }
        if code != 125 && code != 150 {
            return Err(reply_error(cmd.split_whitespace().next().unwrap_or(cmd), code, &text));
        }
        let data = if self.tls.is_some() { Stream::Tls(self.handshake(sock)?) } else { Stream::Plain(sock) };
        self.data_ok = true;
        Ok(data)
    }

    fn close_data(&mut self, data: Stream, wrote: bool, what: &str) -> Result<()> {
        match data {
            Stream::Plain(s) => {
                let _ = s.shutdown(std::net::Shutdown::Write);
                drop(s);
            }
            Stream::Tls(mut t) => {
                if wrote {
                    t.conn.send_close_notify();
                    let _ = t.flush();
                    let _ = t.sock.shutdown(std::net::Shutdown::Write);
                }
                // read to the end: the server's own close message, and session tickets for the next data connection
                let mut sink = [0u8; 1024];
                let deadline = std::time::Instant::now() + Duration::from_secs(5);
                t.sock.set_read_timeout(Some(Duration::from_secs(5))).ok();
                while std::time::Instant::now() < deadline {
                    match t.read(&mut sink) {
                        Ok(0) | Err(_) => break,
                        Ok(_) => {}
                    }
                }
            }
        }
        let (code, text) = self.ctrl()?.reply().map_err(|e| net_error(what, e))?;
        if code == 226 || code == 250 {
            Ok(())
        } else {
            Err(reply_error(what, code, &text))
        }
    }

    fn read_listing(&mut self, cmd: &str) -> Result<Option<String>> {
        let mut data = match self.open_data(cmd) {
            Ok(d) => d,
            Err(e) if e.code == ErrorCode::NotFound => return Ok(None),
            Err(e) => return Err(e),
        };
        let mut raw = Vec::new();
        let r = (&mut data).take(64 << 20).read_to_end(&mut raw);
        if let Err(e) = r {
            return Err(net_error("reading a listing", e));
        }
        if let Err(e) = self.close_data(data, false, cmd) {
            return if e.code == ErrorCode::NotFound { Ok(None) } else { Err(e) };
        }
        Ok(Some(String::from_utf8_lossy(&raw).into_owned()))
    }

    fn dir_exists(&mut self, abs: &str) -> Result<bool> {
        let (code, text) = self.cmd(&format!("CWD {abs}"))?;
        match code {
            250 | 200 => Ok(true),
            _ => {
                let e = reply_error("CWD", code, &text);
                if e.code == ErrorCode::NotFound { Ok(false) } else { Err(e) }
            },
        }
    }

    /// `LIST -a` (dot names too), else `LIST`, parsed; None when the folder is not there (vsftpd's LIST says nothing
    /// for a missing folder: CWD asks first).
    fn list_unix(&mut self, abs: &str) -> Result<Option<Vec<Entry>>> {
        if !self.dir_exists(abs)? {
            return Ok(None);
        }
        let now = crate::util::now_unix();
        if self.list_a != Some(false) {
            match self.read_listing(&format!("LIST -a {abs}")) {
                Ok(Some(text)) => {
                    self.list_a = Some(true);
                    return Ok(Some(parse_list(&text, now)));
                }
                // the folder is there (CWD said so): a server that takes "-a" for a name answers like this
                Ok(None) => self.list_a = Some(false),
                Err(e) if e.code == ErrorCode::Io || e.code == ErrorCode::NotFound => self.list_a = Some(false),
                Err(e) => return Err(e),
            }
        }
        Ok(self.read_listing(&format!("LIST {abs}"))?.map(|t| parse_list(&t, now)))
    }

    /// What the folder above lists for `p` (the Unix listing: a link is a link, never what it points to).
    fn kind_in_parent(&mut self, p: &RPath) -> Result<Option<Entry>> {
        let Some(parent) = p.parent() else { return Ok(Some(Entry { name: String::new(), kind: Kind::Dir, size: 0, mtime: None })) };
        let abs = self.abs(&parent);
        let name = p.name().to_string();
        Ok(self.list_unix(&abs)?.and_then(|l| l.into_iter().find(|e| e.name == name)))
    }
}

impl Transport for Ftp {
    fn describe(&self) -> String {
        self.spec.describe()
    }

    fn lists_dotfiles(&self) -> bool {
        self.feat.mlsd
    }

    fn precise_times(&self) -> bool {
        self.feat.mlsd
    }

    fn list(&mut self, dir: &RPath) -> Result<Option<Vec<Entry>>> {
        let abs = self.abs(dir);
        if self.feat.mlsd {
            let Some(text) = self.read_listing(&format!("MLSD {abs}"))? else { return Ok(None) };
            let mut entries: Vec<Entry> = text.lines().filter_map(parse_mlsd).collect();
            // some servers' MLSD gives a link the type of what it points to: the Unix listing (ls -l, which never
            // follows a link) says which folders are links, and those are never entered
            if entries.iter().any(|e| e.kind == Kind::Dir) {
                let Some(unix) = self.list_unix(&abs)? else { return Ok(None) };
                for e in entries.iter_mut().filter(|e| e.kind == Kind::Dir) {
                    if unix.iter().any(|u| u.name == e.name && u.kind == Kind::Link) {
                        e.kind = Kind::Link;
                    }
                }
            }
            return Ok(Some(entries));
        }
        self.list_unix(&abs)
    }

    fn stat(&mut self, p: &RPath) -> Result<Option<Entry>> {
        let abs = self.abs(p);
        let name = p.name().to_string();
        if self.feat.mlsd {
            let (code, text) = self.cmd(&format!("MLST {abs}"))?;
            let e = match code {
                250 => text.lines().skip(1).find_map(|l| parse_mlsd(l.trim_start())).map(|e| Entry { name, ..e }),
                _ => {
                    let e = reply_error("MLST", code, &text);
                    if e.code == ErrorCode::NotFound { None } else { return Err(e) }
                },
            };
            // a folder by MLST may be a link (see list): the Unix listing of the folder above says
            if let Some(d) = &e
                && d.kind == Kind::Dir
                && !p.is_root()
                && self.kind_in_parent(p)?.is_some_and(|u| u.kind == Kind::Link)
            {
                return Ok(Some(Entry { kind: Kind::Link, ..d.clone() }));
            }
            return Ok(e);
        }
        if p.is_root() {
            return Ok(Some(Entry { name, kind: Kind::Dir, size: 0, mtime: None }));
        }
        // a folder (or a link): the Unix listing of the folder above, which never follows a link (CWD would)
        if self.dir_exists(&abs)? {
            return Ok(Some(match self.kind_in_parent(p)? {
                Some(u) if u.kind == Kind::Link => Entry { name, kind: Kind::Link, size: 0, mtime: u.mtime },
                Some(u) => Entry { name, kind: Kind::Dir, size: 0, mtime: u.mtime },
                None => Entry { name, kind: Kind::Dir, size: 0, mtime: None },
            }));
        }
        let (code, text) = self.cmd(&format!("SIZE {abs}"))?;
        match code {
            213 => {
                let size = text.trim().parse().unwrap_or(0);
                let mtime = if self.feat.mdtm {
                    match self.cmd(&format!("MDTM {abs}"))? {
                        (213, t) => parse_time14(t.trim()),
                        // Some servers advertise MDTM but do not implement it for reads.
                        (500 | 502 | 504, _) => None,
                        (code, text) => {
                            let e = reply_error("MDTM", code, &text);
                            return if e.code == ErrorCode::NotFound { Ok(None) } else { Err(e) };
                        }
                    }
                } else {
                    None
                };
                Ok(Some(Entry { name, kind: Kind::File, size, mtime }))
            }
            _ => {
                let e = reply_error("SIZE", code, &text);
                if e.code == ErrorCode::NotFound { Ok(None) } else { Err(e) }
            },
        }
    }

    fn stat_no_follow(&mut self, p: &RPath) -> Result<Option<Entry>> {
        let Some(e) = self.stat(p)? else { return Ok(None) };
        let Some(parent) = p.parent() else { return Ok(Some(e)) };
        let Some(unix) = self.list_unix(&self.abs(&parent))? else { return Ok(None) };
        // MLST and SIZE can describe a link's target, even for files. LIST identifies the link itself.
        // Windows hosts may list "Kiln" while the runtime opens "kiln"; prefer exact spelling when both exist.
        let listed = unix.iter().find(|u| u.name == p.name())
            .or_else(|| unix.iter().find(|u| u.name.eq_ignore_ascii_case(p.name())));
        Ok(listed.map(|u| Entry { kind: u.kind, ..e }))
    }

    fn get(&mut self, p: &RPath, offset: u64, to: &mut dyn Write) -> Result<u64> {
        let abs = self.abs(p);
        if offset > 0 {
            self.expect(&format!("REST {offset}"), &[350])?;
        }
        let mut data = self.open_data(&format!("RETR {abs}"))?;
        let n = std::io::copy(&mut data, to).map_err(|e| net_error(&format!("reading {p}"), e))?;
        self.close_data(data, false, &format!("RETR {abs}"))?;
        Ok(n)
    }

    fn put(&mut self, p: &RPath, offset: u64, from: &mut dyn Read) -> Result<u64> {
        let abs = self.abs(p);
        let cmd = if offset == 0 {
            format!("STOR {abs}")
        } else if self.feat.rest {
            self.expect(&format!("REST {offset}"), &[350])?;
            format!("STOR {abs}")
        } else {
            format!("APPE {abs}")
        };
        let mut data = self.open_data(&cmd).map_err(write_refused)?;
        let n = std::io::copy(from, &mut data).map_err(|e| net_error(&format!("writing {p}"), e))?;
        self.close_data(data, true, &cmd)?;
        Ok(n)
    }

    fn mkdir(&mut self, p: &RPath) -> Result<()> {
        let abs = self.abs(p);
        let (code, text) = self.cmd(&format!("MKD {abs}"))?;
        match code {
            257 | 250 => Ok(()),
            550 | 521 if self.dir_exists(&abs)? => Err(Error::new(ErrorCode::AlreadyExists, format!("{p} exists"))),
            _ => Err(write_refused(reply_error(&format!("MKD {abs}"), code, &text))),
        }
    }

    fn rename(&mut self, from: &RPath, to: &RPath) -> Result<()> {
        let (f, t) = (self.abs(from), self.abs(to));
        self.expect(&format!("RNFR {f}"), &[350]).map_err(|e| Error::new(e.code, format!("moving {from}: {}", e.message)))?;
        self.expect(&format!("RNTO {t}"), &[250, 200]).map_err(|e| Error::new(write_refused(e.clone()).code, format!("moving {from} to {to}: {}", e.message)))?;
        Ok(())
    }

    fn remove_file(&mut self, p: &RPath) -> Result<()> {
        let abs = self.abs(p);
        self.expect(&format!("DELE {abs}"), &[250, 200]).map(|_| ())
    }

    fn remove_dir(&mut self, p: &RPath) -> Result<()> {
        let abs = self.abs(p);
        self.expect(&format!("RMD {abs}"), &[250, 200]).map(|_| ())
    }

    fn reconnect(&mut self) -> Result<()> {
        if let Some(mut c) = self.ctrl.take() {
            let _ = c.send("QUIT");
            let _ = c.s.tcp().shutdown(std::net::Shutdown::Both);
        }
        self.open()
    }

    fn pace(&self) -> Duration {
        self.pace
    }

    fn set_pace(&mut self, pace: Duration) {
        self.pace = pace;
    }

    fn data_worked(&self) -> bool {
        self.data_ok
    }
}

impl Drop for Ftp {
    fn drop(&mut self) {
        if let Some(mut c) = self.ctrl.take() {
            let _ = c.send("QUIT");
            let _ = c.reply();
        }
    }
}

fn parse_pwd(text: &str) -> Option<String> {
    let start = text.find('"')? + 1;
    let mut out = String::new();
    let mut chars = text[start..].chars().peekable();
    while let Some(c) = chars.next() {
        if c == '"' {
            if chars.peek() == Some(&'"') {
                chars.next();
                out.push('"');
            } else {
                return Some(out);
            }
        } else {
            out.push(c);
        }
    }
    None
}

fn parse_epsv(text: &str) -> Option<u16> {
    let i = text.find("|||")? + 3;
    let rest = &text[i..];
    rest[..rest.find('|')?].parse().ok()
}

fn parse_pasv(text: &str) -> Option<u16> {
    let nums: Vec<u16> = text
        .split(|c: char| !c.is_ascii_digit())
        .filter(|s| !s.is_empty())
        .filter_map(|s| s.parse().ok())
        .collect();
    // the last six numbers: h1,h2,h3,h4,p1,p2 (the reply's text may hold others before them)
    if nums.len() < 6 {
        return None;
    }
    let (p1, p2) = (nums[nums.len() - 2], nums[nums.len() - 1]);
    (p1 <= 255 && p2 <= 255).then(|| p1 * 256 + p2).filter(|p| *p > 0)
}

/// `YYYYMMDDHHMMSS[.sss]` (UTC) to Unix seconds.
fn parse_time14(s: &str) -> Option<i64> {
    let d = s.get(..14)?;
    if !d.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    let n = |a: usize, b: usize| d[a..b].parse::<i64>().ok();
    let days = crate::util::days_from_civil(n(0, 4)?, n(4, 6)? as u32, n(6, 8)? as u32);
    Some(days * 86400 + n(8, 10)? * 3600 + n(10, 12)? * 60 + n(12, 14)?)
}

/// One MLSD line: `type=file;size=12;modify=20261129031500; name`.
fn parse_mlsd(line: &str) -> Option<Entry> {
    let (facts, name) = line.split_once(' ')?;
    if name.is_empty() {
        return None;
    }
    let mut kind = Kind::Other;
    let mut size = 0;
    let mut mtime = None;
    for f in facts.split(';') {
        let Some((k, v)) = f.split_once('=') else { continue };
        match k.to_ascii_lowercase().as_str() {
            "type" => {
                kind = match v.to_ascii_lowercase().as_str() {
                    "file" => Kind::File,
                    "dir" => Kind::Dir,
                    "cdir" | "pdir" => return None,
                    t if t.contains("link") => Kind::Link,
                    _ => Kind::Other,
                }
            }
            "size" => size = v.parse().unwrap_or(0),
            "modify" => mtime = parse_time14(v),
            _ => {}
        }
    }
    Some(Entry { name: name.to_string(), kind, size, mtime })
}

const MONTHS: [&str; 12] = ["jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"];

/// A `LIST` listing in the Unix (`ls -l`) or the DOS/IIS form. Times: to the minute (the day for older files), in
/// the server's clock; good enough to see a change, not to compare across hosts.
fn parse_list(text: &str, now: i64) -> Vec<Entry> {
    text.lines().filter_map(|l| parse_list_line(l, now)).filter(|e| e.name != "." && e.name != "..").collect()
}

fn parse_list_line(line: &str, now: i64) -> Option<Entry> {
    let line = line.trim_end();
    if line.is_empty() || line.starts_with("total ") {
        return None;
    }
    let first = line.as_bytes()[0];
    if first.is_ascii_digit() {
        return parse_dos(line);
    }
    let kind = match first {
        b'-' => Kind::File,
        b'd' => Kind::Dir,
        b'l' => Kind::Link,
        _ => Kind::Other,
    };
    // tokens with their positions; the month token finds the date, the name is the rest after the time
    let mut toks: Vec<(usize, &str)> = Vec::new();
    let mut i = 0;
    let b = line.as_bytes();
    while i < b.len() {
        while i < b.len() && b[i] == b' ' {
            i += 1;
        }
        let s = i;
        while i < b.len() && b[i] != b' ' {
            i += 1;
        }
        if s < i {
            toks.push((s, &line[s..i]));
        }
    }
    // the date: a month, a day 1-31, then a time or a year, after a size (a group or a user named like a month is skipped)
    let m = (3..toks.len().saturating_sub(3)).find(|&k| {
        MONTHS.contains(&toks[k].1.to_ascii_lowercase().as_str())
            && toks[k - 1].1.parse::<u64>().is_ok()
            && toks[k + 1].1.parse::<u32>().is_ok_and(|d| (1..=31).contains(&d))
            && (toks[k + 2].1.contains(':') || (toks[k + 2].1.len() == 4 && toks[k + 2].1.parse::<u32>().is_ok()))
    })?;
    let size: u64 = toks[m - 1].1.parse().ok()?;
    let month = MONTHS.iter().position(|x| *x == toks[m].1.to_ascii_lowercase())? as u32 + 1;
    let day: u32 = toks[m + 1].1.parse().ok()?;
    let tt = toks[m + 2];
    let (year_now, ..) = crate::util::utc_secs(now);
    let (year, hh, mm) = if let Some((h, mi)) = tt.1.split_once(':') {
        (year_now, h.parse::<i64>().ok()?, mi.parse::<i64>().ok()?)
    } else {
        (tt.1.parse::<i64>().ok()?, 0, 0)
    };
    let mut t = crate::util::days_from_civil(year, month, day) * 86400 + hh * 3600 + mm * 60;
    if tt.1.contains(':') && t > now + 86400 {
        t = crate::util::days_from_civil(year - 1, month, day) * 86400 + hh * 3600 + mm * 60;
    }
    let mut name = line.get(tt.0 + tt.1.len() + 1..)?.to_string();
    if kind == Kind::Link
        && let Some(i) = name.find(" -> ")
    {
        name.truncate(i);
    }
    Some(Entry { name, kind, size: if kind == Kind::File { size } else { 0 }, mtime: Some(t) })
}

fn parse_dos(line: &str) -> Option<Entry> {
    // 11-28-26  12:34PM       <DIR>          name   |   11-28-26  12:34PM               123 name
    // the first three fields by position (a size can also appear in the date or the time: never searched for)
    let mut fields = Vec::new();
    let b = line.as_bytes();
    let mut i = 0;
    while fields.len() < 3 && i < b.len() {
        while i < b.len() && b[i] == b' ' {
            i += 1;
        }
        let st = i;
        while i < b.len() && b[i] != b' ' {
            i += 1;
        }
        if st < i {
            fields.push(&line[st..i]);
        }
    }
    let [date, time, what] = fields[..] else { return None };
    let name = line[i..].trim_start().to_string();
    if name.is_empty() {
        return None;
    }
    let d: Vec<i64> = date.split('-').filter_map(|x| x.parse().ok()).collect();
    if d.len() != 3 {
        return None;
    }
    let year = if d[2] < 100 { 2000 + d[2] } else { d[2] };
    let pm = time.to_ascii_uppercase().ends_with("PM");
    let hm = time.trim_end_matches(|c: char| c.is_ascii_alphabetic());
    let (h, m) = hm.split_once(':')?;
    let mut h: i64 = h.parse().ok()?;
    if pm && h < 12 {
        h += 12;
    } else if !pm && h == 12 && time.to_ascii_uppercase().ends_with("AM") {
        h = 0;
    }
    let t = crate::util::days_from_civil(year, d[0] as u32, d[1] as u32) * 86400 + h * 3600 + m.parse::<i64>().ok()? * 60;
    if what.eq_ignore_ascii_case("<DIR>") {
        Some(Entry { name, kind: Kind::Dir, size: 0, mtime: Some(t) })
    } else {
        Some(Entry { name, kind: Kind::File, size: what.replace(',', "").parse().ok()?, mtime: Some(t) })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn replies_and_passive_answers_parse_as_servers_send_them() {
        assert_eq!(parse_code("220 ready"), Some(220));
        assert_eq!(parse_code("211-Features:"), Some(211));
        assert_eq!(parse_code("2x0 no"), None);
        assert_eq!(parse_epsv("Entering Extended Passive Mode (|||40123|)"), Some(40123));
        assert_eq!(parse_pasv("Entering Passive Mode (10,0,0,5,156,65)."), Some(156 * 256 + 65));
        assert_eq!(parse_pasv("Entering Passive Mode 10,0,0,5,4,1"), Some(1025));
        assert_eq!(parse_pasv("nope"), None);
        assert_eq!(parse_pwd("\"/home/u\" is the current directory"), Some("/home/u".into()));
        assert_eq!(parse_pwd("\"/a \"\"b\"\"\" is cwd"), Some("/a \"b\"".into()));
        let f = parse_feat("Features:\n MLST type*;size*;modify*;\n EPSV\n UTF8\n REST STREAM\n SIZE\nEnd");
        assert!(f.mlsd && f.epsv && f.utf8 && f.rest && f.size && !f.mdtm);
    }

    #[test]
    fn listings_in_every_common_form_read_alike() {
        let e = parse_mlsd("type=file;size=12;modify=20261129031500;UNIX.mode=0644; Night Owl.dll").unwrap();
        assert_eq!((e.name.as_str(), e.kind, e.size), ("Night Owl.dll", Kind::File, 12));
        assert_eq!(e.mtime, Some(crate::util::days_from_civil(2026, 11, 29) * 86400 + 3 * 3600 + 15 * 60));
        assert!(parse_mlsd("type=cdir;modify=20261129031500; .").is_none());
        assert_eq!(parse_mlsd("type=OS.unix=slink:/etc;size=4; x").unwrap().kind, Kind::Link);
        let now = crate::util::days_from_civil(2026, 11, 29) * 86400;
        let l = parse_list("total 3\n\
            drwxr-xr-x    2 1000     1000         4096 Nov 28 12:34 night-owl\n\
            -rw-r--r--    1 ftp      ftp            12 Jan  5  2025 Hoarders Helper.json\n\
            lrwxrwxrwx    1 u g 4 Nov 28 01:00 link -> /etc\n\
            -rw-r--r-- 1 owner 77 Dec 31 23:59 last-year.txt\n", now);
        assert_eq!(l.iter().map(|e| (e.name.as_str(), e.kind, e.size)).collect::<Vec<_>>(), vec![
            ("night-owl", Kind::Dir, 0), ("Hoarders Helper.json", Kind::File, 12), ("link", Kind::Link, 0), ("last-year.txt", Kind::File, 77),
        ]);
        assert_eq!(l[3].mtime, Some(crate::util::days_from_civil(2025, 12, 31) * 86400 + 23 * 3600 + 59 * 60), "a date ahead is last year's");
        // a group named like a month, a size that also appears in the time
        let g = parse_list("-rw-r--r-- 1 1000 Jan 12 Nov 28 12:34 tricky\n", now);
        assert_eq!(g.iter().map(|e| (e.name.as_str(), e.size)).collect::<Vec<_>>(), vec![("tricky", 12)]);
        let x = parse_list("11-28-26  12:12PM               12 12.txt\r\n", now);
        assert_eq!(x.iter().map(|e| (e.name.as_str(), e.size)).collect::<Vec<_>>(), vec![("12.txt", 12)]);
        let d = parse_list("11-28-26  12:34PM       <DIR>          kiln\r\n11-28-26  09:05AM            1,234 a b.txt\r\n", now);
        assert_eq!(d.iter().map(|e| (e.name.as_str(), e.kind, e.size)).collect::<Vec<_>>(), vec![("kiln", Kind::Dir, 0), ("a b.txt", Kind::File, 1234)]);
        assert_eq!(d[0].mtime, Some(crate::util::days_from_civil(2026, 11, 28) * 86400 + 12 * 3600 + 34 * 60));
    }

    #[test]
    fn path_reply_codes_require_missing_path_text_except_for_550() {
        for cmd in ["MLSD", "LIST", "NLST", "CWD", "SIZE", "RETR", "MLST", "MDTM"] {
            for text in ["", "Unavailable", "Failed to change directory.", "Fichier introuvable", "CWD failed. \"/mods\": directory not found."] {
                assert_eq!(reply_error(cmd, 550, text).code, ErrorCode::NotFound, "{cmd}: {text}");
            }
            for code in [501, 450, 553] {
                for text in ["No such directory.", "File NOT FOUND", "Directory doesn't exist", "CANNOT FIND the path", "Directory does not exist", "MLSD command failed: No such directory"] {
                    assert_eq!(reply_error(cmd, code, text).code, ErrorCode::NotFound, "{cmd}: {code} {text}");
                }
            }
            for (code, text, want) in [
                (501, "Syntax error", ErrorCode::Io),
                (501, "No such option", ErrorCode::Io),
                (501, "Command not found", ErrorCode::Io),
                (550, "Operation not permitted", ErrorCode::Permission),
                (550, "Access is forbidden", ErrorCode::Permission),
                (550, "No access", ErrorCode::Permission),
                (550, "Access error\n Win32 error: Access is denied.\nEnd", ErrorCode::Permission),
                (550, "TLS required", ErrorCode::Io),
                (550, "SSL certificate was not found", ErrorCode::Io),
                (501, "Option not found", ErrorCode::Io),
                (550, "Permission denied", ErrorCode::Permission),
                (501, "Permission denied: cannot find path", ErrorCode::Io),
                (450, "File busy", ErrorCode::Busy),
                (553, "Forbidden filename", ErrorCode::Permission),
                (530, "Path not found", ErrorCode::AuthFailed), (532, "Path not found", ErrorCode::AuthFailed),
                (421, "Not found", ErrorCode::Network), (425, "Not found", ErrorCode::Network), (426, "Not found", ErrorCode::Network),
            ] {
                assert_eq!(reply_error(cmd, code, text).code, want, "{cmd}: {code} {text}");
            }
        }
        // A missing-path phrase on a non-read command must not change its error or retries.
        for cmd in ["STOR", "APPE", "MKD", "DELE", "RNFR", "RNTO", "REST", "TYPE", "PASV"] {
            assert_eq!(reply_error(cmd, 450, "No such path").code, ErrorCode::Busy, "{cmd}");
            assert_eq!(reply_error(cmd, 501, "No such command").code, ErrorCode::Io, "{cmd}");
            assert_eq!(reply_error(cmd, 553, "Path not found").code, ErrorCode::Permission, "{cmd}");
        }
    }

    #[test]
    fn reply_codes_map_to_what_the_session_retries() {
        assert_eq!(reply_error("x", 421, "closing").code, ErrorCode::Network);
        assert_eq!(reply_error("x", 450, "busy").code, ErrorCode::Busy);
        assert_eq!(reply_error("x", 530, "Login incorrect.").code, ErrorCode::AuthFailed);
        assert_eq!(reply_error("RNFR", 550, "No such file").code, ErrorCode::NotFound);
        assert_eq!(reply_error("RNFR", 550, "Permission denied.").code, ErrorCode::Permission);
        assert_eq!(reply_error("x", 553, "Could not create file.").code, ErrorCode::Permission);
        // a refused write is Permission however the host words it (the callers fall back on it or name the file)
        assert_eq!(write_refused(reply_error("STOR", 550, "Forbidden filename")).code, ErrorCode::Permission);
        assert_eq!(write_refused(reply_error("STOR", 550, "permission denied")).message, "STOR: the server answered 550 permission denied");
        assert_eq!(write_refused(reply_error("STOR", 421, "Too many connections")).code, ErrorCode::Network);
        // the password never shows in an error
        assert!(!reply_error("the password", 530, "Login incorrect.").message.contains("PASS"));
    }
}
