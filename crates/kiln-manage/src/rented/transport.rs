//! The file access a rented server gives: one trait for SFTP, FTP/FTPS and a folder on this PC, and the [`Session`]
//! every caller goes through. The session is where the rules are kept, whatever the protocol:
//! - **Where it writes** ([`may_write`]): only inside `kiln/` and `mods/` of the game folder, plus the game folder's own
//!   `dinput8.dll` while the Kiln install runs ([`Session::allow_proxy`]).
//! - **What it deletes** ([`may_delete`]): only what the launcher first renamed to (or created under) a `.kiln-` name
//!   in those folders, and a mod's `.disabled` switch. A live file or folder is never deleted by its own name, with one
//!   exception ([`Session::remove_stored`], 32.18): putting back a change on a host that refuses the `.kiln-rm-` name,
//!   what that change uploaded under its own name (the journal's `Stored` step) inside `kiln/` and `mods/`, below their
//!   top folders. Never in the game folder itself: its `dinput8.dll` is only ever written, with the old copy's bytes.
//! - **Transfers**: an upload or download that breaks off is resumed where it stopped after a reconnect, at most
//!   [`ATTEMPTS`] tries with growing pauses; a failed login is not tried again (a host may lock the account). The size
//!   is checked after every transfer. One connection at a time, and an optional bandwidth cap.
//! - **Hosts that limit connections** (G-Portal, 32.18: one passive port, data connections that time out after a few
//!   hundred quick files): once a data connection of the session went through ([`Transport::data_worked`]), a transfer
//!   that fails for the network is tried up to [`PATIENT_ATTEMPTS`] times with longer pauses (so is any operation once
//!   the host limited the session, or from the start when it limited the server's last one), and the FTP client leaves
//!   a gap between data connections from the first one that failed ([`Transport::pace`]), doubled at each further
//!   failure up to [`PACE_MAX`]. The caller keeps the gap for the server's next connection ([`super::quirks`]). A host
//!   whose very first data connection never goes through (passive ports blocked: a setup problem, not a limit) gets the
//!   ordinary [`ATTEMPTS`] and its error in about 50 s, not 3 minutes.

