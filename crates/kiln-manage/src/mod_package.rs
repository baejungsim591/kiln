//! Read-only .kiln mods, distinct from Crucible's .kilnpack modpacks. Library metadata lives beside the original
//! package, never inside it. Only the manifest and display icons are mirrored; code and baked content stay zipped.
use crate::{Error, ErrorCode, Result};
use std::path::Path;

pub const EXTENSION: &str = "kiln";
pub const MIME: &str = "application/vnd.kiln.mod+zip";
/// A profile path, direct deployment and a server copy all name the single package, never its metadata folder.
pub(crate) fn filename(id: &str) -> String { format!("{id}.kiln") }

pub(crate) fn payload(rec: &crate::library::ImportRecord) -> Option<&str> {
    rec.file.as_deref().filter(|name| rec.kind == crate::manifest::ModKind::Kiln && *name == filename(&rec.id))
}

/// Verify the exact bytes against the immutable Library identity before publishing by same-filesystem rename.
pub(crate) fn place(src: &Path, rec: &crate::library::ImportRecord, dst: &Path) -> Result<(String, bool)> {
    let name = payload(rec).ok_or_else(|| Error::invalid("not a packaged Library mod"))?;
    let records = crate::hash::dir_records(src)?;
    let hash = records.iter().find(|r| r.path == name).map(|r| r.sha256.clone());
    let hash = hash.filter(|_| crate::hash::mod_identity_records(records).is_ok_and(|h| h == rec.hash))
        .ok_or_else(|| Error::new(ErrorCode::HashMismatch, format!("{}: package changed in the Library", rec.id)))?;
    if dst.is_file() && crate::hash::sha256_file(dst)?.0 == hash { return Ok((hash, false)); }
    let tmp = crate::library::TempDir::new(dst.parent().unwrap(), "kiln-place")?;
    let staged = tmp.path().join("payload");
    std::io::copy(&mut std::fs::File::open(src.join(name))?, &mut std::fs::File::create_new(&staged)?)?;
    if crate::hash::sha256_file(&staged)?.0 != hash { return Err(Error::new(ErrorCode::HashMismatch, "package changed while copying")); }
    crate::util::rename_replace(&staged, dst)?;
    Ok((hash, true))
}

pub fn is_package(path: &Path) -> bool {
    path.extension().is_some_and(|e| e.eq_ignore_ascii_case(EXTENSION))
}

