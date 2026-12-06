//! EMF's own content building, `[content] mode` in `<game>/emf/emf_core.ini` (fix-emf-beside, 0.2.0-dev.32.25).
//! EMF's loader reads it with GetPrivateProfileStringW (EMF 0.6.22 src/loader/dllmain.cpp facts_io) and builds the EML
//! mods' content itself unless it says `off` (src/loader/content_owner.h content_mode: case ignored, spaces around the
//! value and a `;` comment after it left out). Kiln builds that content, so when the game has EMF's folder, Install and
//! Repair switch EMF's off (install.rs), the receipt records what was there before (`InstallReceipt::emf_content`), and
//! Uninstall puts that back while the value is still the `off` Kiln wrote. Only that one value changes: every other byte
//! (other lines, comments, line endings, a UTF-8 or UTF-16 byte order mark) stays as it was.
//!
//! The file is read as Windows' profile functions read it: the first `[content]` section only (case ignored), its first
//! `mode` key (case and spaces around the name ignored). A UTF-16 file (with its byte order mark) is edited in UTF-16;
//! any other file byte by byte, which keeps ANSI and UTF-8 text alike (the edit is ASCII).

use serde::{Deserialize, Serialize};
use std::ops::Range;

/// EMF's settings file, relative to the game folder.
pub const INI: &str = "emf/emf_core.ini";
/// EMF's folder, relative to the game folder: nothing is done without it.
pub const DIR: &str = "emf";
/// What Install writes when the file is not there: that one section and key.
pub const CREATED: &[u8] = b"[content]\r\nmode=off\r\n";
/// A larger file is no settings file of EMF's: it is neither read nor changed.
pub const MAX_BYTES: u64 = 1024 * 1024;
const OFF: &str = "off";

/// What `[content] mode` was before Kiln first switched it off (the receipt's `emfContent`, `was`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "was", rename_all = "kebab-case")]
pub enum Prior {
    /// There was no emf/emf_core.ini: Kiln created it with only that section and key.
    FileAbsent,
    /// The file had no `mode` in `[content]` (or no `[content]`): Kiln added the line.
    KeyAbsent,
    /// `mode` had this value, as written (without spaces around it or a comment after it).
    Value { value: String },
}

/// What Uninstall does with the file.
#[derive(Debug, PartialEq, Eq)]
pub enum PutBack {
    /// It is as it was before Kiln already.
    Nothing,
    /// Write these bytes.
    Write(Vec<u8>),
    /// Remove the file: Kiln created it and it is still only what Kiln wrote.
    Remove,
    /// The player changed the value since (or removed it): left as it is, and why (for the log).
    Keep(String),
}

/// Install and Repair: `[content] mode=off`. `before`: the file (None: there is none). Returns the new file (None: it
/// says off already, nothing to write) and what it said before.
pub fn switch_off(before: Option<&[u8]>) -> (Option<Vec<u8>>, Prior) {
    let Some(bytes) = before else { return (Some(CREATED.to_vec()), Prior::FileAbsent) };
    let mut t = Text::decode(bytes);
    let found = find(&t.units);
    if let Some((_, value)) = found.key {
        let was = t.string(value.clone());
        if was.eq_ignore_ascii_case(OFF) {
            return (None, Prior::Value { value: was });
        }
        let off = t.units_of(OFF);
        t.units.splice(value, off);
        return (Some(t.encode()), Prior::Value { value: was });
    }
    let eol = t.eol();
    let line = [t.units_of("mode=off"), eol.clone()].concat();
    match found.section_end {
        // right after the [content] line (one that ends the file gets its line ending first)
        Some(end) => {
            let insert = if t.units[..end].ends_with(&[NL]) { line } else { [eol, line].concat() };
            t.units.splice(end..end, insert);
        }
        // no [content]: the section goes at the end
        None => {
            if t.units.last().is_some_and(|&c| c != NL) {
                t.units.extend_from_slice(&eol);
            }
            let section = [t.units_of("[content]"), eol].concat();
            t.units.extend(section);
            t.units.extend(line);
        }
    }
    (Some(t.encode()), Prior::KeyAbsent)
}