use super::path::RPath;
use crate::{Error, ErrorCode, Result};
use serde::{Deserialize, Serialize};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Kind {
    File,
    Dir,
    /// A symbolic link (or junction): never followed, never written through.
    Link,
    Other,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Entry {
    pub name: String,
    pub kind: Kind,
    pub size: u64,
    /// Unix seconds, when the host says.
    #[serde(default)]
    pub mtime: Option<i64>,
}

/// One protocol's file operations. Paths are inside the game folder; the implementation maps them to the host's.
pub trait Transport: Send {
    /// `sftp://user@host:port/dir`, for messages.
    fn describe(&self) -> String;
    /// Whether a listing shows names that start with a dot (vsftpd's LIST hides them unless asked).
    fn lists_dotfiles(&self) -> bool {
        true
    }
    /// Whether listed times are exact to the second (FTP's LIST shows minutes, or only the day for older files).
    fn precise_times(&self) -> bool {
        true
    }
    /// The entries of a folder (without `.` and `..`); None when it does not exist.
    fn list(&mut self, dir: &RPath) -> Result<Option<Vec<Entry>>>;
    /// None when nothing is there.
    fn stat(&mut self, p: &RPath) -> Result<Option<Entry>>;
    /// For a small proof file: verify the kind without following a link (FTP's MLST/SIZE may follow one).
    fn stat_no_follow(&mut self, p: &RPath) -> Result<Option<Entry>> {
        self.stat(p)
    }
    /// Writes the file's bytes from `offset` on into `to`; the count.
    fn get(&mut self, p: &RPath, offset: u64, to: &mut dyn Write) -> Result<u64>;
    /// Creates or replaces the file with `from`'s bytes; with `offset` > 0, appends them at that size (a resumed upload).
    fn put(&mut self, p: &RPath, offset: u64, from: &mut dyn Read) -> Result<u64>;
    /// One folder (its parent exists). AlreadyExists when it is there.
    fn mkdir(&mut self, p: &RPath) -> Result<()>;
    /// Never onto something that exists (hosts differ there; callers park the old one first).
    fn rename(&mut self, from: &RPath, to: &RPath) -> Result<()>;
    fn remove_file(&mut self, p: &RPath) -> Result<()>;
    /// An empty folder.
    fn remove_dir(&mut self, p: &RPath) -> Result<()>;
    /// A new connection after a failure (the same login).
    fn reconnect(&mut self) -> Result<()>;
    /// The gap kept between data connections (FTP: zero until the host let one fail). Kept across [`Self::reconnect`].
    fn pace(&self) -> Duration {
        Duration::ZERO
    }
    /// Starts with this gap (the server's last session's, see [`super::quirks`]).
    fn set_pace(&mut self, _pace: Duration) {}
    /// Whether a data connection of this session went through (FTP: opened, and its command accepted), in this
    /// connection or an earlier one. Protocols without separate data connections: always.
    fn data_worked(&self) -> bool {
        true
    }
}

/// The gap after a data connection failed when the gap was `pace`: [`PACE_MIN`], then doubled, at most [`PACE_MAX`].
pub fn slower(pace: Duration) -> Duration {
    (pace * 2).clamp(PACE_MIN, PACE_MAX)
}

/// How many times an operation is tried when the connection fails.
pub const ATTEMPTS: u32 = 3;
/// How many times a transfer is tried when the connection fails, once a data connection of the session went through
/// (and any operation once the host limited the session).
pub const PATIENT_ATTEMPTS: u32 = 6;
/// The gap between data connections after the first one that failed, doubled at each further failure up to [`PACE_MAX`].
pub const PACE_MIN: Duration = Duration::from_millis(500);
pub const PACE_MAX: Duration = Duration::from_secs(4);

/// The game folder's own file Kiln's install writes (Kiln's loader, next to enshrouded_server.exe).
pub const PROXY: &str = "dinput8.dll";

/// The names the launcher gives what it stages (`.kiln-up-`), parks before a swap (`.kiln-old-`) or parks to delete
/// (`.kiln-rm-`). Nothing else starts with them (a synced mod's marker is `.kiln-source.json`: not one of these).
pub const TEMP_PREFIXES: [&str; 3] = [".kiln-up-", ".kiln-old-", ".kiln-rm-"];

/// One of the launcher's staged or parked names.
pub fn is_temp_name(name: &str) -> bool {
    TEMP_PREFIXES.iter().any(|p| name.starts_with(p))
}

fn top_is_ours(p: &RPath) -> bool {
    p.segments().next().is_some_and(|s| s.eq_ignore_ascii_case("kiln") || s.eq_ignore_ascii_case("mods"))
}

/// May the launcher create, replace or rename something at `p`? Only inside `kiln/` and `mods/` (the folders
/// themselves too), and the game folder's `dinput8.dll` while `proxy` (the Kiln install).
pub fn may_write(p: &RPath, proxy: bool) -> bool {
    match p.depth() {
        0 => false,
        1 => top_is_ours(p) || (proxy && p.name().eq_ignore_ascii_case(PROXY)),
        _ => top_is_ours(p),
    }
}

/// May the launcher delete `p`? A mod's `.disabled` switch, or anything at or under one of [`TEMP_PREFIXES`] (what the
/// launcher parked or staged), inside `kiln/` and `mods/` below their top folders.
pub fn may_delete(p: &RPath) -> bool {
    p.depth() >= 2 && top_is_ours(p) && (p.name() == ".disabled" || p.segments().skip(1).any(is_temp_name))
}

/// May the put-back delete `p`, which the change it puts back uploaded under its own name ([`Session::remove_stored`])?
/// Only inside `kiln/` and `mods/` below their top folders (where [`may_delete`] applies): never the game folder's own
/// files, never the two folders themselves.
pub fn may_delete_stored(p: &RPath) -> bool {
    p.depth() >= 2 && top_is_ours(p)
}

fn refused(what: &str, p: &RPath) -> Error {
    Error::new(ErrorCode::Refused, format!("{what} {p} refused: on a rented server the launcher writes only inside kiln/ and mods/"))
}

/// The operations a retry may repeat. Network failures and time-outs; a host that said "try later" (FTP 4xx: Busy).
pub fn retryable(e: &Error) -> bool {
    matches!(e.code, ErrorCode::Network | ErrorCode::Timeout | ErrorCode::Busy)
}

/// Counts bytes and answers cancel requests, shared with the task that shows progress.
#[derive(Clone, Default)]
pub struct Meter {
    pub bytes: Arc<AtomicU64>,
    pub cancel: Arc<AtomicBool>,
}

/// Which retry rules an operation gets: a transfer (a data connection on FTP) is patient.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Op {
    Ctrl,
    Data,
}