#[cfg(feature = "zip")]
fn archive(path: &Path) -> Result<zip::ZipArchive<std::fs::File>> {
    use std::io::{Read, Seek, SeekFrom};
    let mut headers = std::fs::File::open(path)?;
    let mut zip = zip::ZipArchive::new(headers.try_clone()?).map_err(zip_error)?;
    if zip.has_duplicate_names() || zip.has_overlapping_entries().map_err(zip_error)? {
        return Err(Error::invalid("duplicate or overlapping .kiln entries"));
    }
    let mut names = std::collections::BTreeMap::new();
    let mut total = 0u64;
    let zip_len = zip.len();
    for i in 0..zip_len {
        let mut entry = zip.by_index(i).map_err(zip_error)?; // encrypted / unsupported entries refuse here
        let name = entry.name().map_err(zip_error)?.into_owned();
        let rel = name.strip_suffix('/').unwrap_or(&name);
        crate::bundle::safe_rel_path(rel)?;
        if name.contains('\\') || rel.split('/').any(|p| p.is_empty() || p == "." || p == "..")
            || entry.is_symlink() || rel.split('/').any(crate::modpack::pack::windows_device)
            || names.insert(crate::modpack::pack::fold_name(rel), entry.is_dir()).is_some()
            || !matches!(entry.compression(), zip::CompressionMethod::Stored | zip::CompressionMethod::Deflated)
        {
            return Err(Error::invalid(format!("unsafe or duplicate .kiln entry: {name}")));
        }
        let declared = entry.size();
        total = total.checked_add(declared).ok_or_else(|| Error::invalid(".kiln declared size overflow"))?;
        // No policy caps: the declared size is the bound, not an arbitrary byte/entry limit. Reading through EOF also
        // checks the CRC. One extra byte detects dishonest sizes without inflating an unbounded stream.
        let actual = std::io::copy(&mut entry.by_ref().take(declared.saturating_add(1)), &mut std::io::sink())?;
        if actual != declared { return Err(Error::invalid(format!(".kiln entry size mismatch: {name}"))); }

        // ZipArchive indexes central names and flags. A streaming reader sees the local ones instead. Check
        // after consuming the entry: the cloned handle shares its cursor, and by_index seeks for the next entry.
        headers.seek(SeekFrom::Start(entry.central_header_start() + 38))?;
        let mut attrs = [0; 4];
        headers.read_exact(&mut attrs)?;
        if u32::from_le_bytes(attrs) & 0x400 != 0 { return Err(Error::invalid(format!("reparse point in .kiln entry: {name}"))); }
        headers.seek(SeekFrom::Start(entry.header_start()))?;
        let mut local = [0; 30];
        headers.read_exact(&mut local)?;
        let word = |i| u16::from_le_bytes([local[i], local[i + 1]]);
        let dword = |i| u32::from_le_bytes(local[i..i + 4].try_into().unwrap());
        let mut raw = vec![0; word(26) as usize];
        headers.read_exact(&mut raw)?;
        let size_matches = |size: u32, expected: u64| size == u32::MAX || u64::from(size) == expected;
        if raw != entry.name_raw() || word(6) != entry.flags().as_u16() || word(6) & 0x41 != 0
            || !matches!((word(8), entry.compression()), (0, zip::CompressionMethod::Stored) | (8, zip::CompressionMethod::Deflated)) || (word(6) & 8 == 0 && (dword(14) != entry.crc32()
            || !size_matches(dword(18), entry.compressed_size()) || !size_matches(dword(22), declared))) {
            return Err(Error::invalid(format!("inconsistent local .kiln entry header: {name}")));
        }
        if i + 1 == zip_len {
            // ZipArchive stops at the declared entry count. The last indexed record must actually end the directory.
            headers.seek(SeekFrom::Start(entry.central_header_start() + 28))?;
            let mut lengths = [0; 6];
            headers.read_exact(&mut lengths)?;
            let variable: i64 = lengths.chunks_exact(2).map(|b| i64::from(u16::from_le_bytes([b[0], b[1]]))).sum();
            headers.seek(SeekFrom::Current(12 + variable))?;
            let mut end = [0; 4];
            headers.read_exact(&mut end)?;
            if &end != b"PK\x05\x06" && &end != b"PK\x06\x06" { return Err(Error::invalid(".kiln directory entry count mismatch")); }
        }
    }
    for (key, dir) in &names {
        if !dir {
            let prefix = format!("{key}/");
            if names.range(prefix.clone()..).next().is_some_and(|(other, _)| other.starts_with(&prefix)) {
                return Err(Error::invalid(format!(".kiln entry is both file and directory: {key}")));
            }
        }
    }
    Ok(zip)
}

#[cfg(feature = "zip")]
fn zip_error(e: zip::result::ZipError) -> Error { Error::new(ErrorCode::Parse, format!(".kiln: {e}")) }

/// Integrity check used before the import's legacy folder/zip policy limits. Packages have their own declared bounds.
#[cfg(feature = "zip")]
pub fn validate(path: &Path) -> Result<()> { archive(path).map(|_| ()) }
#[cfg(not(feature = "zip"))]
pub fn validate(_: &Path) -> Result<()> { Err(Error::new(ErrorCode::Unsupported, ".kiln needs zip support")) }

/// Read the same manifest (including its encoding) that the host reads. No extraction for an inventory scan.
#[cfg(feature = "zip")]
pub(crate) fn manifest(path: &Path) -> Result<crate::manifest::KilnManifest> {
    use std::io::Read;
    let mut zip = archive(path)?;
    let entry = zip.by_name(crate::manifest::KILN_MANIFEST).map_err(zip_error)?;
    let size = entry.size();
    let mut bytes = Vec::new();
    entry.take(size.saturating_add(1)).read_to_end(&mut bytes)?;
    if bytes.len() as u64 != size { return Err(Error::invalid(".kiln manifest length mismatch")); }
    crate::manifest::parse_kiln(&crate::manifest::decode_text(&bytes))
}
#[cfg(not(feature = "zip"))]
pub(crate) fn manifest(_: &Path) -> Result<crate::manifest::KilnManifest> { Err(Error::new(ErrorCode::Unsupported, ".kiln needs zip support")) }

/// (0.2.0-dev.32.26) The files of a package whose names `want` takes, read without extracting anything (what a mod
/// does to characters, server::effects).
#[cfg(feature = "zip")]
pub(crate) fn read_files(path: &Path, want: &dyn Fn(&str) -> bool) -> Result<Vec<(String, Vec<u8>)>> {
    use std::io::Read;
    let mut zip = archive(path)?;
    let mut out = Vec::new();
    for i in 0..zip.len() {
        let entry = zip.by_index(i).map_err(zip_error)?;
        let name = entry.name().map_err(zip_error)?.into_owned();
        if entry.is_dir() || !want(&name) { continue; }
        let size = entry.size();
        let mut bytes = Vec::new();
        entry.take(size.saturating_add(1)).read_to_end(&mut bytes)?;
        if bytes.len() as u64 != size { return Err(Error::invalid(format!(".kiln entry size mismatch: {name}"))); }
        out.push((name, bytes));
    }
    Ok(out)
}
#[cfg(not(feature = "zip"))]
pub(crate) fn read_files(_: &Path, _: &dyn Fn(&str) -> bool) -> Result<Vec<(String, Vec<u8>)>> {
    Err(Error::new(ErrorCode::Unsupported, ".kiln needs zip support"))
}