/// Uninstall: what was there before Kiln (`prior`), while the value is still the `off` Kiln wrote. `now`: the file
/// (None: there is none).
pub fn put_back(now: Option<&[u8]>, prior: &Prior) -> PutBack {
    let Some(bytes) = now else {
        return match prior {
            Prior::FileAbsent => PutBack::Nothing,
            _ => PutBack::Keep(format!("{INI} is gone since Kiln switched EMF's own content building off; nothing to put back")),
        };
    };
    if *prior == Prior::FileAbsent && bytes == CREATED {
        return PutBack::Remove;
    }
    let mut t = Text::decode(bytes);
    let found = find(&t.units);
    let now = found.key.as_ref().map(|(_, value)| t.string(value.clone()));
    if let (Prior::Value { value }, Some(now)) = (prior, &now)
        && now == value
    {
        return PutBack::Nothing;
    }
    let Some((line, value)) = found.key.filter(|_| now.as_deref() == Some(OFF)) else {
        let now = now.map_or_else(|| "no mode in [content]".to_string(), |v| format!("mode={v}"));
        return PutBack::Keep(format!("Left {INI} as it is ({now}): it was changed after Kiln switched EMF's own \
            content building off (before Kiln: {})", describe(prior)));
    };
    match prior {
        Prior::Value { value: was } => {
            let was = t.units_of(was);
            t.units.splice(value, was);
        }
        Prior::KeyAbsent | Prior::FileAbsent => {
            t.units.drain(line);
        }
    }
    PutBack::Write(t.encode())
}

/// The prior state in words, for the log.
pub fn describe(prior: &Prior) -> String {
    match prior {
        Prior::FileAbsent => format!("no {INI}"),
        Prior::KeyAbsent => "no mode in [content]".into(),
        Prior::Value { value } => format!("mode={value}"),
    }
}

const NL: u16 = b'\n' as u16;
const CR: u16 = b'\r' as u16;

/// The file as code units: UTF-16 ones after a UTF-16 byte order mark, else one per byte. The mark is kept aside, and an
/// odd last byte of a UTF-16 file too.
struct Text {
    bom: Vec<u8>,
    /// UTF-16: big endian or not; None: bytes
    wide: Option<bool>,
    units: Vec<u16>,
    tail: Vec<u8>,
}

impl Text {
    fn decode(bytes: &[u8]) -> Self {
        let be = if bytes.starts_with(b"\xff\xfe") { Some(false) } else if bytes.starts_with(b"\xfe\xff") { Some(true) } else { None };
        if let Some(be) = be {
            let body = bytes[2..].chunks_exact(2);
            let tail = body.remainder().to_vec();
            let units = body.map(|c| if be { u16::from_be_bytes([c[0], c[1]]) } else { u16::from_le_bytes([c[0], c[1]]) }).collect();
            return Self { bom: bytes[..2].to_vec(), wide: Some(be), units, tail };
        }
        let bom = if bytes.starts_with(b"\xef\xbb\xbf") { 3 } else { 0 };
        Self { bom: bytes[..bom].to_vec(), wide: None, units: bytes[bom..].iter().map(|&b| u16::from(b)).collect(), tail: Vec::new() }
    }

    fn encode(&self) -> Vec<u8> {
        let mut out = self.bom.clone();
        for &u in &self.units {
            match self.wide {
                None => out.push(u as u8),
                Some(false) => out.extend_from_slice(&u.to_le_bytes()),
                Some(true) => out.extend_from_slice(&u.to_be_bytes()),
            }
        }
        out.extend_from_slice(&self.tail);
        out
    }

    fn string(&self, r: Range<usize>) -> String {
        match self.wide {
            Some(_) => String::from_utf16_lossy(&self.units[r]),
            None => String::from_utf8_lossy(&self.units[r].iter().map(|&u| u as u8).collect::<Vec<u8>>()).into_owned(),
        }
    }

    fn units_of(&self, s: &str) -> Vec<u16> {
        match self.wide {
            Some(_) => s.encode_utf16().collect(),
            None => s.bytes().map(u16::from).collect(),
        }
    }

    /// The file's line ending: that of its first line, else CRLF (Windows').
    fn eol(&self) -> Vec<u16> {
        match self.units.iter().position(|&c| c == NL) {
            Some(n) if n == 0 || self.units[n - 1] != CR => vec![NL],
            _ => vec![CR, NL],
        }
    }
}

/// Where `[content] mode` is.
struct Found {
    /// Just after the first `[content]` line (its line ending included).
    section_end: Option<usize>,
    /// Its first `mode` line (line ending included) and the value in it.
    key: Option<(Range<usize>, Range<usize>)>,
}