/// A file access with the rules above.
pub struct Session {
    t: Box<dyn Transport>,
    proxy: bool,
    /// Bytes per second (None: no cap).
    limit: Option<u64>,
    pauses: Vec<Duration>,
    /// The pauses of a patient retry ([`PATIENT_ATTEMPTS`]).
    patient: Vec<Duration>,
    pub meter: Meter,
    made: std::collections::BTreeSet<String>,
    /// Started with the gap of a server whose last session the host limited ([`Self::set_pace`]): patient from the start.
    remembered: bool,
}

impl Session {
    pub fn new(t: Box<dyn Transport>, limit_kib: u32) -> Session {
        Session {
            t,
            proxy: false,
            limit: (limit_kib > 0).then(|| limit_kib as u64 * 1024),
            pauses: vec![Duration::from_secs(1), Duration::from_secs(3), Duration::from_secs(8)],
            patient: [2, 5, 10, 20, 40].map(Duration::from_secs).to_vec(),
            meter: Meter::default(),
            made: Default::default(),
            remembered: false,
        }
    }

    /// Tests: no pauses between tries.
    pub fn without_pauses(mut self) -> Session {
        self.pauses = vec![Duration::ZERO];
        self.patient = vec![Duration::ZERO];
        self
    }

    /// Tests against a local server: these pauses between tries, short and patient.
    #[doc(hidden)]
    pub fn with_pauses(mut self, short: Vec<Duration>, patient: Vec<Duration>) -> Session {
        assert!(!short.is_empty() && !patient.is_empty());
        self.pauses = short;
        self.patient = patient;
        self
    }

    /// The gap the connection keeps between data connections: zero until the host let one fail in this session (or
    /// in the last one, see [`super::quirks`]).
    pub fn pace(&self) -> Duration {
        self.t.pace()
    }

    /// Starts with the gap the server's last session ended with (a host that limited it: the session is patient from
    /// the start).
    pub fn set_pace(&mut self, pace: Duration) {
        self.t.set_pace(pace.min(PACE_MAX));
        self.remembered = !pace.is_zero();
    }

    /// Whether a data connection of this session went through ([`Transport::data_worked`]).
    pub fn data_worked(&self) -> bool {
        self.t.data_worked()
    }

    /// The Kiln install may write the game folder's dinput8.dll while this is on.
    pub fn allow_proxy(&mut self, on: bool) {
        self.proxy = on;
    }

    pub fn describe(&self) -> String {
        self.t.describe()
    }

    pub fn lists_dotfiles(&self) -> bool {
        self.t.lists_dotfiles()
    }

    pub fn precise_times(&self) -> bool {
        self.t.precise_times()
    }

    fn check_cancel(&self) -> Result<()> {
        if self.meter.cancel.load(Ordering::Relaxed) { Err(Error::new(ErrorCode::Canceled, "canceled")) } else { Ok(()) }
    }

    /// Runs `f`, reconnecting and trying again after a connection failure.
    fn retry<R>(&mut self, f: impl FnMut(&mut dyn Transport, u32) -> Result<R>) -> Result<R> {
        self.retry_op(Op::Ctrl, f)
    }

    /// A transfer: patient.
    fn retry_data<R>(&mut self, f: impl FnMut(&mut dyn Transport, u32) -> Result<R>) -> Result<R> {
        self.retry_op(Op::Data, f)
    }

    fn retry_op<R>(&mut self, op: Op, mut f: impl FnMut(&mut dyn Transport, u32) -> Result<R>) -> Result<R> {
        let mut attempt = 0;
        loop {
            self.check_cancel()?;
            match f(self.t.as_mut(), attempt) {
                Ok(r) => return Ok(r),
                Err(e) if retryable(&e) && attempt + 1 < self.attempts(op) => {
                    let pauses = if self.attempts(op) == PATIENT_ATTEMPTS { &self.patient } else { &self.pauses };
                    let pause = pauses[(attempt as usize).min(pauses.len() - 1)];
                    // in steps, so the player's cancel ends a long pause too
                    let until = Instant::now() + pause;
                    while Instant::now() < until {
                        self.check_cancel()?;
                        std::thread::sleep((until - Instant::now()).min(Duration::from_millis(250)));
                    }
                    attempt += 1;
                    // a reconnect that fails for the network counts as this try; any other failure (login) ends here
                    match self.t.reconnect() {
                        Ok(()) => {}
                        Err(e2) if retryable(&e2) => {}
                        Err(e2) => return Err(e2),
                    }
                }
                Err(e) => return Err(e),
            }
        }
    }