/// The runtime's logical kdh1: NFC paths sorted by UTF-8, dot components skipped, and a managed mod's
/// assets/cooked omitted. ZIP order, compression, timestamps and mirrored Library metadata do not count.
#[cfg(feature = "zip")]
pub fn logical_hash(path: &Path) -> Result<String> {
    use std::io::Read;
    use sha2::{Digest, Sha256};
    let mut zip = archive(path)?;
    let mut records = Vec::new();
    for i in 0..zip.len() {
        let mut entry = zip.by_index(i).map_err(zip_error)?;
        if entry.is_dir() { continue; }
        let path = entry.name().map_err(zip_error)?.into_owned();
        let size = entry.size();
        let mut digest = Sha256::new();
        let mut buf = [0u8; 65536];
        loop {
            let n = entry.read(&mut buf)?;
            if n == 0 { break; }
            digest.update(&buf[..n]);
        }
        records.push(crate::hash::Record { path, size, sha256: crate::hash::hex(&digest.finalize()) });
    }
    crate::hash::mod_identity_records(records)
}
#[cfg(not(feature = "zip"))]
pub fn logical_hash(_: &Path) -> Result<String> { Err(Error::new(ErrorCode::Unsupported, ".kiln needs zip support")) }

/// Prepare an internal Library folder, without unpacking executable code or content. The ordinary Library import
/// keeps its update, profile, rollback, icon and list behavior; profile rendering points the host at the package file.
#[cfg(feature = "zip")]
pub fn stage(path: &Path, parent: &Path) -> Result<crate::library::TempDir> {
    let tmp = crate::library::TempDir::new(parent, "kiln-mod-package")?;
    let snapshot = tmp.path().join(".package");
    std::io::copy(&mut std::fs::File::open(path)?, &mut std::fs::File::create_new(&snapshot)?)?;
    let mut zip = archive(&snapshot)?;
    let mut entry = zip.by_name(crate::manifest::KILN_MANIFEST).map_err(zip_error)?;
    mirror(&mut entry, &tmp.path().join(crate::manifest::KILN_MANIFEST))?;
    drop(entry);
    let parsed = crate::manifest::read_kiln(tmp.path())?; // same BOM/encoding rules as a folder
    let file = filename(&parsed.id);
    crate::bundle::safe_rel_path(&file)?;
    if crate::modpack::pack::windows_device(&file) { return Err(Error::invalid("package id is a reserved file name")); }
    for name in parsed.icon.as_deref().into_iter().filter(|n| *n != crate::mod_icons::CONVENTION).chain(Some(crate::mod_icons::CONVENTION)) {
        if let Ok(mut entry) = zip.by_name(name) {
            if entry.size() > crate::mod_icons::MAX_BYTES || entry.is_dir() { continue; }
            let target = tmp.path().join(name);
            std::fs::create_dir_all(target.parent().unwrap())?;
            mirror(&mut entry, &target)?;
        }
    }
    drop(zip);
    std::fs::rename(snapshot, tmp.path().join(file))?;
    Ok(tmp)
}
#[cfg(feature = "zip")]
fn mirror(entry: &mut zip::read::ZipFile<'_, std::fs::File>, target: &Path) -> Result<()> {
    use std::io::Read;
    let size = entry.size();
    let mut out = std::fs::File::create_new(target)?;
    if std::io::copy(&mut entry.take(size.saturating_add(1)), &mut out)? != size {
        return Err(Error::invalid(".kiln metadata length mismatch"));
    }
    Ok(())
}
#[cfg(not(feature = "zip"))]
pub fn stage(_: &Path, _: &Path) -> Result<crate::library::TempDir> {
    Err(Error::new(ErrorCode::Unsupported, ".kiln needs zip support"))
}