fn find(u: &[u16]) -> Found {
    let space = |c: u16| c == u16::from(b' ') || c == u16::from(b'\t');
    let mut found = Found { section_end: None, key: None };
    let mut at = 0;
    while at < u.len() {
        let end = u[at..].iter().position(|&c| c == NL).map_or(u.len(), |n| at + n + 1);
        let mut stop = end;
        while stop > at && (u[stop - 1] == NL || u[stop - 1] == CR) {
            stop -= 1;
        }
        let mut first = at;
        while first < stop && space(u[first]) {
            first += 1;
        }
        if first < stop && u[first] == u16::from(b'[') {
            if found.section_end.is_some() {
                break; // the first [content] is the one Windows reads
            }
            let close = u[first..stop].iter().rposition(|&c| c == u16::from(b']')).map(|n| first + n);
            if close.is_some_and(|close| ascii_eq(&u[first + 1..close], "content")) {
                found.section_end = Some(end);
            }
        } else if found.section_end.is_some()
            && let Some(eq) = u[first..stop].iter().position(|&c| c == u16::from(b'=')).map(|n| first + n)
        {
            let mut name_end = eq;
            while name_end > first && space(u[name_end - 1]) {
                name_end -= 1;
            }
            if ascii_eq(&u[first..name_end], "mode") {
                let mut value = eq + 1;
                while value < stop && space(u[value]) {
                    value += 1;
                }
                let mut value_end = u[value..stop].iter().position(|&c| c == u16::from(b';')).map_or(stop, |n| value + n);
                while value_end > value && space(u[value_end - 1]) {
                    value_end -= 1;
                }
                found.key = Some((at..end, value..value_end));
                break;
            }
        }
        at = end;
    }
    found
}

fn ascii_eq(u: &[u16], s: &str) -> bool {
    u.len() == s.len() && u.iter().zip(s.bytes()).all(|(&a, b)| a < 128 && (a as u8).eq_ignore_ascii_case(&b))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn off(before: &[u8]) -> (Vec<u8>, Prior) {
        let (after, prior) = switch_off(Some(before));
        (after.unwrap_or_else(|| before.to_vec()), prior)
    }

    #[test]
    fn reads_the_value_as_emf_does() {
        // quotes are part of what is written; a later [content] and a later mode are not read
        let (after, prior) = off(b"[content]\nmode=\"on\"\nmode=auto\n[content]\nmode=on\n");
        assert_eq!(after, b"[content]\nmode=off\nmode=auto\n[content]\nmode=on\n");
        assert_eq!(prior, Prior::Value { value: "\"on\"".into() });
        // `;mode=on` is no key named mode; a mode in another section is not [content]'s
        let (after, prior) = off(b"[chat]\nmode=x\n[content]\n;mode=on\n");
        assert_eq!(after, b"[chat]\nmode=x\n[content]\nmode=off\n;mode=on\n");
        assert_eq!(prior, Prior::KeyAbsent);
        // off in any case is off already: the file stays as it is
        assert_eq!(switch_off(Some(b"[CONTENT]\r\n\tMODE\t=\tOFF\t;x\r\n")), (None, Prior::Value { value: "OFF".into() }));
        // a [content] line that ends the file
        assert_eq!(off(b"[content]").0, b"[content]\r\nmode=off\r\n");
    }

    #[test]
    fn put_back_needs_kilns_off() {
        let v = Prior::Value { value: "auto".into() };
        assert_eq!(put_back(Some(b"[content]\r\nmode = off ; x\r\n"), &v), PutBack::Write(b"[content]\r\nmode = auto ; x\r\n".to_vec()));
        assert_eq!(put_back(Some(b"[content]\r\nmode=auto\r\n"), &v), PutBack::Nothing);
        assert!(matches!(put_back(Some(b"[content]\r\nmode=Off\r\n"), &v), PutBack::Keep(why) if why.contains("mode=Off") && why.contains("before Kiln: mode=auto")));
        assert!(matches!(put_back(None, &v), PutBack::Keep(_)));
        assert_eq!(put_back(None, &Prior::FileAbsent), PutBack::Nothing);
        assert_eq!(put_back(Some(CREATED), &Prior::FileAbsent), PutBack::Remove);
        // big-endian UTF-16 round trip
        let be = |s: &str| [b"\xfe\xff".as_slice(), &s.encode_utf16().flat_map(u16::to_be_bytes).collect::<Vec<u8>>()].concat();
        let (after, prior) = off(&be("[content]\nmode=on\n"));
        assert_eq!(after, be("[content]\nmode=off\n"));
        assert_eq!(put_back(Some(&after), &prior), PutBack::Write(be("[content]\nmode=on\n")));
        // the receipt's form
        assert_eq!(serde_json::to_value(&v).unwrap(), serde_json::json!({"was": "value", "value": "auto"}));
        assert_eq!(serde_json::to_value(Prior::FileAbsent).unwrap(), serde_json::json!({"was": "file-absent"}));
    }
}