    /// Transfers are patient once a data connection of the session went through, and so is everything else once the
    /// host then limited it; all of it from the start when the host limited the server's last session. A host whose
    /// very first data connection never goes through has its passive ports blocked (a setup problem, no limit to wait
    /// out): the ordinary tries.
    fn attempts(&self, op: Op) -> u32 {
        let worked = self.t.data_worked();
        if self.remembered || (worked && (op == Op::Data || !self.t.pace().is_zero())) { PATIENT_ATTEMPTS } else { ATTEMPTS }
    }

    pub fn list(&mut self, dir: &RPath) -> Result<Option<Vec<Entry>>> {
        self.retry_data(|t, _| t.list(dir))
    }

    pub fn stat(&mut self, p: &RPath) -> Result<Option<Entry>> {
        self.retry(|t, _| t.stat(p))
    }

    /// Reads a small file whole (at most `max` received bytes), with no linked parents or leaf; None when absent.
    pub fn read(&mut self, p: &RPath, max: u64) -> Result<Option<Vec<u8>>> {
        let mut dir = RPath::root();
        for name in p.segments().take(p.depth().saturating_sub(1)) {
            dir = dir.child(name)?;
            let Some(e) = self.retry(|t, _| t.stat_no_follow(&dir))? else { return Ok(None) };
            if e.kind != Kind::Dir {
                return Err(Error::new(ErrorCode::Refused, format!("{dir} on the server is not a plain folder")));
            }
        }
        let Some(e) = self.retry(|t, _| t.stat_no_follow(p))? else { return Ok(None) };
        if e.kind != Kind::File {
            return Err(Error::invalid(format!("{p} on the server is not a file")));
        }
        if e.size > max {
            return Err(Error::new(ErrorCode::Refused, format!("{p} on the server is larger than {max} bytes")));
        }
        let mut buf = Vec::new();
        self.retry_data(|t, _| {
            buf.clear();
            t.get(p, 0, &mut Bounded { buf: &mut buf, max })
        })?;
        Ok(Some(buf))
    }

    /// Downloads `p` to `to` (written whole, then renamed into place), resumed after a broken connection. The size the
    /// listing said (`size`) is checked.
    pub fn download(&mut self, p: &RPath, to: &Path, size: Option<u64>) -> Result<u64> {
        let parent = to.parent().ok_or_else(|| Error::invalid("no local folder"))?;
        std::fs::create_dir_all(parent).map_err(crate::util::io_at(parent, "creating"))?;
        let part = crate::util::with_suffix(to, ".kiln-part");
        let mut f = std::fs::OpenOptions::new().create(true).write(true).truncate(true).open(&part).map_err(crate::util::io_at(&part, "writing"))?;
        let limit = self.limit;
        let meter = self.meter.clone();
        let got = self.retry_data(|t, attempt| {
            let have = if attempt == 0 { 0 } else { f.seek(SeekFrom::End(0))? };
            let mut w = Throttled { inner: &mut f, limit, start: Instant::now(), moved: 0, meter: &meter };
            let n = t.get(p, have, &mut w)?;
            Ok(have + n)
        });
        let got = match got {
            Ok(n) => n,
            Err(e) => {
                drop(f);
                let _ = std::fs::remove_file(&part);
                return Err(e);
            }
        };
        f.sync_all().ok();
        drop(f);
        if let Some(s) = size
            && s != got
        {
            let _ = std::fs::remove_file(&part);
            return Err(Error::new(ErrorCode::HashMismatch, format!("{p}: {got} bytes read, the server listed {s} (it changed while read?)")));
        }
        crate::util::rename_replace(&part, to)?;
        Ok(got)
    }