/// Import a single immutable mod package. Library updates select another package atomically through the profile;
/// neither that selection nor replacing its game-side copy touches config/ or data/.
pub(crate) fn import(dirs: &crate::paths::DataDirs, path: &Path, source: &crate::library::ImportSource,
    report: &mut crate::library::ImportReport) -> Result<()> {
    let tmp = stage(path, &dirs.library())?;
    let m = crate::manifest::read_kiln(tmp.path())?;
    let file = filename(&m.id);
    let rec = crate::library::ImportRecord {
        content_hash: Some(logical_hash(&tmp.path().join(&file))?),
        format: 1, kind: crate::manifest::ModKind::Kiln, id: m.id, name: Some(m.name), version: m.version,
        hash: crate::hash::mod_identity(tmp.path())?, imported: crate::util::now_rfc3339(), source: Some(source.clone()),
        size: std::fs::metadata(tmp.path().join(&file))?.len(), side: Some(m.side), clients: Some(m.clients),
        file: Some(file), manifest_id: None, game_folder: None, loader_part: None,
    };
    crate::library::commit_folder(dirs, tmp.path(), rec, report)
}

/// Only a canonical wrapper may pair a storage hash with the ZIP's logical identity. In particular the
/// mirrored manifest/icons must describe this snapshot, not an earlier version replaced in place.
pub(crate) fn wrapper_content_hash(folder: &Path, file: &str, storage_hash: &str) -> Result<String> {
    let staged = stage(&folder.join(file), folder.parent().unwrap())?;
    if crate::hash::mod_identity(staged.path())? != storage_hash {
        return Err(Error::new(ErrorCode::HashMismatch, format!("{file}: Library metadata does not match the package. Import the .kiln file again.")));
    }
    logical_hash(&staged.path().join(file))
}

/// A verified modpack explicitly marks Library wrappers with their logical identity. Never infer package
/// installation from a folder mod's payload names: it may legitimately carry an opaque <id>.kiln file.
pub(crate) fn pack_import_path(kind: crate::manifest::ModKind, id: &str, folder: &Path,
    content_hash: Option<&str>) -> Result<std::path::PathBuf> {
    let Some(expected) = content_hash.filter(|_| kind == crate::manifest::ModKind::Kiln) else { return Ok(folder.to_path_buf()) };
    let file = filename(id);
    if wrapper_content_hash(folder, &file, &crate::hash::mod_identity(folder)?)? != expected {
        return Err(Error::new(ErrorCode::HashMismatch, format!("{id}: package logical identity differs from the modpack")));
    }
    Ok(folder.join(file))
}

/// The Mods page keeps both rows and explains why a development folder takes precedence over a package of its id.
pub(crate) fn mark_folder_conflicts(game: &Path, mods: &mut [crate::found::FoundMod]) {
    let folders: std::collections::HashSet<_> = mods.iter()
        .filter(|m| m.kind == Some(crate::manifest::ModKind::Kiln) && Path::new(&m.path).parent() == Some(Path::new("kiln/mods")) && game.join(&m.path).is_dir())
        .filter_map(|m| m.id.clone()).collect();
    for m in mods.iter_mut().filter(|m| Path::new(&m.path).parent() == Some(Path::new("kiln/mods")) && is_package(Path::new(&m.path)) && game.join(&m.path).is_file()) {
        if m.id.as_ref().is_some_and(|id| folders.contains(id)) {
            m.state = crate::found::FoundState::Off;
            m.via = None;
            m.fix = None;
            m.reason = "package-folder-conflict".into(); // localized by the launcher, not a runtime refusal
        }
    }
}

/// Keep `kiln publish --project` working with KilnPack's one-package release zip. Audit the package's contents with
/// the existing publishing policy too: wrapping files must not hide secrets or game-derived output from that audit.
#[cfg(feature = "zip")]
pub(crate) fn audit_release<R: std::io::Read + std::io::Seek>(zip: &mut zip::ZipArchive<R>,
    input: &crate::publish::artifact::AuditInput<'_>) -> Result<crate::publish::artifact::AuditReport> {
    use std::io::Read;
    use crate::publish::{artifact, policy};
    let temp = crate::library::TempDir::new(&std::env::temp_dir(), "kiln-release-audit")?;
    let package = temp.path().join("audit.kiln");
    let mut member = zip.by_index(0).map_err(zip_error)?;
    let declared = member.size();
    if declared > policy::MAX_ZIP_BYTES { return Err(policy::Refusal::new("too-large", None, "the packaged mod is too large to publish").into()); }
    let size = std::io::copy(&mut member.by_ref().take(declared.saturating_add(1)), &mut std::fs::File::create(&package)?)?;
    if size != declared { return Err(Error::invalid(".kiln release member size mismatch")); }
    let _mod = stage(&package, temp.path())?; // requires the managed kiln.mod.json too: no native .kiln packages
    let normalized = temp.path().join("audit.zip");
    if !artifact::normalize_root(&package, &normalized)? { return Err(Error::invalid(".kiln needs kiln.mod.json at its root")); }
    artifact::audit(&normalized, input)
}