    /// Uploads `from` to `p` (a new file at a `.kiln-` name, or one the plan creates), resumed where the server's copy
    /// stopped after a broken connection, its size checked against the local file at the end.
    pub fn upload(&mut self, from: &Path, p: &RPath) -> Result<u64> {
        self.send(from, p, true)
    }

    /// Writes `from` over the file at `p`, whole at every try (what is there is not the start of this file: a resume
    /// would keep its bytes), its size checked at the end. Putting a change back: an old copy over the change's own
    /// upload, which the host would not let the launcher move aside.
    pub(crate) fn overwrite(&mut self, from: &Path, p: &RPath) -> Result<u64> {
        self.send(from, p, false)
    }

    fn send(&mut self, from: &Path, p: &RPath, resume: bool) -> Result<u64> {
        if !may_write(p, self.proxy) {
            return Err(refused("writing", p));
        }
        let size = std::fs::metadata(from).map_err(crate::util::io_at(from, "reading"))?.len();
        let mut f = std::fs::File::open(from).map_err(crate::util::io_at(from, "reading"))?;
        let limit = self.limit;
        let meter = self.meter.clone();
        self.retry_data(|t, attempt| {
            // after a broken transfer, go on from what the server has (when it is not more than this file)
            let have = if attempt == 0 || !resume { 0 } else { t.stat(p)?.filter(|e| e.kind == Kind::File && e.size <= size).map(|e| e.size).unwrap_or(0) };
            f.seek(SeekFrom::Start(have))?;
            let r = t.put(p, have, &mut Throttled { inner: &mut f, limit, start: Instant::now(), moved: 0, meter: &meter });
            match r {
                // a host that refuses to go on with a file (REST, APPE, or writing over one: no such right): the
                // launcher's own staged copy is deleted and sent again whole
                Err(e) if have > 0 && e.code == ErrorCode::Permission => {
                    if may_delete(p) {
                        let _ = t.remove_file(p);
                    }
                    f.seek(SeekFrom::Start(0))?;
                    t.put(p, 0, &mut Throttled { inner: &mut f, limit, start: Instant::now(), moved: 0, meter: &meter })?;
                }
                r => {
                    r?;
                }
            }
            Ok(())
        })?;
        match self.stat(p)? {
            Some(e) if e.kind == Kind::File && e.size == size => Ok(size),
            Some(e) => Err(Error::new(ErrorCode::HashMismatch, format!("{p}: the server has {} bytes after the upload, {size} were sent", e.size))),
            None => Err(Error::new(ErrorCode::Io, format!("{p}: not on the server after the upload"))),
        }
    }

    /// Creates an empty file (a `.disabled` switch).
    pub fn touch(&mut self, p: &RPath) -> Result<()> {
        if !may_write(p, self.proxy) {
            return Err(refused("writing", p));
        }
        self.retry_data(|t, _| t.put(p, 0, &mut std::io::empty()).map(|_| ()))
    }

    /// The folder and the ones above it, inside kiln/ and mods/ (a link on the way is refused).
    pub fn mkdir_all(&mut self, p: &RPath) -> Result<()> {
        if p.is_root() || self.made.contains(p.as_str()) {
            return Ok(());
        }
        if !may_write(p, false) {
            return Err(refused("creating the folder", p));
        }
        let mut cur = RPath::root();
        for seg in p.segments().map(str::to_string).collect::<Vec<_>>() {
            cur = cur.join(&seg)?;
            if self.made.contains(cur.as_str()) {
                continue;
            }
            match self.stat(&cur)? {
                Some(e) if e.kind == Kind::Dir => {}
                Some(e) if e.kind == Kind::Link => {
                    return Err(Error::new(ErrorCode::Refused, format!("{cur} on the server is a link: the launcher does not write through links")));
                }
                Some(_) => return Err(Error::new(ErrorCode::Conflict, format!("{cur} on the server is a file, not a folder"))),
                None => {
                    if !may_write(&cur, false) {
                        return Err(refused("creating the folder", &cur));
                    }
                    let c = cur.clone();
                    match self.retry(|t, _| t.mkdir(&c)) {
                        Ok(()) => {}
                        Err(e) if e.code == ErrorCode::AlreadyExists => {}
                        Err(e) => return Err(e),
                    }
                }
            }
            self.made.insert(cur.as_str().to_string());
        }
        Ok(())
    }

    /// Never onto something that exists. A retry after a lost answer counts the rename as done when it is.
    pub fn rename(&mut self, from: &RPath, to: &RPath) -> Result<()> {
        if !may_write(from, self.proxy) {
            return Err(refused("moving", from));
        }
        if !may_write(to, self.proxy) {
            return Err(refused("moving to", to));
        }
        self.retry(|t, attempt| match t.rename(from, to) {
            Err(e) if attempt > 0 && t.stat(from).ok().flatten().is_none() && t.stat(to).ok().flatten().is_some() => {
                let _ = e;
                Ok(())
            }
            r => r,
        })
    }

    pub fn remove_file(&mut self, p: &RPath) -> Result<()> {
        self.remove_file_as(p, false)
    }

    /// Deletes a parked or staged tree (a `.kiln-` name), files first. Links in it are removed, never followed.
    pub fn remove_tree(&mut self, p: &RPath) -> Result<()> {
        self.remove_tree_as(p, false)
    }

    /// Deletes, under its own name, a file or folder the change being put back uploaded under that name, when the host
    /// refused to move it to its `.kiln-rm-` name first (32.18; [`super::push`]'s `Stored` step is the one caller: the
    /// journal says the launcher put it there, where nothing was). Only where [`may_delete_stored`] allows.
    pub(crate) fn remove_stored(&mut self, p: &RPath) -> Result<()> {
        self.remove_tree_as(p, true)
    }

    fn deletable(p: &RPath, stored: bool) -> Result<()> {
        if may_delete(p) || (stored && may_delete_stored(p)) {
            return Ok(());
        }
        Err(Error::new(ErrorCode::Refused, format!("deleting {p} refused: the launcher deletes only what it parked under a .kiln- name")))
    }

    fn remove_file_as(&mut self, p: &RPath, stored: bool) -> Result<()> {
        Self::deletable(p, stored)?;
        self.retry(|t, attempt| match t.remove_file(p) {
            Err(e) if attempt > 0 && e.code == ErrorCode::NotFound => Ok(()),
            r => r,
        })
    }

    fn remove_tree_as(&mut self, p: &RPath, stored: bool) -> Result<()> {
        Self::deletable(p, stored)?;
        match self.stat(p)? {
            None => Ok(()),
            Some(e) if e.kind == Kind::Dir => {
                for c in self.list(p)?.unwrap_or_default() {
                    let cp = p.child(&c.name)?;
                    if c.kind == Kind::Dir { self.remove_tree_as(&cp, stored)? } else { self.remove_file_as(&cp, stored)? }
                }
                if !self.lists_dotfiles() {
                    // a host that hides dot names in listings: the names the launcher's trees may hold
                    for n in [".disabled", ".kiln-source.json"] {
                        let cp = p.join(n)?;
                        if self.stat(&cp)?.is_some_and(|e| e.kind == Kind::File) {
                            self.remove_file_as(&cp, stored)?;
                        }
                    }
                }
                self.retry(|t, attempt| match t.remove_dir(p) {
                    Err(e) if attempt > 0 && e.code == ErrorCode::NotFound => Ok(()),
                    r => r,
                })
            }
            Some(_) => self.remove_file_as(p, stored),
        }
    }
}

/// Enforces the small-file cap during a transfer too: a host's stat can be stale or understate the size.
struct Bounded<'a> {
    buf: &'a mut Vec<u8>,
    max: u64,
}

impl Write for Bounded<'_> {
    fn write(&mut self, bytes: &[u8]) -> std::io::Result<usize> {
        if bytes.len() as u64 > self.max.saturating_sub(self.buf.len() as u64) {
            return Err(std::io::Error::new(std::io::ErrorKind::FileTooLarge, "the small file exceeded its download limit"));
        }
        self.buf.extend_from_slice(bytes);
        Ok(bytes.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

/// Counts what passes, caps the rate, stops on cancel.
struct Throttled<'a, T> {
    inner: T,
    limit: Option<u64>,
    start: Instant,
    moved: u64,
    meter: &'a Meter,
}

impl<T> Throttled<'_, T> {
    fn account(&mut self, n: usize) -> std::io::Result<()> {
        if self.meter.cancel.load(Ordering::Relaxed) {
            // not Interrupted: std's copy loops try an interrupted read or write again
            return Err(std::io::Error::other(CANCELED));
        }
        self.moved += n as u64;
        self.meter.bytes.fetch_add(n as u64, Ordering::Relaxed);
        if let Some(l) = self.limit {
            let due = Duration::from_secs_f64(self.moved as f64 / l as f64);
            let spent = self.start.elapsed();
            if due > spent {
                std::thread::sleep(due - spent);
            }
        }
        Ok(())
    }
}

impl<T: Read> Read for Throttled<'_, T> {
    fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
        let cap = self.limit.map(|l| (l as usize / 4).clamp(4096, buf.len())).unwrap_or(buf.len());
        let take = cap.min(buf.len());
        let n = self.inner.read(&mut buf[..take])?;
        self.account(n)?;
        Ok(n)
    }
}

impl<T: Write> Write for Throttled<'_, T> {
    fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
        let n = self.inner.write(buf)?;
        self.account(n)?;
        Ok(n)
    }
    fn flush(&mut self) -> std::io::Result<()> {
        self.inner.flush()
    }
}

const CANCELED: &str = "canceled by the player";

/// Maps an I/O error of a connection to the error codes the session retries on.
pub fn net_error(what: &str, e: std::io::Error) -> Error {
    use std::io::ErrorKind as K;
    if e.to_string() == CANCELED {
        return Error::new(ErrorCode::Canceled, "canceled");
    }
    let code = match e.kind() {
        K::TimedOut | K::WouldBlock => ErrorCode::Timeout,
        K::ConnectionReset | K::ConnectionAborted | K::ConnectionRefused | K::BrokenPipe | K::UnexpectedEof | K::NotConnected
        | K::Interrupted | K::HostUnreachable | K::NetworkUnreachable | K::NetworkDown | K::AddrNotAvailable => ErrorCode::Network,
        _ => ErrorCode::Network,
    };
    Error::new(code, format!("{what}: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(s: &str) -> RPath {
        RPath::new(s).unwrap()
    }

    #[test]
    fn writes_stay_inside_kiln_and_mods_and_the_loader_only_while_installing_kiln() {
        for ok in ["kiln", "mods", "kiln/mods/x", "KILN/Mods/x/a.dll", "mods/Hoarders Helper/mod.json", "kiln/.kiln-up-1/dinput8.dll"] {
            assert!(may_write(&p(ok), false), "{ok}");
        }
        for no in ["", "enshrouded_server.json", "savegame/x", "dinput8.dll", "emf/mods/x", "logs/a", "kilnx/a", "Mods.bak/x"] {
            assert!(!may_write(&p(no), false), "{no}");
        }
        assert!(may_write(&p("dinput8.dll"), true));
        assert!(may_write(&p("DINPUT8.DLL"), true));
        assert!(!may_write(&p("winmm.dll"), true));
        assert!(!may_write(&p("enshrouded_server.exe"), true));
    }

    #[test]
    fn only_parked_trees_and_the_off_switch_can_be_deleted() {
        for ok in ["kiln/mods/.kiln-rm-ab12-x", "kiln/mods/.kiln-old-1-x/sub/a.dll", "mods/x/.disabled", "kiln/state/.kiln-up-2-server-library.json",
                   "kiln/backups/.kiln-rm-r-20261129"] {
            assert!(may_delete(&p(ok)), "{ok}");
        }
        for no in ["kiln/mods/x", "kiln/mods/x/x.dll", "kiln", "mods", "kiln/kiln-old-x","dinput8.dll", ".kiln-rm-x", "savegame/.kiln-rm-x",
                   "kiln/state/server-library.json", "mods/x/.disabledx", "kiln/mods/x/.kiln-source.json", "kiln/mods/.kiln-x"] {
            assert!(!may_delete(&p(no)), "{no}");
        }
        // what a put-back may delete under its own name (the change uploaded it there): inside kiln/ and mods/ only,
        // never the game folder's own files or the two folders
        for ok in ["kiln/kiln-core.dll", "kiln/.install.json", "kiln/mods/night-owl", "mods/Sprint", "kiln/dotnet/shared/x.dll"] {
            assert!(may_delete_stored(&p(ok)), "{ok}");
        }
        for no in ["dinput8.dll", "DINPUT8.DLL", "kiln", "mods", "", "enshrouded_server.json", "savegame/x", "logs/a", "kilnx/a"] {
            assert!(!may_delete_stored(&p(no)), "{no}");
        }
    }
}
